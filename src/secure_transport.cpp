#include "voxgie/secure_transport.hpp"
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/ssl.h>
#include <mbedtls/ssl_ciphersuites.h>
#include <array>
#include <cstdio>
#include <fstream>
#include <limits>
#include <sstream>
#include <vector>
#include <utility>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace voxgie {
namespace {
constexpr unsigned char identity[]="voxgie-v1";
constexpr int suites[]={MBEDTLS_TLS_ECDHE_PSK_WITH_CHACHA20_POLY1305_SHA256,0};
int callback_send(void* context,const unsigned char* data,std::size_t size) {
    auto fd=*static_cast<Socket*>(context);
    auto n=send(fd,reinterpret_cast<const char*>(data),static_cast<int>(size),0);
    if(n>=0)return static_cast<int>(n);
    return net_retry(net_error())?MBEDTLS_ERR_SSL_WANT_WRITE:MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}
int callback_recv(void* context,unsigned char* data,std::size_t size) {
    auto fd=*static_cast<Socket*>(context);
    auto n=recv(fd,reinterpret_cast<char*>(data),static_cast<int>(size),0);
    if(n>=0)return static_cast<int>(n);
    return net_retry(net_error())?MBEDTLS_ERR_SSL_WANT_READ:MBEDTLS_ERR_SSL_INTERNAL_ERROR;
}
int convert(int value) {
    if(value==MBEDTLS_ERR_SSL_WANT_READ)return secure_want_read;
    if(value==MBEDTLS_ERR_SSL_WANT_WRITE)return secure_want_write;
    if(value==MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)return 0;
    return value<0?secure_error:value;
}
bool read_key(const std::filesystem::path& path,std::array<unsigned char,32>& key) {
    std::ifstream in(path,std::ios::binary);if(!in)return false;
    std::array<char,67> text{};in.read(text.data(),text.size());auto n=in.gcount();
    if(n==66 && text[64]=='\r' && text[65]=='\n')n=64;
    else if(n==65 && text[64]=='\n')n=64;
    if(n!=64) {mbedtls_platform_zeroize(text.data(),text.size());return false;}
    auto hex=[](char c)->int {return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;};
    bool ok=true;
    for(std::size_t i=0;i<key.size();++i) {auto a=hex(text[2*i]),b=hex(text[2*i+1]);if(a<0 || b<0) {ok=false;break;}key[i]=static_cast<unsigned char>((a<<4)|b);}
    mbedtls_platform_zeroize(text.data(),text.size());return ok;
}
}
bool generate_secure_key(const std::filesystem::path& path,std::string& error) {
    mbedtls_entropy_context entropy;mbedtls_ctr_drbg_context rng;
    mbedtls_entropy_init(&entropy);mbedtls_ctr_drbg_init(&rng);
    constexpr unsigned char personalization[]="voxgie-key-generator-v1";
    std::array<unsigned char,32> key{};std::array<char,65> text{};
    int rc=mbedtls_ctr_drbg_seed(&rng,mbedtls_entropy_func,&entropy,personalization,sizeof(personalization)-1);
    if(rc==0)rc=mbedtls_ctr_drbg_random(&rng,key.data(),key.size());
    mbedtls_ctr_drbg_free(&rng);mbedtls_entropy_free(&entropy);
    if(rc!=0) {mbedtls_platform_zeroize(key.data(),key.size());error="secure random generator failed";return false;}
    constexpr char hex[]="0123456789abcdef";for(std::size_t i=0;i<key.size();++i) {text[2*i]=hex[key[i]>>4];text[2*i+1]=hex[key[i]&15];}text[64]='\n';
    mbedtls_platform_zeroize(key.data(),key.size());
#ifdef _WIN32
    int fd=_wopen(path.c_str(),_O_CREAT|_O_EXCL|_O_WRONLY|_O_BINARY,_S_IREAD|_S_IWRITE);
    std::FILE* file=fd<0?nullptr:_fdopen(fd,"wb");if(fd>=0 && !file)_close(fd);
#else
    int fd=open(path.c_str(),O_CREAT|O_EXCL|O_WRONLY,0600);
    std::FILE* file=fd<0?nullptr:fdopen(fd,"wb");if(fd>=0 && !file)close(fd);
#endif
    if(!file) {mbedtls_platform_zeroize(text.data(),text.size());error="cannot create key file (already exists or access denied)";return false;}
    bool ok=std::fwrite(text.data(),1,text.size(),file)==text.size();
    mbedtls_platform_zeroize(text.data(),text.size());
    if(std::fclose(file)!=0)ok=false;
    if(!ok)error="key file write failed; remove incomplete file";
    return ok;
}
bool valid_secure_identity(std::string_view id) {
    if(id.empty() || id.size()>16)return false;
    for(unsigned char c:id)if(!((c>='A' && c<='Z') || (c>='a' && c<='z') || (c>='0' && c<='9') || c=='_' || c=='-'))return false;
    return true;
}
namespace {
struct PeerIdentity {std::string name;bool edit=true;};
}
struct SecureConfig::Impl {
    struct User {std::string name;std::array<unsigned char,32> key{};bool edit=false;};
    std::vector<User> users;
    mbedtls_entropy_context entropy;mbedtls_ctr_drbg_context rng;mbedtls_ssl_config config;
    Impl(){mbedtls_entropy_init(&entropy);mbedtls_ctr_drbg_init(&rng);mbedtls_ssl_config_init(&config);}
    ~Impl(){mbedtls_ssl_config_free(&config);mbedtls_ctr_drbg_free(&rng);mbedtls_entropy_free(&entropy);for(auto& u:users)mbedtls_platform_zeroize(u.key.data(),u.key.size());}
    static int select_user(void* data,mbedtls_ssl_context* ssl,const unsigned char* identity,std::size_t len) {
        auto& self=*static_cast<Impl*>(data);
        auto* peer=static_cast<PeerIdentity*>(mbedtls_ssl_get_user_data_p(ssl));
        if(!peer || len==0 || len>16)return -1;
        for(const auto& user:self.users)if(user.name.size()==len && std::equal(user.name.begin(),user.name.end(),identity)) {
            int rc=mbedtls_ssl_set_hs_psk(ssl,user.key.data(),user.key.size());
            if(!rc){peer->name=user.name;peer->edit=user.edit;}return rc;
        }
        return -1;
    }
};
SecureConfig::SecureConfig(std::unique_ptr<Impl> impl):impl_(std::move(impl)){}
SecureConfig::~SecureConfig()=default;
std::shared_ptr<SecureConfig> SecureConfig::load(const std::filesystem::path& path,bool server,std::string& error,std::string_view user_identity) {
    if(!user_identity.empty() && (server || !valid_secure_identity(user_identity))) {error="invalid secure identity";return {};}

    std::array<unsigned char,32> key{};
    if(!read_key(path,key)) {mbedtls_platform_zeroize(key.data(),key.size());error="invalid key file (expected 64 hex digits)";return {};}
    auto impl=std::make_unique<Impl>();constexpr unsigned char personalization[]="voxgie-tls-psk-v1";
    int rc=mbedtls_ctr_drbg_seed(&impl->rng,mbedtls_entropy_func,&impl->entropy,personalization,sizeof(personalization)-1);
    if(!rc)rc=mbedtls_ssl_config_defaults(&impl->config,server?MBEDTLS_SSL_IS_SERVER:MBEDTLS_SSL_IS_CLIENT,MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT);
    if(!rc) {
        mbedtls_ssl_conf_rng(&impl->config,mbedtls_ctr_drbg_random,&impl->rng);
        mbedtls_ssl_conf_min_tls_version(&impl->config,MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_max_tls_version(&impl->config,MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_ciphersuites(&impl->config,suites);
#if defined(MBEDTLS_SSL_RENEGOTIATION)
        mbedtls_ssl_conf_renegotiation(&impl->config,MBEDTLS_SSL_RENEGOTIATION_DISABLED);
#endif
        const auto* id=user_identity.empty()?identity:reinterpret_cast<const unsigned char*>(user_identity.data());
        auto id_size=user_identity.empty()?sizeof(identity)-1:user_identity.size();
        rc=mbedtls_ssl_conf_psk(&impl->config,key.data(),key.size(),id,id_size);
    }
    mbedtls_platform_zeroize(key.data(),key.size());
    if(rc!=0) {error="secure transport initialization failed";return {};}
    return std::shared_ptr<SecureConfig>(new SecureConfig(std::move(impl)));
}
std::shared_ptr<SecureConfig> SecureConfig::load_users(const std::filesystem::path& path,std::string& error) {
    std::error_code ec;auto size=std::filesystem::file_size(path,ec);
    if(ec || size>65536) {error="cannot read secure user registry";return {};}
    std::ifstream file(path);if(!file) {error="cannot read secure user registry";return {};}
    auto impl=std::make_unique<Impl>();impl->users.reserve(64);
    std::string line;
    while(std::getline(file,line)) {
        if(line.empty() || line[0]=='#' || line=="\r")continue;
        std::istringstream in(line);std::string name,role,key_path,extra;
        if(!(in>>name>>role>>key_path) || (in>>extra) || !valid_secure_identity(name) || (role!="editor" && role!="viewer") || impl->users.size()>=64) {error="invalid secure user registry";return {};}
        auto lower=[](unsigned char c){return c>='A' && c<='Z'?static_cast<unsigned char>(c+32):c;};
        for(const auto& user:impl->users)if(user.name.size()==name.size() && std::equal(user.name.begin(),user.name.end(),name.begin(),[&](unsigned char a,unsigned char b){return lower(a)==lower(b);})) {error="duplicate secure identity";return {};}
        impl->users.emplace_back();auto& user=impl->users.back();user.name=name;user.edit=role=="editor";
        auto key=std::filesystem::path(key_path);if(key.is_relative())key=path.parent_path()/key;
        if(!read_key(key,user.key)) {error="invalid secure user key file";return {};}
        for(std::size_t i=0;i+1<impl->users.size();++i)if(impl->users[i].key==user.key) {error="duplicate secure user key";return {};}
    }
    if(file.bad() || impl->users.empty()) {error="empty or unreadable secure user registry";return {};}
    constexpr unsigned char personalization[]="voxgie-tls-users-v1";
    int rc=mbedtls_ctr_drbg_seed(&impl->rng,mbedtls_entropy_func,&impl->entropy,personalization,sizeof(personalization)-1);
    if(!rc)rc=mbedtls_ssl_config_defaults(&impl->config,MBEDTLS_SSL_IS_SERVER,MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT);
    if(!rc) {
        mbedtls_ssl_conf_rng(&impl->config,mbedtls_ctr_drbg_random,&impl->rng);
        mbedtls_ssl_conf_min_tls_version(&impl->config,MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_max_tls_version(&impl->config,MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_ciphersuites(&impl->config,suites);
#if defined(MBEDTLS_SSL_RENEGOTIATION)
        mbedtls_ssl_conf_renegotiation(&impl->config,MBEDTLS_SSL_RENEGOTIATION_DISABLED);
#endif
        mbedtls_ssl_conf_psk_cb(&impl->config,Impl::select_user,impl.get());
    }
    if(rc!=0) {error="secure transport initialization failed";return {};}
    return std::shared_ptr<SecureConfig>(new SecureConfig(std::move(impl)));
}
struct SecureStream::Impl {
    std::shared_ptr<SecureConfig> config;Socket socket;mbedtls_ssl_context ssl;PeerIdentity peer;bool ready=false,valid=false;
    Impl(std::shared_ptr<SecureConfig> cfg,Socket fd):config(std::move(cfg)),socket(fd) {
        mbedtls_ssl_init(&ssl);
        if(config && mbedtls_ssl_setup(&ssl,&config->impl_->config)==0) {mbedtls_ssl_set_bio(&ssl,&socket,callback_send,callback_recv,nullptr);mbedtls_ssl_set_user_data_p(&ssl,&peer);valid=true;}
    }
    ~Impl(){mbedtls_ssl_free(&ssl);}
};
SecureStream::SecureStream(std::shared_ptr<SecureConfig> config,Socket socket):impl_(std::make_unique<Impl>(std::move(config),socket)){}
SecureStream::~SecureStream()=default;
bool SecureStream::valid() const {return impl_ && impl_->valid;}
int SecureStream::handshake() {
    if(!valid())return secure_error;
    auto result=mbedtls_ssl_handshake(&impl_->ssl);
    if(result==0) {impl_->ready=true;return 1;}return convert(result);
}
int SecureStream::read(char* data,std::size_t size) {return !valid() || !impl_->ready?secure_error:convert(mbedtls_ssl_read(&impl_->ssl,reinterpret_cast<unsigned char*>(data),size));}
int SecureStream::write(const char* data,std::size_t size) {return !valid() || !impl_->ready?secure_error:convert(mbedtls_ssl_write(&impl_->ssl,reinterpret_cast<const unsigned char*>(data),size));}
std::string SecureStream::identity() const {return valid() && impl_->ready?impl_->peer.name:std::string{};}
bool SecureStream::can_edit() const {return valid() && impl_->ready && impl_->peer.edit;}
bool SecureStream::pending() const {return valid() && impl_->ready && mbedtls_ssl_check_pending(&impl_->ssl)!=0;}
bool secure_wait(Socket fd,int status,int timeout_ms) {
    if(status!=secure_want_read && status!=secure_want_write)return false;
    NetPoll pollfd{fd,static_cast<short>(status==secure_want_read?POLLIN:POLLOUT),0};
    auto n=net_poll(&pollfd,1,timeout_ms);return n>=0 && !(pollfd.revents & (POLLERR|POLLNVAL|POLLHUP));
}
}
