#pragma once
#include <cstdio>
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
    bool capped_=false;
public:
    explicit SessionLog(std::string_view role, bool enabled=true);
    ~SessionLog();
    SessionLog(const SessionLog&)=delete;
    SessionLog& operator=(const SessionLog&)=delete;
    void write(std::string_view event, std::initializer_list<std::pair<std::string_view,std::string_view>> fields={});
    void request(std::string_view direction, std::string_view peer, std::string_view command, std::string_view response);
    const std::filesystem::path& path() const {return path_;}
    bool active() const {return file_!=nullptr;}
};
}
