#include "voxgie/server.hpp"
#include "voxgie/storage.hpp"
#include "voxgie/generators.hpp"
#include "voxgie/secure_transport.hpp"
#include "voxgie/social.hpp"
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
    voxgie::ServerPolicy policy;
    bool enable_log=true, lan_enabled=false, enable_physics=true;int positional=0;std::string world;std::filesystem::path secure_key,secure_users,cert_file,private_file,cert_users;
    unsigned lan_port=27022;
    std::string lan_name="VoxGie";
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
        else if(arg=="--untrusted-nickname-profiles") policy.untrusted_profiles=true;
        else if(arg=="--require-approval") policy.require_approval=true;
        else if(arg=="--nickname-policy") policy.nickname_ownership=true;
        else if(arg=="--allow-nickname-changes") {policy.nickname_ownership=true;policy.allow_nickname_changes=true;}
        else if(arg=="--allow-other-nicknames") {policy.nickname_ownership=true;policy.allow_other_nicknames=true;}
        else if(arg=="--lan-port") {
            if(i+1>=argc) {std::cerr<<"--lan-port requires 0..65535\n";return 1;}
            std::string value=argv[++i]; auto [end,ec]=std::from_chars(value.data(),value.data()+value.size(),lan_port);
            if(ec!=std::errc{} || end!=value.data()+value.size() || lan_port>65535) {std::cerr<<"Invalid LAN port\n";return 1;}
        }
        else if(arg=="--lan-name") {
            if(i+1>=argc || !voxgie::valid_chat(argv[i+1]) || std::string(argv[i+1]).size()>48) {std::cerr<<"Invalid LAN server name\n";return 1;}
            lan_name=argv[++i];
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
    if(!secure_key.empty() && !secure_users.empty()) {std::cerr<<"--secure-key and --secure-users are mutually exclusive\n";return 1;}
    const bool cert_mode=!cert_file.empty() || !private_file.empty() || !cert_users.empty();
    if(cert_mode && (cert_file.empty() || private_file.empty() || cert_users.empty() || !secure_key.empty() || !secure_users.empty())) {std::cerr<<"Certificate mode requires --certificate, --private-key and --cert-users, without other modes\n";return 1;}
    if(policy.untrusted_profiles && (policy.nickname_ownership || !lan_enabled || !secure_key.empty() || !secure_users.empty() || cert_mode)) {
        std::cerr<<"--untrusted-nickname-profiles requires plaintext --lan and no nickname ownership policy\n";return 1;
    }
    if(policy.untrusted_profiles) std::cerr<<"WARNING: plaintext nickname profiles can be impersonated; anyone can access their saved data.\n";
    if(policy.nickname_ownership && secure_users.empty() && !cert_mode) {
        std::cerr<<"Nickname ownership requires individual --secure-users or certificate identities; group keys and plaintext cannot identify a person\n";return 1;
    }
    if(policy.allow_other_nicknames) std::cerr<<"WARNING: other people can access a nickname's saved position and data.\n";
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
        voxgie::LanControl lan;
        lan.tcp_port=lan_port;lan.name=lan_name;lan.secure_config=secure;lan.encryption=bool(secure);
        lan.nickname_ownership=policy.nickname_ownership;
        lan.allow_nickname_changes=policy.allow_nickname_changes;lan.allow_other_nicknames=policy.allow_other_nicknames;
        lan.require_approval=policy.require_approval;lan.untrusted_profiles=policy.untrusted_profiles;
        policy.untrusted_profiles=false; // only the explicitly enabled LAN listener uses untrusted names
        if(policy.require_approval) {
            lan.approval_directory=path/"approvals";
            std::filesystem::create_directories(lan.approval_directory);
            std::cout<<"Approve a printed request by creating approvals/<id>.allow, or deny with <id>.deny (relative to world directory)."<<std::endl;
        }
        if(lan_enabled) lan.requested=true;
        return voxgie::run_server(port,path,[]{return running!=0;},nullptr,&lan,{},enable_log,secure,enable_physics,policy);
    } catch(const std::exception& e) { std::cerr<<"Server failed: "<<e.what()<<'\n'; return 1; }
}
