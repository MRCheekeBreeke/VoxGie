#include "voxgie/secure_transport.hpp"
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/ssl.h>
#include <mbedtls/ssl_ciphersuites.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/pk.h>
#include <mbedtls/ecp.h>
#include <array>
#include <cstdio>
#include <chrono>
#include <ctime>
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
constexpr int cert_suites[]={MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,0};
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
namespace {
std::FILE* exclusive_file(const std::filesystem::path& path) {
#ifdef _WIN32
    int fd=_wopen(path.c_str(),_O_CREAT|_O_EXCL|_O_WRONLY|_O_BINARY,_S_IREAD|_S_IWRITE);
    std::FILE* f=fd<0?nullptr:_fdopen(fd,"wb");if(fd>=0 && !f)_close(fd);
#else
    int fd=open(path.c_str(),O_CREAT|O_EXCL|O_WRONLY,0600);
    std::FILE* f=fd<0?nullptr:fdopen(fd,"wb");if(fd>=0 && !f)close(fd);
#endif
    return f;
}
bool read_pem(const std::filesystem::path& path,std::vector<unsigned char>& out) {
    std::ifstream file(path,std::ios::binary);if(!file)return false;
    out.resize(32769);file.read(reinterpret_cast<char*>(out.data()),out.size());auto n=file.gcount();
    if(n<=0 || n>32768 || file.bad()) {mbedtls_platform_zeroize(out.data(),out.size());return false;}
    out.resize(static_cast<std::size_t>(n)+1);out.back()=0;return true;
}
}
bool generate_certificate_pair(const std::filesystem::path& cert_path,const std::filesystem::path& key_path,std::string& error) {
    if(cert_path==key_path) {error="certificate and key paths must differ";return false;}
    mbedtls_entropy_context entropy;mbedtls_ctr_drbg_context rng;mbedtls_pk_context key;mbedtls_x509write_cert cert;
    mbedtls_entropy_init(&entropy);mbedtls_ctr_drbg_init(&rng);mbedtls_pk_init(&key);mbedtls_x509write_crt_init(&cert);
    constexpr unsigned char personal[]="voxgie-cert-generator-v1";
    std::array<unsigned char,16> serial{};std::array<unsigned char,8192> pem_cert{},pem_key{};
    int rc=mbedtls_ctr_drbg_seed(&rng,mbedtls_entropy_func,&entropy,personal,sizeof(personal)-1);
    if(!rc)rc=mbedtls_pk_setup(&key,mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY));
    if(!rc)rc=mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1,mbedtls_pk_ec(key),mbedtls_ctr_drbg_random,&rng);
    if(!rc)rc=mbedtls_ctr_drbg_random(&rng,serial.data(),serial.size());serial[0]=(serial[0]&0x7f)|0x01;
    mbedtls_x509write_crt_set_version(&cert,MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&cert,MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&cert,&key);mbedtls_x509write_crt_set_issuer_key(&cert,&key);
    if(!rc)rc=mbedtls_x509write_crt_set_serial_raw(&cert,serial.data(),serial.size());
    if(!rc)rc=mbedtls_x509write_crt_set_subject_name(&cert,"CN=VoxGie");
    if(!rc)rc=mbedtls_x509write_crt_set_issuer_name(&cert,"CN=VoxGie");
    auto utc=[](std::time_t value,char (&out)[16]) {
        std::tm time{};
#ifdef _WIN32
        if(gmtime_s(&time,&value)!=0)return false;
#else
        if(!gmtime_r(&value,&time))return false;
#endif
        return std::strftime(out,sizeof(out),"%Y%m%d%H%M%S",&time)==14;
    };
    const auto now=std::chrono::system_clock::now();
    auto from=std::chrono::system_clock::to_time_t(now-std::chrono::hours(24));
    auto until=std::chrono::system_clock::to_time_t(now+std::chrono::hours(24*365*3));
    char valid_from[16]{},valid_to[16]{};
    if(!rc && (!utc(from,valid_from) || !utc(until,valid_to)))rc=-1;
    if(!rc)rc=mbedtls_x509write_crt_set_validity(&cert,valid_from,valid_to);
    if(!rc)rc=mbedtls_x509write_crt_set_basic_constraints(&cert,1,0);
    if(!rc)rc=mbedtls_x509write_crt_set_key_usage(&cert,MBEDTLS_X509_KU_DIGITAL_SIGNATURE|MBEDTLS_X509_KU_KEY_CERT_SIGN);
    if(!rc)rc=mbedtls_x509write_crt_pem(&cert,pem_cert.data(),pem_cert.size(),mbedtls_ctr_drbg_random,&rng);
    if(!rc)rc=mbedtls_pk_write_key_pem(&key,pem_key.data(),pem_key.size());
    mbedtls_x509write_crt_free(&cert);mbedtls_pk_free(&key);mbedtls_ctr_drbg_free(&rng);mbedtls_entropy_free(&entropy);
    if(rc!=0) {mbedtls_platform_zeroize(pem_key.data(),pem_key.size());error="certificate generation failed";return false;}
    auto* private_file=exclusive_file(key_path);
    if(!private_file) {mbedtls_platform_zeroize(pem_key.data(),pem_key.size());error="cannot create private key (exists or access denied)";return false;}
    auto* public_file=exclusive_file(cert_path);
    if(!public_file) {std::fclose(private_file);std::error_code ec;std::filesystem::remove(key_path,ec);mbedtls_platform_zeroize(pem_key.data(),pem_key.size());error="cannot create certificate (exists or access denied)";return false;}
    auto write=[](std::FILE* f,const unsigned char* data) {auto n=std::char_traits<char>::length(reinterpret_cast<const char*>(data));bool ok=std::fwrite(data,1,n,f)==n;if(std::fclose(f)!=0)ok=false;return ok;};
    bool key_ok=write(private_file,pem_key.data());mbedtls_platform_zeroize(pem_key.data(),pem_key.size());
    bool cert_ok=write(public_file,pem_cert.data());
    if(!key_ok || !cert_ok) {std::error_code ec;std::filesystem::remove(key_path,ec);std::filesystem::remove(cert_path,ec);error="certificate file write failed";return false;}
    return true;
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
    struct CertUser {std::string name;std::vector<unsigned char> der,pub;bool edit=false;};
    std::vector<User> users;std::vector<CertUser> cert_users;
    bool certificates=false,cert_server=false;
    mbedtls_entropy_context entropy;mbedtls_ctr_drbg_context rng;mbedtls_ssl_config config;
    mbedtls_x509_crt own,trust;mbedtls_pk_context private_key;
    Impl(){mbedtls_entropy_init(&entropy);mbedtls_ctr_drbg_init(&rng);mbedtls_ssl_config_init(&config);mbedtls_x509_crt_init(&own);mbedtls_x509_crt_init(&trust);mbedtls_pk_init(&private_key);}
    ~Impl(){mbedtls_ssl_config_free(&config);mbedtls_x509_crt_free(&own);mbedtls_x509_crt_free(&trust);mbedtls_pk_free(&private_key);mbedtls_ctr_drbg_free(&rng);mbedtls_entropy_free(&entropy);for(auto& u:users)mbedtls_platform_zeroize(u.key.data(),u.key.size());}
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
std::shared_ptr<SecureConfig> SecureConfig::load_certificates(const std::filesystem::path& cert_path,const std::filesystem::path& key_path,const std::filesystem::path& trust_path,bool server,std::string& error) {
    auto impl=std::make_unique<Impl>();impl->certificates=true;impl->cert_server=server;
    constexpr unsigned char personalization[]="voxgie-tls-certs-v1";
    int rc=mbedtls_ctr_drbg_seed(&impl->rng,mbedtls_entropy_func,&impl->entropy,personalization,sizeof(personalization)-1);
    std::vector<unsigned char> bytes;
    if(!rc && read_pem(cert_path,bytes))rc=mbedtls_x509_crt_parse(&impl->own,bytes.data(),bytes.size());else rc=-1;
    if(!rc && impl->own.next)rc=-1;
    bytes.clear();
    if(!rc && read_pem(key_path,bytes))rc=mbedtls_pk_parse_key(&impl->private_key,bytes.data(),bytes.size(),nullptr,0,mbedtls_ctr_drbg_random,&impl->rng);else rc=-1;
    if(!bytes.empty())mbedtls_platform_zeroize(bytes.data(),bytes.size());bytes.clear();
    if(!rc)rc=mbedtls_pk_check_pair(&impl->own.pk,&impl->private_key,mbedtls_ctr_drbg_random,&impl->rng);
    auto add_trust=[&](const std::filesystem::path& path,const std::string& name,bool edit) {
        std::vector<unsigned char> pem;if(!read_pem(path,pem))return false;
        mbedtls_x509_crt parsed;mbedtls_x509_crt_init(&parsed);
        int result=mbedtls_x509_crt_parse(&parsed,pem.data(),pem.size());
        if(result || parsed.next) {mbedtls_x509_crt_free(&parsed);return false;}
        Impl::CertUser user;user.name=name;user.edit=edit;
        user.der.assign(parsed.raw.p,parsed.raw.p+parsed.raw.len);
        user.pub.assign(parsed.pk_raw.p,parsed.pk_raw.p+parsed.pk_raw.len);
        if(user.pub.size()==impl->own.pk_raw.len && std::equal(user.pub.begin(),user.pub.end(),impl->own.pk_raw.p)) {mbedtls_x509_crt_free(&parsed);return false;}
        for(const auto& existing:impl->cert_users)if(existing.pub==user.pub) {mbedtls_x509_crt_free(&parsed);return false;}
        result=mbedtls_x509_crt_parse_der(&impl->trust,parsed.raw.p,parsed.raw.len);
        mbedtls_x509_crt_free(&parsed);
        if(result)return false;impl->cert_users.push_back(std::move(user));return true;
    };
    if(!rc && server) {
        std::error_code ec;auto size=std::filesystem::file_size(trust_path,ec);std::ifstream file(trust_path);
        if(ec || size>65536 || !file)rc=-1;
        std::string line;
        while(!rc && std::getline(file,line)) {
            if(line.empty() || line[0]=='#' || line=="\r")continue;
            std::istringstream in(line);std::string name,role,path,extra;
            if(!(in>>name>>role>>path) || (in>>extra) || !valid_secure_identity(name) || (role!="editor" && role!="viewer") || impl->cert_users.size()>=64) {rc=-1;break;}
            auto lower=[](unsigned char c){return c>='A' && c<='Z'?static_cast<unsigned char>(c+32):c;};
            for(const auto& user:impl->cert_users)if(user.name.size()==name.size() && std::equal(user.name.begin(),user.name.end(),name.begin(),[&](unsigned char a,unsigned char b){return lower(a)==lower(b);})) {rc=-1;break;}
            auto file_path=std::filesystem::path(path);if(file_path.is_relative())file_path=trust_path.parent_path()/file_path;
            if(!rc && !add_trust(file_path,name,role=="editor"))rc=-1;
        }
        if(file.bad() || impl->cert_users.empty())rc=-1;
    } else if(!rc && !add_trust(trust_path,"",true))rc=-1;
    if(!rc)rc=mbedtls_ssl_config_defaults(&impl->config,server?MBEDTLS_SSL_IS_SERVER:MBEDTLS_SSL_IS_CLIENT,MBEDTLS_SSL_TRANSPORT_STREAM,MBEDTLS_SSL_PRESET_DEFAULT);
    if(!rc) {
        mbedtls_ssl_conf_rng(&impl->config,mbedtls_ctr_drbg_random,&impl->rng);
        mbedtls_ssl_conf_min_tls_version(&impl->config,MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_max_tls_version(&impl->config,MBEDTLS_SSL_VERSION_TLS1_2);
        mbedtls_ssl_conf_ciphersuites(&impl->config,cert_suites);
        mbedtls_ssl_conf_authmode(&impl->config,MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&impl->config,&impl->trust,nullptr);
#if defined(MBEDTLS_SSL_RENEGOTIATION)
        mbedtls_ssl_conf_renegotiation(&impl->config,MBEDTLS_SSL_RENEGOTIATION_DISABLED);
#endif
        rc=mbedtls_ssl_conf_own_cert(&impl->config,&impl->own,&impl->private_key);
    }
    if(rc) {error="invalid certificate, private key or trust registry";return {};}
    return std::shared_ptr<SecureConfig>(new SecureConfig(std::move(impl)));
}
struct SecureStream::Impl {
    std::shared_ptr<SecureConfig> config;Socket socket;mbedtls_ssl_context ssl;PeerIdentity peer;bool ready=false,valid=false;
    Impl(std::shared_ptr<SecureConfig> cfg,Socket fd):config(std::move(cfg)),socket(fd) {
        mbedtls_ssl_init(&ssl);
        if(config && mbedtls_ssl_setup(&ssl,&config->impl_->config)==0) {
            mbedtls_ssl_set_bio(&ssl,&socket,callback_send,callback_recv,nullptr);mbedtls_ssl_set_user_data_p(&ssl,&peer);
            valid=!config->impl_->certificates || config->impl_->cert_server || mbedtls_ssl_set_hostname(&ssl,"VoxGie")==0;
        }
    }
    ~Impl(){mbedtls_ssl_free(&ssl);}
};
SecureStream::SecureStream(std::shared_ptr<SecureConfig> config,Socket socket):impl_(std::make_unique<Impl>(std::move(config),socket)){}
SecureStream::~SecureStream()=default;
bool SecureStream::valid() const {return impl_ && impl_->valid;}
int SecureStream::handshake() {
    if(!valid())return secure_error;
    auto result=mbedtls_ssl_handshake(&impl_->ssl);
    if(result==0) {
        if(impl_->config->impl_->certificates) {
            const auto* cert=mbedtls_ssl_get_peer_cert(&impl_->ssl);bool found=false;
            if(cert)for(const auto& user:impl_->config->impl_->cert_users)if(cert->raw.len==user.der.size() && std::equal(user.der.begin(),user.der.end(),cert->raw.p)) {
                impl_->peer.name=user.name;impl_->peer.edit=user.edit;found=true;break;
            }
            if(!found)return secure_error;
        }
        impl_->ready=true;return 1;
    }return convert(result);
}
int SecureStream::read(char* data,std::size_t size) {return !valid() || !impl_->ready?secure_error:convert(mbedtls_ssl_read(&impl_->ssl,reinterpret_cast<unsigned char*>(data),size));}
int SecureStream::write(const char* data,std::size_t size) {return !valid() || !impl_->ready?secure_error:convert(mbedtls_ssl_write(&impl_->ssl,reinterpret_cast<const unsigned char*>(data),size));}
std::string SecureStream::identity() const {return valid() && impl_->ready?impl_->peer.name:std::string{};}
bool SecureStream::can_edit() const {return valid() && impl_->ready && impl_->peer.edit;}
const char* SecureStream::protocol() const {return valid() && impl_->config->impl_->certificates?"TLS1.2 ECDHE-ECDSA CHACHA20-POLY1305":"TLS1.2 ECDHE-PSK CHACHA20-POLY1305";}
bool SecureStream::pending() const {return valid() && impl_->ready && mbedtls_ssl_check_pending(&impl_->ssl)!=0;}
bool secure_wait(Socket fd,int status,int timeout_ms) {
    if(status!=secure_want_read && status!=secure_want_write)return false;
    NetPoll pollfd{fd,static_cast<short>(status==secure_want_read?POLLIN:POLLOUT),0};
    auto n=net_poll(&pollfd,1,timeout_ms);return n>=0 && !(pollfd.revents & (POLLERR|POLLNVAL|POLLHUP));
}
}
