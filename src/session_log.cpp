#include "voxgie/session_log.hpp"
#include "voxgie/social.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <system_error>
#ifdef _WIN32
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace voxgie {
namespace {
constexpr std::size_t max_bytes=8*1024*1024;
std::string json(std::string_view text) {
    std::string out="\""; constexpr char hex[]="0123456789abcdef";
    for(std::size_t i=0;i<text.size();) {
        unsigned char c=static_cast<unsigned char>(text[i]);
        if(c<128) {
            if(c=='"' || c=='\\') {out+='\\';out+=static_cast<char>(c);}
            else if(c<32) {out+="\\u00";out+=hex[c>>4];out+=hex[c&15];}
            else out+=static_cast<char>(c);
            ++i;continue;
        }
        std::size_t count=c>=0xc2 && c<=0xdf?2:c>=0xe0 && c<=0xef?3:c>=0xf0 && c<=0xf4?4:0;
        bool valid=count && i+count<=text.size();
        if(valid) for(std::size_t j=1;j<count;++j) if((static_cast<unsigned char>(text[i+j])&0xc0)!=0x80) valid=false;
        if(valid && count>=3) {
            auto d=static_cast<unsigned char>(text[i+1]);
            if((c==0xe0 && d<0xa0) || (c==0xed && d>=0xa0) || (c==0xf0 && d<0x90) || (c==0xf4 && d>=0x90))valid=false;
        }
        if(valid) {out.append(text.substr(i,count));i+=count;}
        else {out+="\\ufffd";++i;}
    }
    return out+'"';
}
std::filesystem::path log_directory() {
#ifdef _WIN32
    if(auto p=_wgetenv(L"VOXGIE_LOG_DIR");p && *p)return p;
    if(auto p=_wgetenv(L"LOCALAPPDATA");p && *p)return std::filesystem::path(p)/L"VoxGie"/L"logs";
#else
    if(auto p=std::getenv("VOXGIE_LOG_DIR");p && *p)return p;
    if(auto p=std::getenv("XDG_STATE_HOME");p && *p)return std::filesystem::path(p)/"voxgie"/"logs";
    if(auto p=std::getenv("HOME");p && *p)return std::filesystem::path(p)/".local"/"state"/"voxgie"/"logs";
#endif
    return {};
}
std::string timestamp() {
    auto now=std::chrono::system_clock::now();
    auto seconds=std::chrono::system_clock::to_time_t(now);std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm,&seconds);
#else
    gmtime_r(&seconds,&tm);
#endif
    auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count()%1000;
    std::ostringstream out;out<<std::put_time(&tm,"%Y-%m-%dT%H:%M:%S")<<'.'<<std::setw(3)<<std::setfill('0')<<ms<<'Z';return out.str();
}
}
SessionLog::SessionLog(std::string_view role,bool enabled) {
    if(!enabled)return;
    if(role!="client" && role!="server")return;
    std::error_code ec;auto directory=log_directory();if(directory.empty())return;
    bool created=std::filesystem::create_directories(directory,ec);if(ec)return;
#ifndef _WIN32
    // Existing directory permissions are left unchanged; files are always private.
    if(created) chmod(directory.c_str(),0700);
    auto pid=static_cast<unsigned long>(getpid());
#else
    (void)created;
    auto pid=static_cast<unsigned long>(GetCurrentProcessId());
#endif
    static std::atomic<unsigned> serial{0};
    for(int attempt=0;attempt<8 && !file_;++attempt) {
        auto ticks=std::chrono::system_clock::now().time_since_epoch().count();
        path_=directory/(std::string(role)+"-"+std::to_string(ticks)+"-"+std::to_string(pid)+"-"+std::to_string(serial++)+".jsonl");
#ifdef _WIN32
        int fd=_wopen(path_.c_str(),_O_CREAT|_O_EXCL|_O_WRONLY|_O_BINARY,_S_IREAD|_S_IWRITE);
        if(fd>=0) {file_=_fdopen(fd,"wb");if(!file_)_close(fd);}
#else
        int fd=open(path_.c_str(),O_CREAT|O_EXCL|O_WRONLY,0600);
        if(fd>=0) {file_=fdopen(fd,"wb");if(!file_)close(fd);}
#endif
    }
    if(!file_)path_.clear();
    else write("log_open",{{"build",VOXGIE_BUILD_REV},{"limit_bytes",std::to_string(max_bytes)}});
}
SessionLog::~SessionLog() {if(file_) {write("session_end");std::fclose(file_);}}
void SessionLog::write(std::string_view event,std::initializer_list<std::pair<std::string_view,std::string_view>> fields) {
    std::lock_guard lock(mutex_);if(!file_ || capped_)return;
    std::string line="{\"time\":"+json(timestamp())+",\"event\":"+json(event);
    for(auto [key,value]:fields) {line+=',';line+=json(key);line+=':';line+=json(value);}
    line+="}\n";
    if(bytes_+line.size()>max_bytes-128) {
        line="{\"time\":"+json(timestamp())+",\"event\":\"log_limit_reached\"}\n";capped_=true;
    }
    if(std::fwrite(line.data(),1,line.size(),file_)!=line.size()) {capped_=true;return;}
    bytes_+=line.size();
    // Keep diagnostics useful on process failure. Never run this on the render thread per frame.
    std::fflush(file_);
}
void SessionLog::request(std::string_view direction,std::string_view peer,std::string_view command,std::string_view response) {
    const auto separator=command.find(' ');auto verb=command.substr(0,separator);
    // Allowlist only. In particular, never record future auth tokens or passwords.
    constexpr std::string_view allowed[]={"HELLO","WORLD_INFO","JOIN","STATE","STATE_ENTITY","GET","SET","PLACE","BREAK","CHUNK","CHUNK_IF","CHUNK_PACK","CHUNK_ENTITY","CHUNK_SKY_ENTITY","REVISION","CHANGES","SKY","SKY2","WATER","STATS","ENTITY_LIST","ENTITY_PAGE","ENTITY_BREAK","NICK","CHAT","CHAT_SINCE","PLAYERS","PING","SOCIAL_NICK","SOCIAL_CHAT","SOCIAL_POLL"};
    bool known=false;for(auto name:allowed)if(verb==name) {known=true;break;}
    // HELLO may gain authentication fields in a future version.
    std::string logged=known && verb!="HELLO" ? std::string(command) : verb=="HELLO" ? "HELLO [redacted]" : "[unknown command redacted]";
    if(verb=="SOCIAL_CHAT" || verb=="SOCIAL_NICK") {
        std::string decoded;
        auto value=separator==std::string_view::npos?std::string_view{}:command.substr(separator+1);
        bool ok=social_unhex(value,decoded,verb=="SOCIAL_CHAT"?social_chat_bytes:social_nick_bytes) && (verb=="SOCIAL_CHAT"?valid_chat(decoded):valid_nickname(decoded));
        logged=std::string(verb)+" "+(ok?decoded:"[invalid redacted]");
    }
    auto outcome=response.starts_with("ERR ") ? response.substr(0,128) : response.empty()?std::string_view("transport error"):std::string_view("ok");
    write("request",{{"direction",direction},{"peer",peer},{"command",logged},{"result",outcome},{"response_bytes",std::to_string(response.size())}});
}

}
