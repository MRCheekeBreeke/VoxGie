#include "voxgie/session_log.hpp"
#include "voxgie/social.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <system_error>
#include <charconv>
#include <iostream>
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
std::FILE* open_exclusive(const std::filesystem::path& path) {
#ifdef _WIN32
    int fd=_wopen(path.c_str(),_O_CREAT|_O_EXCL|_O_WRONLY|_O_BINARY,_S_IREAD|_S_IWRITE);
    if(fd<0)return nullptr;
    auto file=_fdopen(fd,"wb");if(!file)_close(fd);return file;
#else
    int fd=open(path.c_str(),O_CREAT|O_EXCL|O_WRONLY,0600);
    if(fd<0)return nullptr;
    auto file=fdopen(fd,"wb");if(!file)close(fd);return file;
#endif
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
        file_=open_exclusive(path_);
    }
    if(!file_)path_.clear();
    else {
        started_=true;
        if(auto value=std::getenv("VOXGIE_LOG_MAX_SEGMENTS")) {
            std::size_t n=0;auto end=value+std::char_traits<char>::length(value);
            auto [p,e]=std::from_chars(value,end,n);
            if(e==std::errc{} && p==end && n>=1 && n<=1024)max_segments_=n;
        }
        write("log_open",{{"build",VOXGIE_BUILD_REV},{"limit_bytes",std::to_string(max_bytes)},{"max_segments",std::to_string(max_segments_)}});
    }
}
SessionLog::~SessionLog() {
    if(started_) {
        if(runtime_enabled_.load(std::memory_order_relaxed)) write("session_end");
        std::lock_guard lock(mutex_);
        flush_batch_locked();
        if(file_) std::fclose(file_);
    }
}
void SessionLog::set_runtime_enabled(bool enabled) noexcept {
    std::lock_guard lock(mutex_);
    if(!enabled && batch_count_) flush_batch_locked();
    runtime_enabled_.store(enabled, std::memory_order_relaxed);
}
bool SessionLog::rotate_locked() {
    if(segment_+1>=max_segments_)return false;
    auto name=path_.stem().string()+"-part-"+std::to_string(segment_+1)+".jsonl";
    auto next=path_.parent_path()/name;
    auto next_file=open_exclusive(next);
    if(!next_file) {std::cerr<<"Warning: cannot rotate session log\n";return false;}
    auto end="{\"time\":"+json(timestamp())+",\"event\":\"log_rotated\",\"next\":"+json(name)+"}\n";
    if(std::fwrite(end.data(),1,end.size(),file_)!=end.size() || std::fflush(file_)!=0) {
        std::fclose(next_file);std::cerr<<"Warning: cannot write session log\n";return false;
    }
    std::fclose(file_);file_=next_file;++segment_;bytes_=0;
    auto begin="{\"time\":"+json(timestamp())+",\"event\":\"log_continued\",\"segment\":"+json(std::to_string(segment_))+"}\n";
    if(std::fwrite(begin.data(),1,begin.size(),file_)!=begin.size() || std::fflush(file_)!=0) {
        std::cerr<<"Warning: cannot write session log\n";return false;
    }
    bytes_=begin.size();return true;
}
void SessionLog::emit_locked(const std::string& line) {
    if(!file_ || capped_)return;
    // Reserve room for the segment footer. Oversized individual events are
    // rejected rather than allowing them to overrun the per-file bound.
    if(line.size()>max_bytes-512 || bytes_+line.size()>max_bytes-512) {
        if(line.size()>max_bytes-512 || !rotate_locked()) {
            auto end="{\"time\":"+json(timestamp())+",\"event\":\"log_limit_reached\"}\n";
            (void)std::fwrite(end.data(),1,end.size(),file_);std::fflush(file_);capped_=true;
            std::cerr<<"Warning: session log limit reached or rotation failed\n";return;
        }
    }
    if(std::fwrite(line.data(),1,line.size(),file_)!=line.size() || std::fflush(file_)!=0) {
        capped_=true;std::cerr<<"Warning: session log write failed\n";return;
    }
    bytes_+=line.size();
}
void SessionLog::flush_batch_locked() {
    if(!batch_count_)return;
    auto line="{\"time\":"+json(timestamp())+",\"event\":"+json(batch_event_)+
        (batch_event_=="request_batch"?",\"direction\":"+json(batch_direction_)+",\"peer\":"+json(batch_peer_):",\"role\":"+json(batch_direction_))+
        ",\"entries\":["+batch_entries_+"]}\n";
    batch_entries_.clear();batch_count_=0;emit_locked(line);
}
void SessionLog::write(std::string_view event,std::initializer_list<std::pair<std::string_view,std::string_view>> fields) {
    if(!runtime_enabled_.load(std::memory_order_relaxed)) return;
    const std::uint32_t mask = category_mask_.load(std::memory_order_relaxed);
    std::uint32_t req_bit = (1u << 0);
    if(event == "frame_timing") req_bit = (1u << 1);
    else if(event == "connect" || event == "disconnect" || event == "request" || event == "request_batch") req_bit = (1u << 2);
    else if(event == "local_chunk_snapshot" || event == "local_chunk_snapshot_batch") req_bit = (1u << 3);
    else if(event == "error" || event == "fatal_exception" || event == "protocol_error") req_bit = (1u << 4);
    if((mask & req_bit) == 0u) return;

    std::lock_guard lock(mutex_);if(!file_ || capped_)return;
    flush_batch_locked();
    std::string line="{\"time\":"+json(timestamp())+",\"event\":"+json(event);
    for(auto [key,value]:fields) {line+=',';line+=json(key);line+=':';line+=json(value);}
    line+="}\n";emit_locked(line);
}
void SessionLog::request(std::string_view direction,std::string_view peer,std::string_view command,std::string_view response) {
    if(!runtime_enabled_.load(std::memory_order_relaxed)) return;
    if((category_mask_.load(std::memory_order_relaxed) & (1u << 2)) == 0u) return;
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
    std::string outcome=response.empty()?"transport error":"ok";
    if(response.starts_with("ERR ")) {
        // Responses from remote servers are untrusted too. Only retain known
        // protocol error codes, not arbitrary text supplied after ERR.
        auto code=response.substr(4);
        while(!code.empty() && (code.back()=='\r' || code.back()=='\n'))code.remove_suffix(1);
        constexpr std::string_view errors[]={"arguments","body","capacity","chat","command","entity","forbidden","identity","internal","join","joined","material","moving","nickname","nickname_locked","nickname_taken","occupied","protocol","radius","range","rate","stale","storage"};
        bool known_error=false;for(auto error:errors)if(code==error) {known_error=true;break;}
        outcome=known_error?"ERR "+std::string(code):"ERR [redacted]";
    }
    // A recognized verb does not make its arguments safe: malformed requests
    // may contain credentials, and some commands can fail before parsing them.
    // Preserve intentionally logged chat/nick data, but redact all other failed
    // arguments. Even a successful response from a peer does not validate input,
    // so only retain numeric-looking arguments for non-social commands.
    const bool text_command=verb=="CHAT" || verb=="NICK" || verb=="SOCIAL_CHAT" || verb=="SOCIAL_NICK";
    if(known && verb!="HELLO" && !text_command && separator!=std::string_view::npos) {
        auto args=command.substr(separator+1);
        const bool numeric_only=args.find_first_not_of(" 0123456789+-.eE") == std::string_view::npos;
        if(outcome!="ok" || !numeric_only)logged=std::string(verb)+" [arguments redacted]";
    }
    // Keep every successful high-volume chunk request but batch the records:
    // [UTC epoch milliseconds, command, result, response bytes]. Errors and
    // other operations remain individual records and flush preceding batches.
    const bool bulk=(verb=="CHUNK" || verb=="CHUNK_IF" || verb=="CHUNK_PACK" || verb=="CHUNK_ENTITY" || verb=="CHUNK_SKY_ENTITY") && outcome=="ok";
    if(bulk) {
        std::lock_guard lock(mutex_);if(!file_ || capped_)return;
        auto now=std::chrono::steady_clock::now();
        if(batch_count_ && (batch_event_!="request_batch" || batch_direction_!=direction || batch_peer_!=peer || batch_count_>=256 || now-batch_started_>=std::chrono::seconds(1)))flush_batch_locked();
        if(capped_)return;
        if(!batch_count_) {batch_event_="request_batch";batch_direction_=direction;batch_peer_=peer;batch_started_=now;}
        auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        if(batch_count_)batch_entries_+=',';
        batch_entries_+='['+std::to_string(ms)+','+json(logged)+','+json(outcome)+','+std::to_string(response.size())+']';++batch_count_;
    } else write("request",{{"direction",direction},{"peer",peer},{"command",logged},{"result",outcome},{"response_bytes",std::to_string(response.size())}});

}
void SessionLog::local_chunk_snapshot(std::string_view role,std::int64_t x,std::int64_t y,std::int64_t z,std::int64_t known,std::int64_t revision,std::string_view result,bool sky) {
    if(!runtime_enabled_.load(std::memory_order_relaxed)) return;
    if((category_mask_.load(std::memory_order_relaxed) & (1u << 3)) == 0u) return;
    if(result!="ok" && result!="same") {
        write("local_chunk_snapshot",{{"role",role},{"x",std::to_string(x)},{"y",std::to_string(y)},{"z",std::to_string(z)},{"known",std::to_string(known)},{"revision",std::to_string(revision)},{"result",result},{"sky",sky?"yes":"no"}});return;
    }
    std::lock_guard lock(mutex_);if(!file_ || capped_)return;
    auto now=std::chrono::steady_clock::now();
    if(batch_count_ && (batch_event_!="local_chunk_snapshot_batch" || batch_direction_!=role || batch_count_>=256 || now-batch_started_>=std::chrono::seconds(1)))flush_batch_locked();
    if(capped_)return;
    if(!batch_count_) {batch_event_="local_chunk_snapshot_batch";batch_direction_=role;batch_started_=now;}
    auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    if(batch_count_)batch_entries_+=',';
    batch_entries_+='['+std::to_string(ms)+','+std::to_string(x)+','+std::to_string(y)+','+std::to_string(z)+','+std::to_string(known)+','+std::to_string(revision)+','+json(result)+','+(sky?"true":"false")+']';++batch_count_;


}
}
