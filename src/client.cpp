#include "voxgie/net.hpp"
#include "voxgie/session_log.hpp"
#include "voxgie/secure_transport.hpp"
#include <chrono>
#include <filesystem>
#include <memory>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    bool enable_log=true;std::string host="127.0.0.1",port="27020";int positional=0;std::filesystem::path secure_key,cert_file,private_file,server_cert;std::string secure_identity;
    for(int i=1;i<argc;++i) {
        std::string arg=argv[i];
        if(arg=="--secure-key") {
            if(i+1>=argc || !secure_key.empty() || !argv[i+1][0] || std::string(argv[i+1]).starts_with("--")) {std::cerr<<"--secure-key requires one key file\n";return 1;}
            secure_key=argv[++i];
        }
        else if(arg=="--certificate" || arg=="--private-key" || arg=="--server-cert") {
            auto& path=arg=="--certificate"?cert_file:arg=="--private-key"?private_file:server_cert;
            if(i+1>=argc || !path.empty() || !argv[i+1][0] || std::string(argv[i+1]).starts_with("--")) {std::cerr<<arg<<" requires one file\n";return 1;}
            path=argv[++i];
        }
        else if(arg=="--identity") {
            if(i+1>=argc || !secure_identity.empty() || !voxgie::valid_secure_identity(argv[i+1])) {std::cerr<<"--identity requires one valid identity\n";return 1;}
            secure_identity=argv[++i];
        }
        else if(arg=="--no-session-log") enable_log=false;
        else if(arg.starts_with("--")) {std::cerr<<"Unknown option: "<<arg<<'\n';return 1;}
        else if(positional==0) {host=arg;++positional;}
        else if(positional==1) {port=arg;++positional;}
        else {std::cerr<<"Usage: voxgie_client [host] [port] [--secure-key FILE] [--identity NAME] [--certificate FILE --private-key FILE --server-cert FILE] [--no-session-log]\n";return 1;}
    }
    const bool cert_mode=!cert_file.empty() || !private_file.empty() || !server_cert.empty();
    if(cert_mode && (cert_file.empty() || private_file.empty() || server_cert.empty() || !secure_key.empty() || !secure_identity.empty())) {std::cerr<<"Certificate mode requires --certificate, --private-key and --server-cert, without PSK options\n";return 1;}
    if(!secure_identity.empty() && secure_key.empty()) {std::cerr<<"--identity requires --secure-key\n";return 1;}
    std::shared_ptr<voxgie::SecureConfig> secure;
    if(!secure_key.empty()) {std::string error;secure=voxgie::SecureConfig::load(secure_key,false,error,secure_identity);if(!secure){std::cerr<<"Secure mode: "<<error<<'\n';return 1;}}
    if(cert_mode) {std::string error;secure=voxgie::SecureConfig::load_certificates(cert_file,private_file,server_cert,false,error);if(!secure){std::cerr<<"Secure mode: "<<error<<'\n';return 1;}}
    voxgie::SessionLog log("client",enable_log);
    if(enable_log && !log.active())std::cerr<<"Warning: cannot open client session log\n";
    log.write("session_start",{{"role","command_line_client"},{"privacy","contains IPs and player activity"}});
    NetRuntime net; if (!net.ok) { std::cerr << "Socket initialization failed\n"; return 1; }
    addrinfo hints{}; hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    addrinfo* addresses = nullptr;
    int result = getaddrinfo(host.c_str(), port.c_str(), &hints, &addresses);
    if (result != 0) { std::cerr << gai_strerror(result) << '\n'; return 1; }
    Socket fd = invalid_socket;
    for (auto* a = addresses; a; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if(fd==invalid_socket)continue;
        net_timeout(fd,2000);
        if(net_nonblocking(fd)) {
            int rc=connect(fd,a->ai_addr,a->ai_addrlen);
            if(rc!=0 && net_connect_pending(net_error())) {
                NetPoll p{fd,POLLOUT,0};int n=net_poll(&p,1,5000);int error=0;NetSockLen len=sizeof(error);
                rc=(n>0 && getsockopt(fd,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&error),&len)==0 && error==0)?0:-1;
            }
            if(rc==0 && (secure || net_blocking(fd)))break;
        }
        net_close(fd);fd=invalid_socket;
    }
    freeaddrinfo(addresses);
    if(fd!=invalid_socket) (void)net_low_latency(fd);
    if (fd == invalid_socket) { std::perror("connect"); return 1; }
    std::unique_ptr<voxgie::SecureStream> tls;
    if(secure) {
        tls=std::make_unique<voxgie::SecureStream>(secure,fd);bool ready=false;auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(8);
        while(tls->valid() && std::chrono::steady_clock::now()<deadline) {
            int n=tls->handshake();if(n==1){ready=true;break;}
            if((n!=voxgie::secure_want_read && n!=voxgie::secure_want_write) || !voxgie::secure_wait(fd,n,100))break;
        }
        if(!ready) {std::cerr<<"Secure handshake failed\n";net_close(fd);return 1;}
        log.write("secure_connected",{{"peer",host},{"protocol",tls->protocol()}});
    }
    auto secure_io=[&](auto operation) {
        auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(std::chrono::steady_clock::now()<deadline) {
            int n=operation();if(n>=0)return n;
            if((n!=voxgie::secure_want_read && n!=voxgie::secure_want_write) || !voxgie::secure_wait(fd,n,100))return voxgie::secure_error;
        }
        return voxgie::secure_error;
    };
    std::cerr << "Connected. Commands: HELLO, GET x y z, SET x y z material, CHUNK x y z, STATS; Ctrl-D to exit.\n";
    std::string line, pending;
    while (std::getline(std::cin, line)) {
        if (line.size() > 256) { std::cerr << "Request too long (max 256 bytes)\n"; continue; }
        line += '\n'; std::size_t sent = 0;
        while (sent < line.size()) {
            auto n = tls?secure_io([&]{return tls->write(line.data()+sent,line.size()-sent);}):static_cast<int>(send(fd,line.data()+sent,line.size()-sent,0));
            if (n <= 0) { std::cerr << "Connection lost\n"; net_close(fd); return 1; }
            sent += static_cast<std::size_t>(n);
        }
        while (pending.find('\n') == std::string::npos) {
            char buf[4096]; auto n = tls?secure_io([&]{return tls->read(buf,sizeof(buf));}):static_cast<int>(recv(fd,buf,sizeof(buf),0));
            if (n <= 0) { std::cerr << "Connection lost\n"; net_close(fd); return 1; }
            pending.append(buf, static_cast<std::size_t>(n));
            if (pending.size() > 4194304) { std::cerr << "Response too long\n"; net_close(fd); return 1; }
        }
        auto end = pending.find('\n');
        log.request("client",host,std::string_view(line).substr(0,line.size()-1),std::string_view(pending).substr(0,end));
        std::cout << pending.substr(0, end) << std::endl;
        pending.erase(0, end + 1);
    }
    net_close(fd);
    log.write("client_stop",{{"result","0"}});
}
