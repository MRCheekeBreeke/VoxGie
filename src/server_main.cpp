#include "voxgie/server.hpp"
#include "voxgie/storage.hpp"
#include <charconv>
#include <csignal>
#include <iostream>
#include <string>
namespace { volatile sig_atomic_t running = 1; void stop(int) { running=0; } }
int main(int argc, char** argv) {
    unsigned port=27020;
    bool enable_log=true, lan_enabled=false;int positional=0;std::string world;
    for(int i=1;i<argc;++i) {
        std::string arg=argv[i];
        if(arg=="--lan") {if(lan_enabled) {std::cerr<<"Duplicate --lan\n";return 1;} lan_enabled=true;}
        else if(arg=="--no-session-log") enable_log=false;
        else if(positional==0) {
            auto [end,ec]=std::from_chars(arg.data(),arg.data()+arg.size(),port);
            if(ec!=std::errc{} || end!=arg.data()+arg.size() || port==0 || port>65535) {std::cerr<<"Invalid port\n";return 1;}
            ++positional;
        } else if(positional==1) {world=arg;++positional;}
        else {std::cerr<<"Usage: voxgie_server [port] [world-directory] [--lan] [--no-session-log]\n";return 1;}
    }
    std::signal(SIGINT,stop); std::signal(SIGTERM,stop);
    try {
        auto path=positional>=2 ? std::filesystem::path(world) : voxgie::executable_directory(argv[0])/"worlds"/"default";
        voxgie::LanControl lan; if(lan_enabled) lan.requested=true;
        return voxgie::run_server(port,path,[]{return running!=0;},nullptr,&lan,{},enable_log);
    } catch(const std::exception& e) { std::cerr<<"Server failed: "<<e.what()<<'\n'; return 1; }
}
