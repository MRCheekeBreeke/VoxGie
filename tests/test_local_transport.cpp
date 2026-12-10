#include "voxgie/local_transport.hpp"
#include "voxgie/social.hpp"
#include "voxgie/server.hpp"
#include "voxgie/net.hpp"
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

using namespace std::chrono_literals;
void check(bool ok, const char* what) { if(!ok) throw std::runtime_error(what); }
int main(int argc,char** argv) {
    auto root=std::filesystem::temp_directory_path()/ ("voxgie-local-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
    try {
        voxgie::LocalTransport cancelled;
        auto waiting=std::async(std::launch::async,[&] {std::string out;return cancelled.request("HELLO",out);});
        voxgie::LocalRequest command;
        while(!cancelled.take(command)) std::this_thread::yield();
        std::string out; check(!cancelled.request("SECOND",out),"concurrent requests rejected");
        cancelled.close();
        check(waiting.wait_for(1s)==std::future_status::ready && !waiting.get(),"closing wakes waiting client");
        voxgie::LocalTransport cancel_chunk;
        auto waiting_chunk=std::async(std::launch::async,[&] {voxgie::LocalChunkReply out;return cancel_chunk.request_chunk({{0,6,0},-1,true},out);});
        voxgie::LocalRequest chunk_request;
        while(!cancel_chunk.take(chunk_request)) std::this_thread::yield();
        check(std::holds_alternative<voxgie::LocalChunkRequest>(chunk_request),"typed request received");
        check(!cancel_chunk.request("SECOND",out),"typed and text requests share in-flight limit");
        cancel_chunk.close();
        check(waiting_chunk.wait_for(1s)==std::future_status::ready && !waiting_chunk.get(),"closing wakes typed request");


        auto local=std::make_shared<voxgie::LocalTransport>();
        std::atomic<bool> running{true}; std::promise<voxgie::ServerStart> ready;
        auto future=ready.get_future();
        std::thread server([&] { voxgie::run_server(0,root/"world",[&]{return running.load();},&ready,nullptr,local,false); });
        struct Join {std::thread& t;std::atomic<bool>& run;std::shared_ptr<voxgie::LocalTransport> local;~Join(){run=false;local->close();if(t.joinable())t.join();}} join{server,running,local};
        auto start=future.get(); check(start.error.empty(),"server startup");
        auto req=[&](const std::string& line) {std::string out;check(local->request(line,out),"local request failed");return out;};
        auto snapshot=[&](voxgie::Vec3 coord,std::int64_t known,bool sky) {
            voxgie::LocalChunkReply result;check(local->request_chunk({coord,known,sky},result),"typed request failed");return result;
        };
        check(snapshot({0,6,0},-1,true).error=="ERR protocol","typed request requires entity mode");
        check(req("HELLO 11")=="OK VOXGIE 11","local hello");
        check(req("JOIN").starts_with("OK 0 "),"local join");
        check(req("SET 1 100 1 3")=="OK","local write");
        NetRuntime net; check(net.ok,"network startup");
        Socket fd=socket(AF_INET,SOCK_STREAM,0);check(fd!=invalid_socket,"socket");
        struct Close {Socket s;~Close(){net_close(s);}} close{fd};
        net_timeout(fd,3000); sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_port=htons(static_cast<uint16_t>(start.port));addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        check(connect(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0,"connect");
        auto remote=[&](std::string line) {line+='\n';std::size_t sent=0;while(sent<line.size()){auto n=send(fd,line.data()+sent,line.size()-sent,0);check(n>0,"send");sent+=n;}std::string out;char c;while(true){check(recv(fd,&c,1,0)==1,"receive");if(c=='\n')break;out+=c;}return out;};
        check(remote("HELLO 11")=="OK VOXGIE 11","remote hello");
        check(remote("GET 1 100 1")=="OK 3","local edit visible remotely");
        check(remote("SET 2 100 1 4")=="OK","remote write");
        check(req("GET 2 100 1")=="OK 4","remote edit visible locally");
        check(remote("JOIN").starts_with("OK 1 "),"remote join");
        check(remote("STATE 1 40 1").starts_with("OK 1 0 "),"remote sees local player");
        check(req("STATE 2 40 2").starts_with("OK 1 1 "),"local sees remote player");
        check(req("STATE_ENTITY 2 40 2").starts_with("P OK 1 1 "),"local combined player and entity state");
        check(remote("STATE_ENTITY 1 40 1").starts_with("P OK 1 0 "),"remote combined player and entity state");
        // Both paths must continue to make progress while the other is busy.
        auto remote_work=std::async(std::launch::async,[&] {
            for(int i=0;i<20;++i)check(remote("GET 1 100 1")=="OK 3","concurrent remote read");
        });
        for(int i=0;i<20;++i)check(req("GET 2 100 1")=="OK 4","concurrent local read");
        check(remote_work.wait_for(3s)==std::future_status::ready,"remote progress with local traffic");
        remote_work.get();
        check(req("SOCIAL_NICK "+voxgie::social_hex("Local"))=="OK","local nickname");
        check(req("SOCIAL_CHAT "+voxgie::social_hex("hello"))=="OK 1","local chat");
        voxgie::SocialSnapshot social;
        check(voxgie::parse_social_poll(remote("SOCIAL_POLL 0 25"),0,social) && social.players.size()==2 && social.messages.size()==1 && social.messages[0].nickname=="Local" && social.messages[0].text=="hello","remote sees local chat and players");
        check(voxgie::parse_social_poll(req("SOCIAL_POLL 0 0"),0,social) && social.players.size()==2 && social.players[0].ping==0,"local ping and social snapshot");
        check(req("CHUNK_PACK 0 6 0 -1")==remote("CHUNK_PACK 0 6 0 -1"),"chunk results match");
        check(snapshot({voxgie::world_chunks/2,6,0},-1,true).error=="ERR range","typed coordinate bounds");
        check(snapshot({0,6,0},-2,true).error=="ERR arguments","typed revision bounds");
        auto first=snapshot({0,6,0},-1,true);
        check(first.error.empty() && !first.same && first.revision>=0 && first.chunk && first.uniform==-1 && first.sky,"dense typed snapshot");
        auto wire=remote("CHUNK_SKY_ENTITY 0 6 0 -1");
        auto sep1=wire.find(" | "),sep2=wire.find(" | ",sep1+3);
        check(wire.starts_with("B OK ") && sep1!=std::string::npos && sep2!=std::string::npos,"wire bundle format");
        auto payload=wire.substr(2,sep1-2);
        auto prefix="OK "+std::to_string(first.revision)+" ";
        check(payload.starts_with(prefix) && payload.size()==prefix.size()+voxgie::chunk_volume*2,"wire dense chunk format");
        constexpr char hex[]="0123456789abcdef";
        for(std::size_t i=0;i<voxgie::chunk_volume;++i) {
            auto v=first.chunk->blocks[i];check(payload[prefix.size()+2*i]==hex[v>>4] && payload[prefix.size()+2*i+1]==hex[v&15],"typed terrain matches wire");
        }
        std::string sky="OK";for(auto h:first.sky->all)sky+=" "+std::to_string(h);for(auto h:first.sky->solid)sky+=" "+std::to_string(h);
        check(wire.substr(sep1+3,sep2-sep1-3)==sky && wire.substr(sep2+3)==first.entities,"typed sky and entities match wire");
        auto unchanged=snapshot({0,6,0},first.revision,true);
        check(unchanged.error.empty() && unchanged.same && unchanged.sky && !unchanged.chunk && unchanged.uniform==-1,"typed same with sky");
        auto saved=first.chunk;auto saved_sky=first.sky;
        check(remote("SET 1 100 1 22")=="OK","edit after snapshot");
        auto updated=snapshot({0,6,0},first.revision,true);
        auto slot=voxgie::index(1,4,1);
        check(updated.error.empty() && !updated.same && updated.chunk && updated.revision>first.revision && updated.chunk->blocks[slot]==voxgie::red_lamp,"new typed revision and material");
        check(saved->blocks[slot]==voxgie::stone && saved_sky->all==first.sky->all,"prior snapshots remain immutable");
        check(!updated.chunk->lamps.empty(),"typed lamp index");
        check(remote("SET 2 100 1 25")=="OK","water after snapshot");
        auto water=snapshot({0,6,0},updated.revision,false);
        check(water.error.empty() && water.chunk && water.chunk->blocks[voxgie::index(2,4,1)]==voxgie::water,"typed water matches client material");
        auto uniform=snapshot({0,62500,0},-1,false);
        check(uniform.error.empty() && !uniform.same && uniform.uniform==voxgie::air && !uniform.chunk && !uniform.sky,"typed uniform chunk");

        // Verify batched LocalChunkBatchRequest / LocalChunkBatchReply on real run_server:
        check(local->batch_supported(), "run_server enables batch_supported on LocalTransport");
        {
            voxgie::LocalChunkBatchRequest batch_req;
            batch_req.items.push_back({{0, 6, 0}, -1, true});
            batch_req.items.push_back({{0, 6, 0}, water.revision, false});
            batch_req.items.push_back({{0, 62500, 0}, -1, false});
            voxgie::LocalChunkBatchReply batch_rep;
            check(local->request_chunks_batch(batch_req, batch_rep), "request_chunks_batch succeeds");
            check(batch_rep.error.empty() && batch_rep.items.size() == 3, "batch reply size and status");
            check(!batch_rep.entities.empty(), "batch reply includes entity list");
            check(batch_rep.items[0].error.empty() && batch_rep.items[0].chunk && batch_rep.items[0].sky, "batch item 0 full chunk + sky");
            check(batch_rep.items[1].error.empty() && batch_rep.items[1].same && !batch_rep.items[1].chunk, "batch item 1 revision match");
            check(batch_rep.items[2].error.empty() && batch_rep.items[2].uniform == voxgie::air, "batch item 2 uniform air");
        }

        if(argc==2 && std::string(argv[1])=="--benchmark-remote") {
            constexpr int count=500;std::uint64_t checksum=0;
            auto begin=std::chrono::steady_clock::now();
            for(int i=0;i<count;++i) {
                auto reply=remote("GET 1 100 1");
                check(reply=="OK 22","remote benchmark result");
                for(unsigned char ch:reply)checksum=checksum*131+ch;
            }
            auto end=std::chrono::steady_clock::now();
            std::cout<<"Remote loopback with idle local mailbox "<<count<<" requests: "
                     <<std::chrono::duration<double,std::milli>(end-begin).count()<<" ms, checksum "<<checksum<<" (not FPS)\n";
        }
        if(argc==2 && std::string(argv[1])=="--benchmark-uniform") {
            constexpr int count=40000; std::uint64_t checksum=0;
            auto begin=std::chrono::steady_clock::now();
            for(int i=0;i<count;++i) {
                auto a=snapshot({(i%401)-200,i%2?20:-20,(i/401)-50},-1,false);
                check(a.error.empty() && a.uniform==(i%2?voxgie::air:voxgie::stone),"uniform benchmark result");
                checksum+=a.uniform+1;
            }
            auto end=std::chrono::steady_clock::now();
            std::cout<<"Local uniform streaming "<<count<<" snapshots: "<<std::chrono::duration<double,std::milli>(end-begin).count()<<" ms, checksum "<<checksum<<" (not FPS)\n";
        }
        if(argc==2 && std::string(argv[1])=="--benchmark") {
            constexpr int count=1500;std::uint64_t checksum=0,wire_bytes=0;
            auto start=std::chrono::steady_clock::now();
            for(int i=0;i<count;++i) {auto a=snapshot({0,6,0},-1,false);check(a.chunk && a.error.empty(),"benchmark typed");checksum+=a.chunk->blocks[slot];}
            auto mid=std::chrono::steady_clock::now();
            for(int i=0;i<count;++i) {auto a=req("CHUNK_ENTITY 0 6 0 -1");check(a.starts_with("C OK "),"benchmark text");wire_bytes+=a.size();}
            auto end=std::chrono::steady_clock::now();
            std::cout<<"Local mailbox: "<<count<<" dense snapshots, typed "<<std::chrono::duration<double,std::milli>(mid-start).count()
                     <<" ms, text "<<std::chrono::duration<double,std::milli>(end-mid).count()<<" ms, text response bytes "<<wire_bytes
                     <<", checksum "<<checksum<<" (not FPS)\n";
        }
        local->close();running=false;server.join();
        // Reopen the same world with a fresh in-process transport: the host's
        // last position survives shutdown rather than resetting to world spawn.
        auto again=std::make_shared<voxgie::LocalTransport>();
        std::atomic<bool> running_again{true}; std::promise<voxgie::ServerStart> ready_again;
        auto future_again=ready_again.get_future();
        std::thread server_again([&] { voxgie::run_server(0,root/"world",[&]{return running_again.load();},&ready_again,nullptr,again,false); });
        Join cleanup_again{server_again,running_again,again};
        check(future_again.get().error.empty(),"restart server");
        std::string reply;
        check(again->request("HELLO 11",reply) && reply=="OK VOXGIE 11","restart hello");
        check(again->request("JOIN",reply) && reply=="OK 0 2 40 2","host position restored");
        again->close(); running_again=false; server_again.join();
        std::filesystem::remove_all(root);
        std::cout<<"Local mailbox, cancellation, shared world and player visibility passed\n";
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';std::filesystem::remove_all(root);return 1;}
}
