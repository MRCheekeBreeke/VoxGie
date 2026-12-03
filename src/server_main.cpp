#include "voxgie/server.hpp"
#include "voxgie/storage.hpp"
#include "voxgie/secure_transport.hpp"
#include <charconv>
#include <csignal>
#include <iostream>
#include <string>
namespace { volatile sig_atomic_t running = 1; void stop(int) { running=0; } }
int main(int argc, char** argv) {
    if(argc==3 && std::string(argv[1])=="--generate-key") {
        std::string error;if(!voxgie::generate_secure_key(argv[2],error)) {std::cerr<<"Key generation failed: "<<error<<'\n';return 1;}
        std::cout<<"Secure key created. Share the file only through a trusted channel.\n";return 0;
    }
    unsigned port=27020;
    bool enable_log=true, lan_enabled=false;int positional=0;std::string world;std::filesystem::path secure_key,secure_users;
    for(int i=1;i<argc;++i) {
        std::string arg=argv[i];
        if(arg=="--secure-key") {
            if(i+1>=argc || !secure_key.empty() || !argv[i+1][0] || std::string(argv[i+1]).starts_with("--")) {std::cerr<<"--secure-key requires one key file\n";return 1;}
            secure_key=argv[++i];
        }
        else if(arg=="--secure-users") {
            if(i+1>=argc || !secure_users.empty() || !argv[i+1][0] || std::string(argv[i+1]).starts_with("--")) {std::cerr<<"--secure-users requires one registry file\n";return 1;}
            secure_users=argv[++i];
        }
        else if(arg=="--lan") {if(lan_enabled) {std::cerr<<"Duplicate --lan\n";return 1;} lan_enabled=true;}
        else if(arg=="--no-session-log") enable_log=false;
        else if(arg.starts_with("--")) {std::cerr<<"Unknown option: "<<arg<<'\n';return 1;}
        else if(positional==0) {
            auto [end,ec]=std::from_chars(arg.data(),arg.data()+arg.size(),port);
            if(ec!=std::errc{} || end!=arg.data()+arg.size() || port==0 || port>65535) {std::cerr<<"Invalid port\n";return 1;}
            ++positional;
        } else if(positional==1) {world=arg;++positional;}
        else {std::cerr<<"Usage: voxgie_server [port] [world-directory] [--lan | --secure-key FILE | --secure-users FILE] [--no-session-log]\n";return 1;}
    }
    if((lan_enabled && (!secure_key.empty() || !secure_users.empty())) || (!secure_key.empty() && !secure_users.empty())) {std::cerr<<"--lan, --secure-key and --secure-users are mutually exclusive\n";return 1;}
    std::shared_ptr<voxgie::SecureConfig> secure;
    if(!secure_key.empty()) {std::string error;secure=voxgie::SecureConfig::load(secure_key,true,error);if(!secure){std::cerr<<"Secure mode: "<<error<<'\n';return 1;}}
    if(!secure_users.empty()) {std::string error;secure=voxgie::SecureConfig::load_users(secure_users,error);if(!secure){std::cerr<<"Secure mode: "<<error<<'\n';return 1;}}
    std::signal(SIGINT,stop); std::signal(SIGTERM,stop);
    try {
        auto path=positional>=2 ? std::filesystem::path(world) : voxgie::executable_directory(argv[0])/"worlds"/"default";
        voxgie::LanControl lan; if(lan_enabled) lan.requested=true;
        return voxgie::run_server(port,path,[]{return running!=0;},nullptr,&lan,{},enable_log,secure);
    } catch(const std::exception& e) { std::cerr<<"Server failed: "<<e.what()<<'\n'; return 1; }
}
