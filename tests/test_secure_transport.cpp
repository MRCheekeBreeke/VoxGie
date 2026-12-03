#include "voxgie/secure_transport.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <sys/stat.h>
#endif
using namespace voxgie;
using namespace std::chrono_literals;
void check(bool condition,const char* message) {if(!condition)throw std::runtime_error(message);}
struct Pair {
    Socket listener=invalid_socket,client=invalid_socket,server=invalid_socket;
    Pair() {
        listener=socket(AF_INET,SOCK_STREAM,0);check(listener!=invalid_socket,"listener");
        sockaddr_in addr{};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        check(bind(listener,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0 && listen(listener,1)==0,"bind/listen");
        NetSockLen n=sizeof(addr);check(getsockname(listener,reinterpret_cast<sockaddr*>(&addr),&n)==0,"getsockname");
        client=socket(AF_INET,SOCK_STREAM,0);check(client!=invalid_socket,"client socket");
        check(connect(client,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0,"connect");
        server=accept(listener,nullptr,nullptr);check(server!=invalid_socket,"accept");
        check(net_nonblocking(client) && net_nonblocking(server),"nonblocking");
    }
    ~Pair(){if(client!=invalid_socket)net_close(client);if(server!=invalid_socket)net_close(server);if(listener!=invalid_socket)net_close(listener);}
};
int main() {
    auto root=std::filesystem::temp_directory_path()/("voxgie-tls-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    try {
        NetRuntime net;check(net.ok,"network runtime");std::filesystem::create_directories(root);
        std::string error;auto key=root/"key",wrong=root/"wrong";
        check(generate_secure_key(key,error) && generate_secure_key(wrong,error),"generate keys");
        check(!generate_secure_key(key,error),"must not overwrite key");
#ifndef _WIN32
        struct stat st{};check(stat(key.c_str(),&st)==0 && (st.st_mode&077)==0,"key permissions");
#endif
        auto c=SecureConfig::load(key,false,error),s=SecureConfig::load(key,true,error),w=SecureConfig::load(wrong,false,error);
        check(c && s && w,"load keys");
        {std::ofstream invalid(root/"invalid");invalid<<std::string(64,'x');}
        check(!SecureConfig::load(root/"invalid",false,error),"reject malformed key");
        {
            Pair pair;SecureStream a(c,pair.client),b(s,pair.server);check(a.valid() && b.valid(),"stream setup");
            bool ca=false,sa=false;auto deadline=std::chrono::steady_clock::now()+10s;
            while((!ca || !sa) && std::chrono::steady_clock::now()<deadline) {
                if(!ca){int n=a.handshake();check(n!=secure_error,"client handshake");ca=n==1;}
                if(!sa){int n=b.handshake();check(n!=secure_error,"server handshake");sa=n==1;}
                std::this_thread::sleep_for(1ms);
            }
            check(ca && sa,"handshake timed out");
            std::vector<char> sent(200000),received(sent.size());for(std::size_t i=0;i<sent.size();++i)sent[i]=char((i*71)%251);
            std::size_t si=0,ri=0,pending=0;deadline=std::chrono::steady_clock::now()+10s;
            while(ri<received.size() && std::chrono::steady_clock::now()<deadline) {
                if(si<sent.size()) {
                    if(!pending)pending=std::min<std::size_t>(16384,sent.size()-si);
                    int n=a.write(sent.data()+si,pending);check(n!=secure_error && n!=0,"tls write");
                    if(n>0){si+=std::size_t(n);pending=0;}
                }
                int n=b.read(received.data()+ri,received.size()-ri);check(n!=secure_error && n!=0,"tls read");
                if(n>0)ri+=std::size_t(n);
                std::this_thread::sleep_for(1ms);
            }
            check(ri==sent.size() && received==sent,"TLS large transfer");
        }
        {
            Pair pair;SecureStream a(w,pair.client),b(s,pair.server);bool failed=false;auto deadline=std::chrono::steady_clock::now()+5s;
            while(!failed && std::chrono::steady_clock::now()<deadline) {
                int x=a.handshake(),y=b.handshake();check(x!=1 || y!=1,"wrong key authenticated");
                failed=x==secure_error || y==secure_error;std::this_thread::sleep_for(1ms);
            }
            check(failed,"wrong key not rejected");
        }
        {
            Pair pair;SecureStream b(s,pair.server);check(send(pair.client,"HELLO\n",6,0)==6,"plaintext send");
            auto deadline=std::chrono::steady_clock::now()+3s;bool failed=false;
            while(!failed && std::chrono::steady_clock::now()<deadline) {int n=b.handshake();failed=n==secure_error;std::this_thread::sleep_for(1ms);}
            check(failed,"plaintext was not rejected");
        }
        std::filesystem::remove_all(root);std::cout<<"TLS PSK authentication, plaintext rejection and fragmented transfer passed\n";return 0;
    } catch(const std::exception& e) {std::filesystem::remove_all(root);std::cerr<<e.what()<<'\n';return 1;}
}
