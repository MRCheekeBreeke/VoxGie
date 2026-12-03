#include "voxgie/secure_transport.hpp"
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/pk.h>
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
// Issue a different leaf using an allowed client's CA-capable certificate.
// A trust-chain-only server would accept it; exact pinning must reject it.
bool forge_leaf(const std::filesystem::path& subject_cert,const std::filesystem::path& issuer_cert,const std::filesystem::path& issuer_key,const std::filesystem::path& output) {
    auto read=[](const std::filesystem::path& path) {std::ifstream f(path,std::ios::binary);return std::string(std::istreambuf_iterator<char>(f),{});};
    auto subject=read(subject_cert),key=read(issuer_key);if(subject.empty() || key.empty())return false;
    mbedtls_entropy_context entropy;mbedtls_ctr_drbg_context rng;mbedtls_pk_context private_key;mbedtls_x509_crt subject_crt;mbedtls_x509write_cert writer;
    mbedtls_entropy_init(&entropy);mbedtls_ctr_drbg_init(&rng);mbedtls_pk_init(&private_key);mbedtls_x509_crt_init(&subject_crt);mbedtls_x509write_crt_init(&writer);
    const unsigned char personalization[]="voxgie-test-forgery";unsigned char serial[]={17};unsigned char output_pem[8192]{};
    int rc=mbedtls_ctr_drbg_seed(&rng,mbedtls_entropy_func,&entropy,personalization,sizeof(personalization)-1);
    if(!rc)rc=mbedtls_x509_crt_parse(&subject_crt,reinterpret_cast<const unsigned char*>(subject.c_str()),subject.size()+1);
    if(!rc)rc=mbedtls_pk_parse_key(&private_key,reinterpret_cast<const unsigned char*>(key.c_str()),key.size()+1,nullptr,0,mbedtls_ctr_drbg_random,&rng);
    mbedtls_x509write_crt_set_version(&writer,MBEDTLS_X509_CRT_VERSION_3);mbedtls_x509write_crt_set_md_alg(&writer,MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&writer,&subject_crt.pk);mbedtls_x509write_crt_set_issuer_key(&writer,&private_key);
    if(!rc)rc=mbedtls_x509write_crt_set_serial_raw(&writer,serial,sizeof(serial));
    if(!rc)rc=mbedtls_x509write_crt_set_subject_name(&writer,"CN=VoxGie");
    if(!rc)rc=mbedtls_x509write_crt_set_issuer_name(&writer,"CN=VoxGie");
    if(!rc)rc=mbedtls_x509write_crt_set_validity(&writer,"20200101000000","20491231235959");
    if(!rc)rc=mbedtls_x509write_crt_set_basic_constraints(&writer,0,-1);
    if(!rc)rc=mbedtls_x509write_crt_set_key_usage(&writer,MBEDTLS_X509_KU_DIGITAL_SIGNATURE);
    if(!rc)rc=mbedtls_x509write_crt_pem(&writer,output_pem,sizeof(output_pem),mbedtls_ctr_drbg_random,&rng);
    mbedtls_x509write_crt_free(&writer);mbedtls_x509_crt_free(&subject_crt);mbedtls_pk_free(&private_key);mbedtls_ctr_drbg_free(&rng);mbedtls_entropy_free(&entropy);
    if(rc)return false;
    auto ca=read(issuer_cert);mbedtls_x509_crt leaf,trust;mbedtls_x509_crt_init(&leaf);mbedtls_x509_crt_init(&trust);
    rc=mbedtls_x509_crt_parse(&leaf,output_pem,std::char_traits<char>::length(reinterpret_cast<const char*>(output_pem))+1);
    if(!rc)rc=mbedtls_x509_crt_parse(&trust,reinterpret_cast<const unsigned char*>(ca.c_str()),ca.size()+1);
    uint32_t flags=0;if(!rc)rc=mbedtls_x509_crt_verify(&leaf,&trust,nullptr,nullptr,&flags,nullptr,nullptr);
    mbedtls_x509_crt_free(&leaf);mbedtls_x509_crt_free(&trust);if(rc || flags)return false;
    std::ofstream f(output,std::ios::binary);f<<reinterpret_cast<const char*>(output_pem);return bool(f);
}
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
            auto server_cert=root/"server.crt",server_key=root/"server.key",client_cert=root/"client.crt",client_key=root/"client.key",other_cert=root/"other.crt",other_key=root/"other.key";
            check(generate_certificate_pair(server_cert,server_key,error) && generate_certificate_pair(client_cert,client_key,error) && generate_certificate_pair(other_cert,other_key,error),"generate certificates");
            check(!generate_certificate_pair(server_cert,server_key,error),"certificates not overwritten");
            {std::ofstream registry(root/"cert-users");registry<<"Reader viewer client.crt\n";}
            auto server_cfg=SecureConfig::load_certificates(server_cert,server_key,root/"cert-users",true,error);
            auto client_cfg=SecureConfig::load_certificates(client_cert,client_key,server_cert,false,error);
            auto stranger=SecureConfig::load_certificates(other_cert,other_key,server_cert,false,error);
            check(server_cfg && client_cfg && stranger,"load certificate identities");
            check(!SecureConfig::load_certificates(client_cert,other_key,server_cert,false,error),"certificate key mismatch");
            {
                Pair pair;SecureStream a(client_cfg,pair.client),b(server_cfg,pair.server);bool ca=false,sa=false;auto deadline=std::chrono::steady_clock::now()+5s;
                while((!ca || !sa) && std::chrono::steady_clock::now()<deadline) {
                    if(!ca){int n=a.handshake();check(n!=secure_error,"certificate client handshake");ca=n==1;}
                    if(!sa){int n=b.handshake();check(n!=secure_error,"certificate server handshake");sa=n==1;}
                    std::this_thread::sleep_for(1ms);
                }
                check(ca && sa && b.identity()=="Reader" && !b.can_edit(),"certificate identity and role");
            }
            {
                auto forged=root/"forged.crt";check(forge_leaf(other_cert,client_cert,client_key,forged),"forge certificate under allowed client");
                auto attacker=SecureConfig::load_certificates(forged,other_key,server_cert,false,error);check(bool(attacker),"load forged leaf");
                Pair pair;SecureStream a(attacker,pair.client),b(server_cfg,pair.server);bool ca=false,failed=false,sa=false;auto deadline=std::chrono::steady_clock::now()+5s;
                while(!failed && !sa && std::chrono::steady_clock::now()<deadline) {
                    if(!ca){int x=a.handshake();if(x==secure_error)failed=true;else ca=x==1;}
                    int y=b.handshake();if(y==secure_error)failed=true;else sa=y==1;
                    std::this_thread::sleep_for(1ms);
                }
                check(failed && !sa,"signed but unpinned certificate rejected");
            }
            {
                Pair pair;SecureStream a(stranger,pair.client),b(server_cfg,pair.server);bool failed=false;auto deadline=std::chrono::steady_clock::now()+5s;
                while(!failed && std::chrono::steady_clock::now()<deadline) {int x=a.handshake(),y=b.handshake();failed=x==secure_error || y==secure_error;std::this_thread::sleep_for(1ms);}
                check(failed,"unknown certificate rejected");
            }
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
