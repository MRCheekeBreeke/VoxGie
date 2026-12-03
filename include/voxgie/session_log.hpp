#pragma once
#include <cstdio>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace voxgie {
// Local diagnostic files may contain personal data. Never pass secrets here.
class SessionLog {
    std::mutex mutex_;
    std::FILE* file_=nullptr;
    std::filesystem::path path_;
    std::size_t bytes_=0;
    bool capped_=false, started_=false;
    std::size_t segment_=0, max_segments_=32;
    std::string batch_event_,batch_direction_,batch_peer_,batch_entries_;
    std::size_t batch_count_=0;
    std::chrono::steady_clock::time_point batch_started_{};
    bool rotate_locked();
    void emit_locked(const std::string& line);
    void flush_batch_locked();
public:
    explicit SessionLog(std::string_view role, bool enabled=true);
    ~SessionLog();
    SessionLog(const SessionLog&)=delete;
    SessionLog& operator=(const SessionLog&)=delete;
    void write(std::string_view event, std::initializer_list<std::pair<std::string_view,std::string_view>> fields={});
    void request(std::string_view direction, std::string_view peer, std::string_view command, std::string_view response);
    void local_chunk_snapshot(std::string_view role,std::int64_t x,std::int64_t y,std::int64_t z,std::int64_t known,std::int64_t revision,std::string_view result,bool sky);
    const std::filesystem::path& path() const {return path_;}
    bool active() const {return started_;}
};
}
