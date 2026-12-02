#include "voxgie/server.hpp"
#include "voxgie/storage.hpp"
#include <charconv>
#include <csignal>
#include <iostream>
#include <string>
namespace { volatile sig_atomic_t running = 1; void stop(int) { running=0; } }
int main(int argc, char** argv) {
    unsigned port=27020;
    if (argc>4 || (argc==4 && std::string(argv[3])!="--lan")) { std::cerr << "Usage: voxgie_server [port] [world-directory] [--lan]\n"; return 1; }
    if (argc>=2) {
        auto s=std::string(argv[1]); auto [end,ec]=std::from_chars(s.data(),s.data()+s.size(),port);
        if(ec!=std::errc{} || end!=s.data()+s.size() || port==0 || port>65535) { std::cerr<<"Invalid port\n"; return 1; }
    }
    std::signal(SIGINT,stop); std::signal(SIGTERM,stop);
    try {
        auto path=argc>=3 ? std::filesystem::path(argv[2]) : voxgie::executable_directory(argv[0])/"worlds"/"default";
        voxgie::LanControl lan; if(argc==4) lan.requested=true;
        return voxgie::run_server(port,path,[]{return running!=0;},nullptr,&lan);
    } catch(const std::exception& e) { std::cerr<<"Server failed: "<<e.what()<<'\n'; return 1; }
}
