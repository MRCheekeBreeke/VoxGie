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
int main() {
    auto root=std::filesystem::temp_directory_path()/ ("voxgie-local-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
    try {
        voxgie::LocalTransport cancelled;
        auto waiting=std::async(std::launch::async,[&] {std::string out;return cancelled.request("HELLO",out);});
        std::string command;
        while(!cancelled.take(command)) std::this_thread::yield();
        std::string out; check(!cancelled.request("SECOND",out),"concurrent requests rejected");
        cancelled.close();
        check(waiting.wait_for(1s)==std::future_status::ready && !waiting.get(),"closing wakes waiting client");

        auto local=std::make_shared<voxgie::LocalTransport>();
        std::atomic<bool> running{true}; std::promise<voxgie::ServerStart> ready;
        auto future=ready.get_future();
        std::thread server([&] { voxgie::run_server(0,root/"world",[&]{return running.load();},&ready,nullptr,local); });
        struct Join {std::thread& t;std::atomic<bool>& run;std::shared_ptr<voxgie::LocalTransport> local;~Join(){run=false;local->close();if(t.joinable())t.join();}} join{server,running,local};
        auto start=future.get(); check(start.error.empty(),"server startup");
        auto req=[&](const std::string& line) {std::string out;check(local->request(line,out),"local request failed");return out;};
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
        check(req("SOCIAL_NICK "+voxgie::social_hex("Local"))=="OK","local nickname");
        check(req("SOCIAL_CHAT "+voxgie::social_hex("hello"))=="OK 1","local chat");
        voxgie::SocialSnapshot social;
        check(voxgie::parse_social_poll(remote("SOCIAL_POLL 0 25"),0,social) && social.players.size()==2 && social.messages.size()==1 && social.messages[0].nickname=="Local" && social.messages[0].text=="hello","remote sees local chat and players");
        check(voxgie::parse_social_poll(req("SOCIAL_POLL 0 0"),0,social) && social.players.size()==2 && social.players[0].ping==0,"local ping and social snapshot");
        check(req("CHUNK_PACK 0 6 0 -1")==remote("CHUNK_PACK 0 6 0 -1"),"chunk results match");
        local->close();running=false;server.join();
        std::filesystem::remove_all(root);
        std::cout<<"Local mailbox, cancellation, shared world and player visibility passed\n";
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';std::filesystem::remove_all(root);return 1;}
}
