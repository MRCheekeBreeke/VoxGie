#include "voxgie/storage.hpp"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#else
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

namespace voxgie {
namespace {
std::string name(Vec3 c) { return std::to_string(c.x) + "_" + std::to_string(c.y) + "_" + std::to_string(c.z) + ".vgc"; }
bool parse_name(const std::string& s, Vec3& c) {
    if (s.size() < 5 || s.substr(s.size()-4) != ".vgc") return false;
    auto a = s.find('_'), b = a == std::string::npos ? a : s.find('_', a+1);
    if (a == std::string::npos || b == std::string::npos) return false;
    auto number = [](const char* begin, const char* end, std::int64_t& n) {
        auto [p,e] = std::from_chars(begin,end,n); return e == std::errc{} && p == end;
    };
    return number(s.data(),s.data()+a,c.x) && number(s.data()+a+1,s.data()+b,c.y) &&
           number(s.data()+b+1,s.data()+s.size()-4,c.z) && name(c) == s && valid_chunk_position(c);
}
std::uint32_t checksum(const Chunk& c) { std::uint32_t h=2166136261u; for (auto v:c) h=(h^v)*16777619u; return h; }
#ifndef _WIN32
void write_all(int fd, const void* data, std::size_t n) {
    auto* p = static_cast<const char*>(data);
    while (n) { auto wrote = ::write(fd,p,n); if (wrote < 0 && errno == EINTR) continue; if (wrote <= 0) throw std::runtime_error(std::strerror(errno)); p += wrote; n -= static_cast<std::size_t>(wrote); }
}
#endif
}
std::filesystem::path executable_directory(const char* argv0) {
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    DWORD size=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if (size == 0 || size >= path.size()) throw std::runtime_error("Cannot find executable path");
    path.resize(size);
    return std::filesystem::path(path).parent_path();
#elif defined(__linux__)
    std::error_code ec; auto p = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (!ec) return p.parent_path();
#elif defined(__APPLE__)
    uint32_t size = 0; _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) == 0) return std::filesystem::canonical(buf.c_str()).parent_path();
#endif
    return std::filesystem::canonical(argv0).parent_path();
}
Storage::Storage(std::filesystem::path directory) : directory_(std::move(directory)) {
    preexisting_world_=std::filesystem::exists(directory_/".lock");
    std::filesystem::create_directories(directory_);
#ifdef _WIN32
    HANDLE h=CreateFileW((directory_/L".lock").c_str(), GENERIC_READ|GENERIC_WRITE, FILE_SHARE_READ|FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h==INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot open world lock");
    OVERLAPPED ov{};
    if (!LockFileEx(h, LOCKFILE_EXCLUSIVE_LOCK|LOCKFILE_FAIL_IMMEDIATELY,0,1,0,&ov)) { CloseHandle(h); throw std::runtime_error("World already in use or lock failed"); }
    lock_handle_=h;
#else
    lock_fd_ = open((directory_/".lock").c_str(), O_CREAT|O_RDWR, 0600);
    if (lock_fd_ < 0) throw std::runtime_error("Cannot open world lock: " + std::string(std::strerror(errno)));
    if (flock(lock_fd_, LOCK_EX|LOCK_NB) != 0) { close(lock_fd_); lock_fd_ = -1; throw std::runtime_error("World already in use or lock failed"); }
#endif
}
Storage::~Storage() {
#ifdef _WIN32
    if (lock_handle_) CloseHandle(static_cast<HANDLE>(lock_handle_));
#else
    if (lock_fd_ >= 0) close(lock_fd_);
#endif
}
void Storage::load(World& world) const {
    // Pin generator before reading chunks. Worlds predating metadata keep legacy terrain.
    auto metadata=directory_/"generator.txt";
    if(std::filesystem::exists(metadata)) {
        std::ifstream input(metadata); std::string version,extra;
        if(!(input>>version) || (input>>extra)) throw std::runtime_error("Invalid generator metadata");
        if(version=="legacy-1") world.set_terrain_version(TerrainVersion::legacy);
        else if(version=="natural-2") world.set_terrain_version(TerrainVersion::natural);
        else if(version=="leafy-3") world.set_terrain_version(TerrainVersion::leafy);
        else if(version=="organic-4") world.set_terrain_version(TerrainVersion::organic);
        else if(version=="expanded-5") world.set_terrain_version(TerrainVersion::expanded);
        else if(version=="canopy-6") world.set_terrain_version(TerrainVersion::canopy);
        else if(version=="biomes-7") world.set_terrain_version(TerrainVersion::biomes);
        else throw std::runtime_error("Unknown generator version: "+version);
    } else {
        bool old=preexisting_world_;
        for(const auto& entry:std::filesystem::directory_iterator(directory_)) if(entry.path().extension()==".vgc") old=true;
        world.set_terrain_version(old?TerrainVersion::legacy:TerrainVersion::biomes);
        std::ofstream output(metadata,std::ios::binary|std::ios::trunc);
        output<<(old?"legacy-1\n":"biomes-7\n"); output.flush();
        if(!output) throw std::runtime_error("Cannot write generator metadata");
    }
    for (const auto& entry : std::filesystem::directory_iterator(directory_)) {
        if (entry.path().extension() != ".vgc") continue;
        Vec3 c; if (!entry.is_regular_file() || !parse_name(entry.path().filename().string(), c)) throw std::runtime_error("Invalid chunk file: " + entry.path().string());
        std::ifstream file(entry.path(), std::ios::binary);
        char header[5]{}; Chunk data{}; unsigned char sum[4]{};
        file.read(header,5); file.read(reinterpret_cast<char*>(data.data()),data.size()); file.read(reinterpret_cast<char*>(sum),4);
        if (!file || file.peek() != std::char_traits<char>::eof() || std::string(header,5) != "VGC01") throw std::runtime_error("Corrupt chunk: " + entry.path().string());
        std::uint32_t stored = (std::uint32_t(sum[0])<<24)|(std::uint32_t(sum[1])<<16)|(std::uint32_t(sum[2])<<8)|sum[3];
        if (stored != checksum(data) || !world.load_chunk(c,data)) throw std::runtime_error("Invalid chunk content or world capacity exceeded: " + entry.path().string());
    }
}
bool Storage::set(World& world, Vec3 p, Voxel value, std::string& error) {
    if (!valid_voxel_position(p) || value > max_material) { error="range"; return false; }
    if (world.get(p) == value) return true;
    auto a = address_of(p);
    if (!world.can_modify(a.chunk)) { error="capacity"; return false; }
    auto chunk = world.chunk(a.chunk); chunk[index(a.x,a.y,a.z)] = value;
    return set_chunk(world,a.chunk,chunk,error);
}
bool Storage::set_chunk(World& world, Vec3 c, const Chunk& chunk, std::string& error) {
    if (!valid_chunk_position(c) || std::any_of(chunk.begin(),chunk.end(),[](Voxel v){return v>max_material;})) { error="range"; return false; }
    if (world.chunk(c)==chunk) return true;
    if (!world.can_modify(c)) { error="capacity"; return false; }
    auto sum=checksum(chunk);
    unsigned char bytes[4] = {static_cast<unsigned char>(sum>>24),static_cast<unsigned char>(sum>>16),static_cast<unsigned char>(sum>>8),static_cast<unsigned char>(sum)};
#ifdef _WIN32
    static std::atomic<unsigned long> serial{0};
    auto temp=directory_/(L".chunk-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(serial++)+L".tmp");
    HANDLE fd=CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (fd==INVALID_HANDLE_VALUE) { error="storage"; return false; }
    bool renamed=false;
    try {
        auto write_bytes=[&](const void* data, DWORD size) {
            DWORD wrote=0;
            if (!WriteFile(fd,data,size,&wrote,nullptr) || wrote!=size) throw std::runtime_error("WriteFile failed");
        };
        write_bytes("VGC01",5); write_bytes(chunk.data(),static_cast<DWORD>(chunk.size())); write_bytes(bytes,4);
        if (!FlushFileBuffers(fd)) throw std::runtime_error("FlushFileBuffers failed");
        if (!CloseHandle(fd)) { fd=INVALID_HANDLE_VALUE; throw std::runtime_error("CloseHandle failed"); }
        fd=INVALID_HANDLE_VALUE;
        if (!MoveFileExW(temp.c_str(),(directory_/name(c)).c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) throw std::runtime_error("MoveFileEx failed");
        renamed=true;
        if (!world.load_chunk(c,chunk)) throw std::runtime_error("Failed to publish chunk");
        return true;
    } catch (const std::exception& e) {
        if(fd!=INVALID_HANDLE_VALUE) CloseHandle(fd);
        if(!renamed) DeleteFileW(temp.c_str());
        std::cerr << "World write failed: " << e.what() << '\n'; error="storage"; return false;
    }
#else
    std::string temp=(directory_/".chunk-XXXXXX").string();
    int fd=mkstemp(temp.data());
    if (fd < 0) { std::cerr << "World write failed: " << std::strerror(errno) << '\n'; error="storage"; return false; }
    bool renamed = false;
    try {
        write_all(fd,"VGC01",5); write_all(fd,chunk.data(),chunk.size()); write_all(fd,bytes,4);
        if (fsync(fd) != 0) throw std::runtime_error(std::strerror(errno));
        if (close(fd) != 0) { fd=-1; throw std::runtime_error(std::strerror(errno)); }
        fd=-1;
        if (rename(temp.c_str(),(directory_/name(c)).c_str()) != 0) throw std::runtime_error(std::strerror(errno));
        renamed = true;
        // After rename, publish the same state in memory even if directory fsync fails.
        // This avoids contradicting a file already visible on disk.
        if (!world.load_chunk(c,chunk)) throw std::runtime_error("Failed to publish chunk");
        int dirfd = open(directory_.c_str(),O_RDONLY);
        if (dirfd < 0) throw std::runtime_error(std::strerror(errno));
        int status = fsync(dirfd); int saved_errno = errno; close(dirfd);
        if (status != 0) throw std::runtime_error(std::strerror(saved_errno));
        return true;
    } catch (const std::exception& e) {
        if (fd >= 0) close(fd);
        if (!renamed) unlink(temp.c_str());
        std::cerr << "World write failed: " << e.what() << '\n';
        error="storage";
        return false;
    }
#endif
}
}
