#include "voxgie/session_log.hpp"
#include <iostream>
#include <string>
#include <thread>
#include <vector>
int main(int argc,char** argv) {
    voxgie::SessionLog log("client");
    if(!log.active()) return 1;
    std::cout<<log.path().string()<<std::endl;
    if(argc==2 && std::string(argv[1])=="--chunk-volume") {
        for(int i=0;i<52000;++i) log.local_chunk_snapshot("client",i%100,i/100,0,-1,0,"ok",i%2==0);
        return 0;
    }
    if(argc==2 && std::string(argv[1])=="--category-filter") {
        // Only errors (bit 4) enabled -> frame_timing, request, and chunk snapshots are suppressed!
        log.set_category_mask(1u << 4);
        log.write("frame_timing",{{"frames","60"}});
        log.request("client","local","GET 1 2 3","OK");
        log.local_chunk_snapshot("client",1,2,3,-1,0,"ok",true);
        log.write("error",{{"msg","kept_error"}});
        // Runtime disable suppresses even error events until re-enabled!
        log.set_runtime_enabled(false);
        log.write("error",{{"msg","dropped_when_disabled"}});
        log.set_runtime_enabled(true);
        log.set_category_mask(0x1Fu);
        log.write("hardware",{{"cpu_cores","4"}});
        return 0;
    }
    log.request("client","127.0.0.1","CHAT \xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82", "OK");
    for(int i=0;i<520;++i)log.request("client","local","CHUNK_ENTITY "+std::to_string(i)+" 2 3 -1", "C SAME | OK 0");
    log.request("client","local","CHUNK_ENTITY 1 2 3 -1", "ERR range");
    // A peer can claim success for malformed input; never trust it to sanitize arguments.
    log.request("client","local","CHUNK_ENTITY SECRET_NEVER_LOG_THIS", "OK");
    log.request("client","local","STATE 1 2 3 SECRET_NEVER_LOG_THIS", "ERR arguments");
    log.request("client","local","GET 1 2 3", "ERR SECRET_NEVER_LOG_THIS");
    log.request("client","local","GET 1 2 3", "");
    for(int i=0;i<520;++i)log.local_chunk_snapshot("client",i,2,3,-1,7,"ok",true);
    log.write("malformed",{{"text",std::string("\xff\n\"",3)}});
    std::vector<std::thread> workers;
    for(int n=0;n<4;++n)workers.emplace_back([&] {for(int i=0;i<5000;++i)log.write("bulk",{{"data",std::string(1024,'x')}});});
    for(auto& t:workers)t.join();
}
