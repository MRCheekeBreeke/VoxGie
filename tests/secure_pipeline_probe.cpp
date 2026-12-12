#include "voxgie/secure_transport.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <iostream>
#include <string>
using namespace voxgie;
int main(int argc,char** argv) {
    if(argc!=3 && (argc!=4 || (std::string(argv[3])!="--partial" && std::string(argv[3])!="--write-burst" && std::string(argv[3])!="--read-burst" && std::string(argv[3])!="--break-order")))return 1;unsigned port=0;std::string raw=argv[1];auto [p,ec]=std::from_chars(raw.data(),raw.data()+raw.size(),port);
    if(ec!=std::errc{} || p!=raw.data()+raw.size() || port==0 || port>65535)return 1;
    NetRuntime net;if(!net.ok)return 2;std::string error;auto config=SecureConfig::load(argv[2],false,error);if(!config)return 3;
    Socket fd=socket(AF_INET,SOCK_STREAM,0);if(fd==invalid_socket)return 4;
    struct Close {Socket fd;~Close(){net_close(fd);}} close{fd};
    sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);addr.sin_port=htons(static_cast<unsigned short>(port));
    if(connect(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))!=0 || !net_nonblocking(fd))return 5;
    SecureStream tls(config,fd);auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(argc==4?26:15);
    auto operation=[&](auto fn) {while(std::chrono::steady_clock::now()<deadline){int n=fn();if(n>=0)return n;if(!secure_wait(fd,n,100))return secure_error;}return secure_error;};
    if(operation([&]{return tls.handshake();})!=1)return 6;
    if(argc==4 && std::string(argv[3])=="--partial") {
        const char partial='X';
        if(operation([&]{return tls.write(&partial,1);})!=1)return 12;
        auto start=std::chrono::steady_clock::now();char ch;
        int n=operation([&]{return tls.read(&ch,1);});
        auto elapsed=std::chrono::steady_clock::now()-start;
        if(n>0 || elapsed<std::chrono::seconds(14) || elapsed>std::chrono::seconds(25))return 13;
        std::cout<<"TLS incomplete request timed out\n";return 0;
    }
    if(argc==4 && std::string(argv[3])=="--break-order") {
        const std::string request="HELLO\nSET 800 1000000 0 3\nGET 800 1000000 0\nBREAK 800 1000000 0 0\nGET 800 1000000 0\n";
        std::size_t sent=0;
        while(sent<request.size()) {int n=operation([&]{return tls.write(request.data()+sent,request.size()-sent);});if(n<=0)return 22;sent+=n;}
        std::string response;char buf[128];int lines=0;
        while(lines<5 && response.size()<1024) {int n=operation([&]{return tls.read(buf,sizeof(buf));});if(n<=0)return 23;response.append(buf,n);lines+=std::count(buf,buf+n,'\n');}
        if(response!="OK VOXGIE 8\nOK\nOK 3\nOK 1\nOK 0\n")return 24;
        std::cout<<"TLS pipelined edit order verified\n";return 0;
    }
    if(argc==4 && std::string(argv[3])=="--read-burst") {
        std::string burst;for(int i=0;i<1800;++i)burst+="GET 1 1000000 1\n";
        std::size_t offset=0;
        while(offset<burst.size()) {int n=operation([&]{return tls.write(burst.data()+offset,burst.size()-offset);});if(n<=0)return 19;offset+=n;}
        std::string replies;char buffer[1024];unsigned lines=0;
        while(lines<1800 && replies.size()<20000) {int n=operation([&]{return tls.read(buffer,sizeof(buffer));});if(n<=0)return 20;replies.append(buffer,n);lines+=std::count(buffer,buffer+n,'\n');}
        std::string expected;for(int i=0;i<1800;++i)expected+="OK 0\n";
        if(replies!=expected)return 21;
        std::cout<<"Secure request throttling preserved 1800 ordered replies\n";return 0;
    }
    if(argc==4) {
        constexpr int kBurstEdits = 200;
        std::string burst;
        for(int i=0;i<kBurstEdits;++i) {
            const char* prefix = (i%2) ? "  " : "\v";
            const char* mat = (i==0) ? "22\n" : "23\n";
            burst += prefix;
            burst += "SET 1000 1000000 1 ";
            burst += mat;
        }
        burst+="GET 1 1000000 1\n";
        std::size_t offset=0;
        while(offset<burst.size()) {int n=operation([&]{return tls.write(burst.data()+offset,burst.size()-offset);});if(n<=0)return 14;offset+=n;}
        std::string replies;char buffer[1024];unsigned lines=0;
        while(lines<static_cast<unsigned>(kBurstEdits+1) && replies.size()<8192) {int n=operation([&]{return tls.read(buffer,sizeof(buffer));});if(n<=0)return 15;replies.append(buffer,n);lines+=std::count(buffer,buffer+n,'\n');}
        int limited=0,ok=0;std::size_t at=0;
        for(int i=0;i<kBurstEdits;++i) {auto end=replies.find('\n',at);if(end==std::string::npos)return 16;auto line=replies.substr(at,end-at);if(line=="ERR rate")++limited;else if(line=="OK")++ok;else return 17;at=end+1;}
        if(!limited || !ok || replies.substr(at)!="OK 0\n")return 18;
        std::cout<<"TLS edits rate-limited: "<<ok<<" accepted, "<<limited<<" rejected\n";return 0;
    }
    std::string request="HELLO 11\n";
    for(int i=0;i<50;++i)request+="CHUNK 0 6 0\n";
    for(int i=0;i<20;++i)request+="GET 1 1000000 1\n";
    std::size_t sent=0;while(sent<request.size()) {int n=operation([&]{return tls.write(request.data()+sent,request.size()-sent);});if(n<=0)return 7;sent+=n;}
    std::string response;char buf[37];int lines=0;
    while(lines<71 && response.size()<500000) {int n=operation([&]{return tls.read(buf,sizeof(buf));});if(n<=0)return 8;response.append(buf,n);lines+=std::count(buf,buf+n,'\n');}
    if(lines!=71 || !response.starts_with("OK VOXGIE 11\n"))return 9;
    auto pos=response.find('\n')+1;
    for(int i=0;i<50;++i) {auto end=response.find('\n',pos);if(end==std::string::npos || end-pos!=8195 || response.substr(pos,3)!="OK ")return 10;pos=end+1;}
    for(int i=0;i<20;++i) {auto end=response.find('\n',pos);if(end==std::string::npos || response.substr(pos,end-pos)!="OK 0")return 11;pos=end+1;}
    std::cout<<"Pipelined TLS requests and large responses verified\n";return 0;
}
