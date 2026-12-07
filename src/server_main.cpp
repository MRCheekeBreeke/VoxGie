#include "voxgie/server.hpp"
#include "voxgie/storage.hpp"
#include "voxgie/generators.hpp"
#include "voxgie/secure_transport.hpp"
#include <charconv>
#include <csignal>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
namespace { volatile sig_atomic_t running = 1; void stop(int) { running=0; } }
int main(int argc, char** argv) {
    if(argc==3 && std::string(argv[1])=="--generate-key") {
        std::string error;if(!voxgie::generate_secure_key(argv[2],error)) {std::cerr<<"Key generation failed: "<<error<<'\n';return 1;}
        std::cout<<"Secure key created. Share the file only through a trusted channel.\n";return 0;
    }
    if(argc==4 && std::string(argv[1])=="--generate-certificate") {
        std::string error;if(!voxgie::generate_certificate_pair(argv[2],argv[3],error)) {std::cerr<<"Certificate generation failed: "<<error<<'\n';return 1;}
        std::cout<<"Certificate and private key created. Never share the private key.\n";return 0;
    }
    unsigned port=27020;
    bool enable_log=true, lan_enabled=false, enable_physics=true;int positional=0;std::string world;std::filesystem::path secure_key,secure_users,cert_file,private_file,cert_users;
    std::optional<voxgie::WorldGeneratorPreset> requested_gen;
    std::optional<std::string> requested_seed;
    for(int i=1;i<argc;++i) {
        std::string arg=argv[i];
        if(arg=="--generator") {
            if(i+1>=argc || requested_gen.has_value()) {std::cerr<<"--generator requires realistic|classic|flat|islands\n";return 1;}
            std::string g=argv[++i];
            if(g=="realistic" || g=="default") requested_gen=voxgie::WorldGeneratorPreset::realistic;
            else if(g=="classic") requested_gen=voxgie::WorldGeneratorPreset::classic;
            else if(g=="flat") requested_gen=voxgie::WorldGeneratorPreset::flat;
            else if(g=="islands") requested_gen=voxgie::WorldGeneratorPreset::islands;
            else if(g=="custom") {std::cerr<<"Custom generator is currently locked\n";return 1;}
            else {std::cerr<<"Unknown generator: "<<g<<"\n";return 1;}
        }
        else if(arg=="--seed") {
            if(i+1>=argc || requested_seed.has_value()) {std::cerr<<"--seed requires a value\n";return 1;}
            requested_seed=std::string(argv[++i]);
        }
        else if(arg=="--secure-key") {
            if(i+1>=argc || !secure_key.empty() || !argv[i+1][0] || std::string(argv[i+1]).starts_with("--")) {std::cerr<<"--secure-key requires one key file\n";return 1;}
            secure_key=argv[++i];
        }
        else if(arg=="--secure-users") {
            if(i+1>=argc || !secure_users.empty() || !argv[i+1][0] || std::string(argv[i+1]).starts_with("--")) {std::cerr<<"--secure-users requires one registry file\n";return 1;}
            secure_users=argv[++i];
        }
        else if(arg=="--certificate" || arg=="--private-key" || arg=="--cert-users") {
            auto& path=arg=="--certificate"?cert_file:arg=="--private-key"?private_file:cert_users;
            if(i+1>=argc || !path.empty() || !argv[i+1][0] || std::string(argv[i+1]).starts_with("--")) {std::cerr<<arg<<" requires one file\n";return 1;}
            path=argv[++i];
        }
        else if(arg=="--lan") {if(lan_enabled) {std::cerr<<"Duplicate --lan\n";return 1;} lan_enabled=true;}
        else if(arg=="--no-session-log") enable_log=false;
        else if(arg=="--no-physics") enable_physics=false;
        else if(arg.starts_with("--")) {std::cerr<<"Unknown option: "<<arg<<'\n';return 1;}
        else if(positional==0) {
            auto [end,ec]=std::from_chars(arg.data(),arg.data()+arg.size(),port);
            if(ec!=std::errc{} || end!=arg.data()+arg.size() || port==0 || port>65535) {std::cerr<<"Invalid port\n";return 1;}
            ++positional;
        } else if(positional==1) {world=arg;++positional;}
        else {std::cerr<<"Usage: voxgie_server [port] [world-directory] [--lan | --secure-key FILE | --secure-users FILE | --certificate FILE --private-key FILE --cert-users FILE] [--no-session-log]\n";return 1;}
    }
    if((lan_enabled && (!secure_key.empty() || !secure_users.empty())) || (!secure_key.empty() && !secure_users.empty())) {std::cerr<<"--lan, --secure-key and --secure-users are mutually exclusive\n";return 1;}
    const bool cert_mode=!cert_file.empty() || !private_file.empty() || !cert_users.empty();
    if(cert_mode && (cert_file.empty() || private_file.empty() || cert_users.empty() || lan_enabled || !secure_key.empty() || !secure_users.empty())) {std::cerr<<"Certificate mode requires --certificate, --private-key and --cert-users, without other modes\n";return 1;}
    std::shared_ptr<voxgie::SecureConfig> secure;
    if(!secure_key.empty()) {std::string error;secure=voxgie::SecureConfig::load(secure_key,true,error);if(!secure){std::cerr<<"Secure mode: "<<error<<'\n';return 1;}}
    if(!secure_users.empty()) {std::string error;secure=voxgie::SecureConfig::load_users(secure_users,error);if(!secure){std::cerr<<"Secure mode: "<<error<<'\n';return 1;}}
    if(cert_mode) {std::string error;secure=voxgie::SecureConfig::load_certificates(cert_file,private_file,cert_users,true,error);if(!secure){std::cerr<<"Secure mode: "<<error<<'\n';return 1;}}
    std::signal(SIGINT,stop); std::signal(SIGTERM,stop);
    try {
        auto path=positional>=2 ? std::filesystem::path(world) : voxgie::executable_directory(argv[0])/"worlds"/"default";
        if(requested_gen.has_value() && !std::filesystem::exists(path/"generator.txt")) {
            std::filesystem::create_directories(path);
            std::ofstream out(path/"generator.txt",std::ios::binary|std::ios::trunc);
            out << voxgie::terrain_version_tag(voxgie::preset_to_terrain_version(*requested_gen)) << "\n";
        }
        if(requested_seed.has_value() && !std::filesystem::exists(path/"seed.txt")) {
            std::filesystem::create_directories(path);
            std::ofstream sout(path/"seed.txt",std::ios::binary|std::ios::trunc);
            sout << voxgie::parse_world_seed_input(*requested_seed) << "\n";
        }
        voxgie::LanControl lan; if(lan_enabled) lan.requested=true;
        return voxgie::run_server(port,path,[]{return running!=0;},nullptr,&lan,{},enable_log,secure,enable_physics);
    } catch(const std::exception& e) { std::cerr<<"Server failed: "<<e.what()<<'\n'; return 1; }
}
