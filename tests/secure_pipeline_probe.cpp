#include "voxgie/secure_transport.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <iostream>
#include <string>
using namespace voxgie;
int main(int argc,char** argv) {
    if(argc!=3)return 1;unsigned port=0;std::string raw=argv[1];auto [p,ec]=std::from_chars(raw.data(),raw.data()+raw.size(),port);
    if(ec!=std::errc{} || p!=raw.data()+raw.size() || port==0 || port>65535)return 1;
    NetRuntime net;if(!net.ok)return 2;std::string error;auto config=SecureConfig::load(argv[2],false,error);if(!config)return 3;
    Socket fd=socket(AF_INET,SOCK_STREAM,0);if(fd==invalid_socket)return 4;
    struct Close {Socket fd;~Close(){net_close(fd);}} close{fd};
    sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);addr.sin_port=htons(static_cast<unsigned short>(port));
    if(connect(fd,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))!=0 || !net_nonblocking(fd))return 5;
    SecureStream tls(config,fd);auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    auto operation=[&](auto fn) {while(std::chrono::steady_clock::now()<deadline){int n=fn();if(n>=0)return n;if(!secure_wait(fd,n,100))return secure_error;}return secure_error;};
    if(operation([&]{return tls.handshake();})!=1)return 6;
    std::string request="HELLO 11\n";
    for(int i=0;i<5;++i)request+="CHUNK 0 6 0\n";
    for(int i=0;i<20;++i)request+="GET 1 1000000 1\n";
    std::size_t sent=0;while(sent<request.size()) {int n=operation([&]{return tls.write(request.data()+sent,request.size()-sent);});if(n<=0)return 7;sent+=n;}
    std::string response;char buf[37];int lines=0;
    while(lines<26 && response.size()<50000) {int n=operation([&]{return tls.read(buf,sizeof(buf));});if(n<=0)return 8;response.append(buf,n);lines+=std::count(buf,buf+n,'\n');}
    if(lines!=26 || !response.starts_with("OK VOXGIE 11\n"))return 9;
    auto pos=response.find('\n')+1;
    for(int i=0;i<5;++i) {auto end=response.find('\n',pos);if(end==std::string::npos || end-pos!=8195 || response.substr(pos,3)!="OK ")return 10;pos=end+1;}
    for(int i=0;i<20;++i) {auto end=response.find('\n',pos);if(end==std::string::npos || response.substr(pos,end-pos)!="OK 0")return 11;pos=end+1;}
    std::cout<<"Pipelined TLS requests and large responses verified\n";return 0;
}
