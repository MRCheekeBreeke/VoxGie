#include "voxgie/storage.hpp"
#include "voxgie/generators.hpp"
#include <algorithm>
#include <bit>
#include <unordered_set>
#include <vector>
#include <limits>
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
std::uint32_t checksum_bytes(const std::uint8_t* data, std::size_t n) noexcept {
    std::uint32_t h = 2166136261u;
    for (std::size_t i = 0; i < n; ++i) h = (h ^ data[i]) * 16777619u;
    return h;
}
bool chunk_needs_voxels16(const Chunk& c) noexcept {
    std::uint8_t tmp = 0;
    for (Voxel v : c) {
        if (!encode_legacy_voxel_u8(v, tmp)) return true;
    }
    return false;
}
void encode_chunk_frame(const Chunk& c, std::vector<std::uint8_t>& raw) {
    std::array<std::uint8_t, chunk_volume> u8{};
    bool fits_u8 = true;
    for (std::size_t i = 0; i < chunk_volume; ++i) {
        if (!encode_legacy_voxel_u8(c[i], u8[i])) {
            fits_u8 = false;
            break;
        }
    }
    if (fits_u8) {
        raw.resize(5 + chunk_volume + 4);
        raw[0] = 'V'; raw[1] = 'G'; raw[2] = 'C'; raw[3] = '0'; raw[4] = '1';
        std::memcpy(raw.data() + 5, u8.data(), chunk_volume);
        const std::uint32_t sum = checksum_bytes(u8.data(), chunk_volume);
        raw[5 + chunk_volume + 0] = static_cast<std::uint8_t>(sum >> 24);
        raw[5 + chunk_volume + 1] = static_cast<std::uint8_t>(sum >> 16);
        raw[5 + chunk_volume + 2] = static_cast<std::uint8_t>(sum >> 8);
        raw[5 + chunk_volume + 3] = static_cast<std::uint8_t>(sum);
        return;
    }
    raw.resize(5 + chunk_volume * 2 + 4);
    raw[0] = 'V'; raw[1] = 'G'; raw[2] = 'C'; raw[3] = '0'; raw[4] = '2';
    std::uint8_t* dst = raw.data() + 5;
    for (std::size_t i = 0; i < chunk_volume; ++i) {
        const std::uint16_t v = static_cast<std::uint16_t>(c[i]);
        dst[i * 2 + 0] = static_cast<std::uint8_t>(v >> 8);
        dst[i * 2 + 1] = static_cast<std::uint8_t>(v & 0xFFu);
    }
    const std::uint32_t sum = checksum_bytes(dst, chunk_volume * 2);
    raw[5 + chunk_volume * 2 + 0] = static_cast<std::uint8_t>(sum >> 24);
    raw[5 + chunk_volume * 2 + 1] = static_cast<std::uint8_t>(sum >> 16);
    raw[5 + chunk_volume * 2 + 2] = static_cast<std::uint8_t>(sum >> 8);
    raw[5 + chunk_volume * 2 + 3] = static_cast<std::uint8_t>(sum);
}
#ifndef _WIN32
void write_all(int fd, const void* data, std::size_t n) {
    auto* p = static_cast<const char*>(data);
    while (n) { auto wrote = ::write(fd,p,n); if (wrote < 0 && errno == EINTR) continue; if (wrote <= 0) throw std::runtime_error(std::strerror(errno)); p += wrote; n -= static_cast<std::size_t>(wrote); }
}
#endif
}
namespace {
constexpr char transaction_name[] = ".transaction.vgj";
constexpr char bodies_name[] = "bodies.vgo";
constexpr char bonds_name[] = "bonds.vgb";
constexpr std::size_t max_transaction_chunks = 16384;
using ChunkUpdates = std::vector<std::pair<Vec3,Chunk>>;
std::uint32_t transaction_checksum(const std::vector<std::uint8_t>& bytes, std::size_t size) {
    std::uint32_t h=2166136261u; for(std::size_t i=0;i<size;++i) h=(h^bytes[i])*16777619u; return h;
}
void append_integer(std::vector<std::uint8_t>& out, std::uint64_t value, int size) {
    for(int i=size-1;i>=0;--i) out.push_back(static_cast<std::uint8_t>(value>>(i*8)));
}
std::uint64_t read_integer(const std::vector<std::uint8_t>& data, std::size_t& cursor, int size) {
    std::uint64_t value=0;for(int i=0;i<size;++i)value=(value<<8)|data[cursor++];return value;
}
struct Transaction { ChunkUpdates chunks; std::optional<std::vector<std::uint8_t>> bodies,bonds; bool wide_voxels=false; };
std::vector<std::uint8_t> encode_transaction(const ChunkUpdates& updates,const std::vector<std::uint8_t>* bodies,const std::vector<std::uint8_t>* bonds=nullptr) {
    bool wide = false;
    for (const auto& [c, chunk] : updates) {
        (void)c;
        if (chunk_needs_voxels16(chunk)) { wide = true; break; }
    }
    const std::size_t chunk_bytes = wide ? (chunk_volume * 2) : chunk_volume;
    std::vector<std::uint8_t> bytes;
    bytes.reserve(5+13+updates.size()*(24+chunk_bytes)+(bodies?bodies->size():0)+(bonds?bonds->size():0)+4);
    const char* magic = bonds ? "VGJ05" : (wide ? (bodies ? "VGJ04" : "VGJ03") : (bodies ? "VGJ02" : "VGJ01"));
    for(int k=0;k<5;++k)bytes.push_back(static_cast<std::uint8_t>(magic[k]));
    if(bonds) {
        bytes.push_back(static_cast<std::uint8_t>((wide?1u:0u)|(bodies?2u:0u)|4u));
        append_integer(bytes,updates.size(),4);
        append_integer(bytes,bodies?bodies->size():0,4);
        append_integer(bytes,bonds->size(),4);
    } else {
        append_integer(bytes,updates.size(),4);if(bodies)append_integer(bytes,bodies->size(),4);
    }
    for(const auto& [c,chunk]:updates) {
        append_integer(bytes,std::bit_cast<std::uint64_t>(c.x),8);
        append_integer(bytes,std::bit_cast<std::uint64_t>(c.y),8);
        append_integer(bytes,std::bit_cast<std::uint64_t>(c.z),8);
        if (!wide) {
            for (Voxel v : chunk) {
                std::uint8_t b = 0;
                (void)encode_legacy_voxel_u8(v, b);
                bytes.push_back(b);
            }
        } else {
            for (Voxel v : chunk) {
                bytes.push_back(static_cast<std::uint8_t>(v >> 8));
                bytes.push_back(static_cast<std::uint8_t>(v & 0xFFu));
            }
        }
    }
    if(bodies)bytes.insert(bytes.end(),bodies->begin(),bodies->end());
    if(bonds)bytes.insert(bytes.end(),bonds->begin(),bonds->end());
    append_integer(bytes,transaction_checksum(bytes,bytes.size()),4);return bytes;
}
Transaction decode_transaction(const std::filesystem::path& path) {
    const auto size=std::filesystem::file_size(path);
    constexpr std::size_t max_size=5+13+max_transaction_chunks*(24+chunk_volume*2)+max_body_snapshot_bytes+max_bond_snapshot_bytes+4;
    if(size<13 || size>max_size)throw std::runtime_error("Invalid transaction journal size");
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    std::ifstream in(path,std::ios::binary);in.read(reinterpret_cast<char*>(data.data()),static_cast<std::streamsize>(data.size()));
    if(!in || in.peek()!=std::char_traits<char>::eof())throw std::runtime_error("Invalid transaction journal");
    auto header=std::string(data.begin(),data.begin()+5);
    const bool extended=header=="VGJ05";
    if(header!="VGJ01" && header!="VGJ02" && header!="VGJ03" && header!="VGJ04" && !extended)throw std::runtime_error("Invalid transaction journal header");
    if(extended && size<22)throw std::runtime_error("Truncated transaction journal");
    std::size_t pos=5;
    const auto flags=extended?read_integer(data,pos,1):0;
    if(extended && ((flags&~7u)!=0 || !(flags&4u)))throw std::runtime_error("Invalid transaction journal flags");
    const bool wide=extended?(flags&1u)!=0:(header=="VGJ03" || header=="VGJ04");
    const bool has_bodies=extended?(flags&2u)!=0:(header=="VGJ02" || header=="VGJ04");
    const bool has_bonds=extended;
    if(!extended && has_bodies && size<17)throw std::runtime_error("Truncated transaction journal");
    const std::size_t chunk_bytes=wide?(chunk_volume*2):chunk_volume;
    const auto count=read_integer(data,pos,4);
    const auto body_size=extended?read_integer(data,pos,4):(has_bodies?read_integer(data,pos,4):0);
    const auto bond_size=extended?read_integer(data,pos,4):0;
    if((!has_bodies && !has_bonds && count==0) || count>max_transaction_chunks ||
       (has_bodies ? (body_size<13 || body_size>max_body_snapshot_bytes) : body_size!=0) ||
       (has_bonds ? (bond_size<13 || bond_size>max_bond_snapshot_bytes) : bond_size!=0) ||
       size!=pos+count*(24+chunk_bytes)+body_size+bond_size+4)throw std::runtime_error("Invalid transaction journal count");
    std::size_t sum_pos=data.size()-4;auto stored=read_integer(data,sum_pos,4);
    if(stored!=transaction_checksum(data,data.size()-4))throw std::runtime_error("Transaction journal checksum mismatch");
    Transaction tx;tx.wide_voxels=wide;tx.chunks.reserve(static_cast<std::size_t>(count));std::unordered_set<Vec3,Vec3Hash> seen;
    for(std::size_t i=0;i<count;++i) {
        Vec3 c{std::bit_cast<std::int64_t>(read_integer(data,pos,8)),std::bit_cast<std::int64_t>(read_integer(data,pos,8)),std::bit_cast<std::int64_t>(read_integer(data,pos,8))};
        if(!valid_chunk_position(c) || !seen.insert(c).second)throw std::runtime_error("Invalid transaction journal coordinate");
        Chunk chunk{};
        if (!wide) {
            for (std::size_t k = 0; k < chunk_volume; ++k) {
                chunk[k] = decode_legacy_voxel_u8(data[pos + k]);
            }
            pos += chunk_volume;
        } else {
            for (std::size_t k = 0; k < chunk_volume; ++k) {
                chunk[k] = static_cast<Voxel>((std::uint16_t(data[pos + k * 2]) << 8) | std::uint16_t(data[pos + k * 2 + 1]));
            }
            pos += chunk_volume * 2;
        }
        if(std::any_of(chunk.begin(),chunk.end(),[](Voxel v){return !valid_stored_voxel(v);}))throw std::runtime_error("Invalid transaction journal material");
        tx.chunks.emplace_back(c,std::move(chunk));
    }
    if(has_bodies) {
        tx.bodies=std::vector<std::uint8_t>(data.begin()+static_cast<std::ptrdiff_t>(pos),data.begin()+static_cast<std::ptrdiff_t>(pos+body_size));
        (void)decode_bodies(*tx.bodies); // validate before replaying any chunk
        pos+=static_cast<std::size_t>(body_size);
    }
    if(has_bonds) {
        tx.bonds=std::vector<std::uint8_t>(data.begin()+static_cast<std::ptrdiff_t>(pos),data.begin()+static_cast<std::ptrdiff_t>(pos+bond_size));
        (void)decode_broken_bonds(*tx.bonds);
    }
    return tx;
}
#ifndef _WIN32
void sync_directory(const std::filesystem::path& dir) {
    int fd=open(dir.c_str(),O_RDONLY);if(fd<0)throw std::runtime_error(std::strerror(errno));
    int result=fsync(fd),saved=errno;close(fd);if(result!=0)throw std::runtime_error(std::strerror(saved));
}
#endif
// Atomically replace a file and report whether rename succeeded even if
// directory synchronization then failed. Journal publication precedes writes.
void publish_file(const std::filesystem::path& dir,const char* name,const std::vector<std::uint8_t>& bytes,bool replace,bool& published,bool durable_sync=true) {
#ifdef _WIN32
    static std::atomic<unsigned long> serial{0};
    auto temp=dir/(L".journal-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(serial++)+L".tmp");
    HANDLE fd=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(fd==INVALID_HANDLE_VALUE)throw std::runtime_error("Cannot create transaction journal");
    try {
        DWORD wrote=0;
        if(!WriteFile(fd,bytes.data(),static_cast<DWORD>(bytes.size()),&wrote,nullptr) || wrote!=bytes.size())throw std::runtime_error("Cannot write transaction journal");
        if(durable_sync && !FlushFileBuffers(fd))throw std::runtime_error("Cannot flush transaction journal");
        if(!CloseHandle(fd)) {fd=INVALID_HANDLE_VALUE;throw std::runtime_error("Cannot close transaction journal");}
        fd=INVALID_HANDLE_VALUE;
        const DWORD flags=(durable_sync?MOVEFILE_WRITE_THROUGH:0)|(replace?MOVEFILE_REPLACE_EXISTING:0);
        if(!MoveFileExW(temp.c_str(),(dir/name).c_str(),flags))throw std::runtime_error("Cannot publish transaction journal");
        published=true;
    } catch(...) {if(fd!=INVALID_HANDLE_VALUE)CloseHandle(fd);if(!published)DeleteFileW(temp.c_str());throw;}
#else
    std::string temp=(dir/".journal-XXXXXX").string();int fd=mkstemp(temp.data());
    if(fd<0)throw std::runtime_error(std::strerror(errno));
    try {
        write_all(fd,bytes.data(),bytes.size());
        if(durable_sync && fsync(fd)!=0)throw std::runtime_error(std::strerror(errno));
        if(close(fd)!=0){fd=-1;throw std::runtime_error(std::strerror(errno));}fd=-1;
        (void)replace;
        if(rename(temp.c_str(),(dir/name).c_str())!=0)throw std::runtime_error(std::strerror(errno));
        published=true;
        if(durable_sync)sync_directory(dir);
    } catch(...) {if(fd>=0)close(fd);if(!published)unlink(temp.c_str());throw;}
#endif
}
void remove_journal(const std::filesystem::path& dir,bool durable_sync=true) {
    if(!std::filesystem::remove(dir/transaction_name))throw std::runtime_error("Cannot remove transaction journal");
#ifndef _WIN32
    if(durable_sync)sync_directory(dir);
#else
    (void)durable_sync;
#endif
}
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
    if (!poisoned_ && has_deferred()) {
        // Publish a roll-forward journal even on graceful shutdown: direct
        // per-file writes could otherwise leave chunks, bodies and bond damage
        // from different states after an interruption.
        try {
            ChunkUpdates updates;updates.reserve(deferred_disk_chunks_.size());
            for(const auto& [c,chunk]:deferred_disk_chunks_)updates.emplace_back(c,chunk);
            std::sort(updates.begin(),updates.end(),[](const auto& a,const auto& b) {
                if(a.first.y!=b.first.y)return a.first.y<b.first.y;
                if(a.first.z!=b.first.z)return a.first.z<b.first.z;
                return a.first.x<b.first.x;
            });
            const auto* bodies=deferred_body_snapshot_?&*deferred_body_snapshot_:nullptr;
            const auto* bonds=deferred_bond_snapshot_?&*deferred_bond_snapshot_:nullptr;
            bool published=false;
            auto journal=encode_transaction(updates,bodies,bonds);
            publish_file(directory_,transaction_name,journal,false,published,!fast_io_);
            poisoned_=true;
            std::vector<std::uint8_t> raw;
            for(const auto& [c,chunk]:updates) {
                encode_chunk_frame(chunk,raw);bool pub=false;const auto fn=name(c);
                publish_file(directory_,fn.c_str(),raw,true,pub,!fast_io_);
            }
            if(bodies) {bool pub=false;publish_file(directory_,bodies_name,*bodies,true,pub,!fast_io_);}
            if(bonds) {bool pub=false;publish_file(directory_,bonds_name,*bonds,true,pub,!fast_io_);}
            remove_journal(directory_,!fast_io_);poisoned_=false;
        } catch (...) {}
    }
#ifdef _WIN32
    if (lock_handle_) CloseHandle(static_cast<HANDLE>(lock_handle_));
#else
    if (lock_fd_ >= 0) close(lock_fd_);
#endif
}
void Storage::flush_durable() noexcept {
#ifndef _WIN32
    try { sync_directory(directory_); } catch(...) {}
#endif
}
void Storage::load(World& world) {
    if(poisoned_)throw std::runtime_error("Storage recovery requires a new Storage instance");
    deferred_disk_chunks_.clear();
    deferred_body_snapshot_.reset();deferred_bond_snapshot_.reset();broken_bonds_=BrokenBonds{};
    body_format_=false;grain_format_=false;water_format_=false;rotation_format_=false;rigid6d_format_=false;voxels16_format_=false;bond_format_=false;body_bond_format_=false;
    // Pin generator before reading chunks. Worlds predating metadata keep legacy terrain.
    auto metadata=directory_/"generator.txt";
    if(std::filesystem::exists(metadata)) {
        std::ifstream input(metadata); std::string version,extra;
        if(!(input>>version) || (input>>extra)) throw std::runtime_error("Invalid generator metadata");
        constexpr std::string_view body_bond_suffix="+bodybonds-1";
        if(version.ends_with(body_bond_suffix)) {body_bond_format_=true;version.resize(version.size()-body_bond_suffix.size());}
        constexpr std::string_view bond_suffix="+bonds-1";
        if(version.ends_with(bond_suffix)) {bond_format_=true;version.resize(version.size()-bond_suffix.size());}
        constexpr std::string_view voxels16_suffix="+voxels16-1";
        if(version.ends_with(voxels16_suffix)) {voxels16_format_=true;version.resize(version.size()-voxels16_suffix.size());}
        constexpr std::string_view rigid6d_suffix="+rigid6d-1";
        if(version.ends_with(rigid6d_suffix)) {rigid6d_format_=true;version.resize(version.size()-rigid6d_suffix.size());}
        constexpr std::string_view rotation_suffix="+rotation-1";
        if(version.ends_with(rotation_suffix)) {rotation_format_=true;version.resize(version.size()-rotation_suffix.size());}
        constexpr std::string_view water_suffix="+water-1";
        if(version.ends_with(water_suffix)) {water_format_=true;version.resize(version.size()-water_suffix.size());}
        constexpr std::string_view grains_suffix="+grains-1";
        if(version.ends_with(grains_suffix)) {grain_format_=true;version.resize(version.size()-grains_suffix.size());}
        constexpr std::string_view suffix="+objects-1";
        if(version.ends_with(suffix)) {body_format_=true;version.resize(version.size()-suffix.size());}
        if(water_format_ && !grain_format_)throw std::runtime_error("Water format without grain marker");
        if(body_bond_format_ && !body_format_)throw std::runtime_error("Body bond format without body marker");
        if((rotation_format_ || rigid6d_format_) && !body_format_)throw std::runtime_error("Rotation format without body marker");
        if(grain_format_ && !body_format_)throw std::runtime_error("Grain format without body marker");
        if(const auto tv = parse_terrain_version_tag(version)) world.set_terrain_version(*tv);
        else throw std::runtime_error("Unknown generator version: "+version);
    } else {
        bool old=preexisting_world_;
        for(const auto& entry:std::filesystem::directory_iterator(directory_)) if(entry.path().extension()==".vgc") old=true;
        world.set_terrain_version(old?TerrainVersion::legacy:TerrainVersion::biomes);
        std::ofstream output(metadata,std::ios::binary|std::ios::trunc);
        output<<(old?"legacy-1\n":"biomes-7\n"); output.flush();
        if(!output) throw std::runtime_error("Cannot write generator metadata");
    }
    world.set_seed(0);
    if(const auto seed_path=directory_/"seed.txt"; std::filesystem::exists(seed_path)) {
        std::ifstream sin(seed_path); std::uint64_t seed_val=0; std::string extra;
        if((sin>>seed_val) && !(sin>>extra)) world.set_seed(seed_val);
    }
    std::vector<std::filesystem::path> vgc_files;
    vgc_files.reserve(256);
    for (const auto& entry : std::filesystem::directory_iterator(directory_)) {
        if (entry.path().extension() != ".vgc") continue;
        if (!entry.is_regular_file()) throw std::runtime_error("Invalid chunk file: " + entry.path().string());
        vgc_files.push_back(entry.path());
    }
    std::array<std::uint8_t, 5 + chunk_volume * 2 + 4> frame{};
    Chunk data{};
    for (const auto& path : vgc_files) {
        Vec3 c;
        if (!parse_name(path.filename().string(), c)) throw std::runtime_error("Invalid chunk file: " + path.string());
        std::ifstream file(path, std::ios::binary);
        file.read(reinterpret_cast<char*>(frame.data()), 5);
        if (!file || file.gcount() != 5 || frame[0] != 'V' || frame[1] != 'G' || frame[2] != 'C' || frame[3] != '0' ||
            (frame[4] != '1' && frame[4] != '2')) {
            throw std::runtime_error("Corrupt chunk: " + path.string());
        }
        const bool is_v2 = (frame[4] == '2');
        if (is_v2 && !voxels16_format_) throw std::runtime_error("Wide chunk data without world format marker");
        const std::size_t payload_bytes = is_v2 ? (chunk_volume * 2) : chunk_volume;
        file.read(reinterpret_cast<char*>(frame.data() + 5), static_cast<std::streamsize>(payload_bytes + 4));
        if (!file || file.gcount() != static_cast<std::streamsize>(payload_bytes + 4) ||
            file.peek() != std::char_traits<char>::eof()) {
            throw std::runtime_error("Corrupt chunk: " + path.string());
        }
        const std::uint8_t* sum = frame.data() + 5 + payload_bytes;
        const std::uint32_t stored = (std::uint32_t(sum[0])<<24)|(std::uint32_t(sum[1])<<16)|(std::uint32_t(sum[2])<<8)|sum[3];
        const std::uint32_t h = checksum_bytes(frame.data() + 5, payload_bytes);
        if (stored != h) throw std::runtime_error("Invalid chunk content or world capacity exceeded: " + path.string());
        bool found_water = false, found_grain = false, invalid_voxel = false;
        if (!is_v2) {
            for (std::size_t i = 0; i < chunk_volume; ++i) {
                const Voxel b = decode_legacy_voxel_u8(frame[5 + i]);
                data[i] = b;
                invalid_voxel |= !valid_stored_voxel(b);
                found_water |= is_water(b);
                found_grain |= is_grain(b);
            }
        } else {
            const std::uint8_t* p = frame.data() + 5;
            for (std::size_t i = 0; i < chunk_volume; ++i) {
                const Voxel b = static_cast<Voxel>((std::uint16_t(p[i * 2]) << 8) | std::uint16_t(p[i * 2 + 1]));
                data[i] = b;
                invalid_voxel |= !valid_stored_voxel(b);
                found_water |= is_water(b);
                found_grain |= is_grain(b);
            }
        }
        if(!water_format_ && found_water)throw std::runtime_error("Water data without world format marker");
        if(!grain_format_ && found_grain)throw std::runtime_error("Grain data without world format marker");
        if (invalid_voxel || !world.load_chunk(c,data)) throw std::runtime_error("Invalid chunk content or world capacity exceeded: " + path.string());
    }
    recover(world);
    if(world.water_units()>max_water_units)throw std::runtime_error("World water capacity exceeded");
    (void)load_bodies(); // Reject corrupt body state before the server starts.
    const auto bond_path=directory_/bonds_name;
    if(std::filesystem::exists(bond_path)) {
        if(!bond_format_)throw std::runtime_error("Bond snapshot without world format marker");
        const auto size=std::filesystem::file_size(bond_path);
        if(size>max_bond_snapshot_bytes)throw std::runtime_error("Bond snapshot too large");
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
        std::ifstream in(bond_path,std::ios::binary);in.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
        if(!in || in.peek()!=std::char_traits<char>::eof())throw std::runtime_error("Cannot read bond snapshot");
        auto loaded=decode_broken_bonds(bytes);
        for(const auto& b:loaded.entries()) {
            const Voxel a=world.get(b.first),c=world.get(voxel_bond_other(b));
            if(!is_solid_material(a) || is_grain(a) || !is_solid_material(c) || is_grain(c))
                throw std::runtime_error("Bond snapshot refers to missing or non-solid terrain");
        }
        broken_bonds_=std::move(loaded);
    }
}
std::vector<StoredBody> Storage::load_bodies() const {
    if(poisoned_)throw std::runtime_error("Storage recovery required");
    auto path=directory_/bodies_name;if(!std::filesystem::exists(path))return {};
    if(!body_format_)throw std::runtime_error("Body snapshot without world format marker");
    auto size=std::filesystem::file_size(path);if(size>max_body_snapshot_bytes)throw std::runtime_error("Body snapshot too large");
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));std::ifstream in(path,std::ios::binary);
    in.read(reinterpret_cast<char*>(data.data()),static_cast<std::streamsize>(data.size()));
    if(!in || in.peek()!=std::char_traits<char>::eof())throw std::runtime_error("Cannot read body snapshot");
    if(!rotation_format_ && data.size()>=5 && data[4]=='2')throw std::runtime_error("Rotation snapshot without world format marker");
    if(!rigid6d_format_ && data.size()>=5 && data[4]=='3')throw std::runtime_error("6-DOF snapshot without world format marker");
    if(data.size()>=5 && data[4]=='4' && (!rigid6d_format_ || !voxels16_format_))throw std::runtime_error("Wide body snapshot without world format marker");
    if(data.size()>=5 && data[4]=='5' && (!body_bond_format_ || !rigid6d_format_ || !voxels16_format_))throw std::runtime_error("Body damage snapshot without world format marker");
    return decode_bodies(data);
}
void Storage::recover(World& world) {
    auto path=directory_/transaction_name;
    if(!std::filesystem::exists(path))return;
    poisoned_=true;
    auto tx=decode_transaction(path);
    if(tx.wide_voxels && !voxels16_format_)throw std::runtime_error("Wide voxel transaction without world format marker");
    if(!water_format_)for(const auto& [c,chunk]:tx.chunks) { (void)c;if(std::any_of(chunk.begin(),chunk.end(),is_water))throw std::runtime_error("Water transaction without world format marker"); }
    if(!grain_format_)for(const auto& [c,chunk]:tx.chunks) { (void)c;if(std::any_of(chunk.begin(),chunk.end(),is_grain))throw std::runtime_error("Grain transaction without world format marker"); }
    if(tx.bodies && !body_format_)throw std::runtime_error("Body transaction without world format marker");
    if(tx.bodies && tx.bodies->size()>=5 && (*tx.bodies)[4]=='5' &&
       (!body_bond_format_ || !rigid6d_format_ || !voxels16_format_))throw std::runtime_error("Body damage transaction without world format marker");
    if(tx.bonds && !bond_format_)throw std::runtime_error("Bond transaction without world format marker");
    // Even a legacy journal without a bond section must not replay chunks
    // that make an existing damage snapshot invalid. A new journal may have
    // already replaced the snapshot, so in that case validate the journal's
    // authoritative candidate instead of the previous on-disk file.
    std::optional<BrokenBonds> replay_bonds;
    if(tx.bonds)replay_bonds=decode_broken_bonds(*tx.bonds);
    else if(std::filesystem::exists(directory_/bonds_name)) {
        if(!bond_format_)throw std::runtime_error("Bond snapshot without world format marker");
        const auto size=std::filesystem::file_size(directory_/bonds_name);
        if(size>max_bond_snapshot_bytes)throw std::runtime_error("Bond snapshot too large");
        std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
        std::ifstream in(directory_/bonds_name,std::ios::binary);
        in.read(reinterpret_cast<char*>(data.data()),static_cast<std::streamsize>(data.size()));
        if(!in || in.peek()!=std::char_traits<char>::eof())throw std::runtime_error("Cannot read bond snapshot");
        replay_bonds=decode_broken_bonds(data);
    }
    if(replay_bonds) {
        std::unordered_map<Vec3,const Chunk*,Vec3Hash> replacing;
        for(const auto& [c,chunk]:tx.chunks)replacing.emplace(c,&chunk);
        auto after=[&](Vec3 p)->Voxel {
            const auto a=address_of(p);auto it=replacing.find(a.chunk);
            return it==replacing.end()?world.get(p):(*it->second)[index(a.x,a.y,a.z)];
        };
        for(const auto& bond:replay_bonds->entries()) {
            const auto a=after(bond.first),b=after(voxel_bond_other(bond));
            if(!is_solid_material(a) || is_grain(a) || !is_solid_material(b) || is_grain(b))
                throw std::runtime_error("Transaction bond refers to missing or non-solid terrain");
        }
    }
    if(tx.bodies && !rotation_format_ && tx.bodies->size()>=5 && (*tx.bodies)[4]=='2')throw std::runtime_error("Rotation transaction without world format marker");
    if(tx.bodies && !rigid6d_format_ && tx.bodies->size()>=5 && (*tx.bodies)[4]=='3')throw std::runtime_error("6-DOF transaction without world format marker");
    if(tx.bodies && tx.bodies->size()>=5 && (*tx.bodies)[4]=='4' && (!rigid6d_format_ || !voxels16_format_))throw std::runtime_error("Wide body transaction without world format marker");
    std::size_t new_chunks=0;std::uint64_t old_water=0,new_water=0;
    for(const auto& [c,chunk]:tx.chunks) {
        if(!world.has_chunk(c))++new_chunks;
        for(auto v:world.chunk(c))old_water+=water_amount(v);
        for(auto v:chunk)new_water+=water_amount(v);
    }
    if(world.water_units()-old_water+new_water>max_water_units)throw std::runtime_error("Transaction journal exceeds water capacity");
    if(new_chunks>world.remaining_chunks())throw std::runtime_error("Transaction journal exceeds world capacity");
    for(const auto& [c,chunk]:tx.chunks) {
        std::string error;if(!write_chunk(world,c,chunk,error))throw std::runtime_error("Transaction journal recovery failed: "+error);
    }
    if(tx.bodies) {bool published=false;publish_file(directory_,bodies_name,*tx.bodies,true,published,true);}
    if(tx.bonds) {bool published=false;publish_file(directory_,bonds_name,*tx.bonds,true,published,true);}
    remove_journal(directory_,true);poisoned_=false;
}
void Storage::write_format_metadata() {
    std::string version="biomes-7",extra;
    if(std::filesystem::exists(directory_/"generator.txt")) {
        std::ifstream in(directory_/"generator.txt");
        if(!(in>>version) || (in>>extra))throw std::runtime_error("Invalid generator metadata");
    }
    const auto plus=version.find('+');
    const std::string base=(plus==std::string::npos)?version:version.substr(0,plus);
    if(!parse_terrain_version_tag(base))throw std::runtime_error("Invalid generator metadata");
    std::string text=base;
    if(body_format_)text+="+objects-1";
    if(grain_format_)text+="+grains-1";
    if(water_format_)text+="+water-1";
    if(rotation_format_)text+="+rotation-1";
    if(rigid6d_format_)text+="+rigid6d-1";
    if(voxels16_format_)text+="+voxels16-1";
    if(bond_format_)text+="+bonds-1";
    if(body_bond_format_)text+="+bodybonds-1";
    text+="\n";
    std::vector<std::uint8_t> bytes(text.begin(),text.end());
    bool published=false;
    try {publish_file(directory_,"generator.txt",bytes,true,published,!fast_io_);}
    catch(...) {if(published)poisoned_=true;throw;}
}
void Storage::pin_body_format() {
    if(body_format_)return;
    body_format_=true;
    try {write_format_metadata();}
    catch(...) {body_format_=false;throw;}
}
void Storage::pin_grain_format() {
    if(grain_format_)return;
    pin_body_format();
    grain_format_=true;
    try {write_format_metadata();}
    catch(...) {grain_format_=false;throw;}
}
void Storage::pin_water_format() {
    if(water_format_)return;
    pin_grain_format();
    water_format_=true;
    try {write_format_metadata();}
    catch(...) {water_format_=false;throw;}
}
void Storage::pin_rotation_format() {
    if(rotation_format_)return;
    pin_body_format();
    rotation_format_=true;
    try {write_format_metadata();}
    catch(...) {rotation_format_=false;throw;}
}
void Storage::pin_rigid6d_format() {
    if(rigid6d_format_)return;
    pin_body_format();
    rigid6d_format_=true;
    try {write_format_metadata();}
    catch(...) {rigid6d_format_=false;throw;}
}
void Storage::pin_voxels16_format() {
    if(voxels16_format_)return;
    voxels16_format_=true;
    try {write_format_metadata();}
    catch(...) {voxels16_format_=false;throw;}
}
void Storage::pin_bond_format() {
    if(bond_format_)return;
    bond_format_=true;
    try {write_format_metadata();}
    catch(...) {bond_format_=false;throw;}
}
void Storage::pin_body_bond_format() {
    if(body_bond_format_)return;
    pin_body_format();
    body_bond_format_=true;
    try {write_format_metadata();}
    catch(...) {body_bond_format_=false;throw;}
}
bool Storage::prepare_bonds(const World& world,const std::vector<std::pair<Vec3,Chunk>>& chunks,
                            const std::vector<VoxelBond>& added,std::optional<BrokenBonds>& candidate,std::string& error) const {
    candidate.reset();
    bool relevant=!added.empty();
    for(const auto& [c,chunk]:chunks) {(void)chunk;if(broken_bonds_.touches_chunk(c)){relevant=true;break;}}
    if(!relevant)return true;
    std::unordered_map<Vec3,const Chunk*,Vec3Hash> changed;changed.reserve(chunks.size());
    for(const auto& [c,chunk]:chunks)changed.emplace(c,&chunk);
    auto after=[&](Vec3 p)->Voxel {
        const auto a=address_of(p);auto it=changed.find(a.chunk);
        return it==changed.end()?world.get(p):(*it->second)[index(a.x,a.y,a.z)];
    };
    BrokenBonds::Set touched;
    for(const auto& [c,chunk]:chunks) {
        (void)chunk;
        if(const auto* entries=broken_bonds_.in_chunk(c))touched.insert(entries->begin(),entries->end());
    }
    BrokenBonds::Set remove;
    for(auto b:touched) {
        const Vec3 other=voxel_bond_other(b);
        if(world.get(b.first)!=after(b.first) || world.get(other)!=after(other))remove.insert(b);
    }
    std::vector<VoxelBond> insert;insert.reserve(added.size());
    for(auto b:added) {
        if(!valid_voxel_bond(b)) {error="range";return false;}
        const auto a=after(b.first),c=after(voxel_bond_other(b));
        // Faces of extracted, smashed or otherwise replaced voxels no longer
        // exist in terrain and must not survive as damage on future blocks.
        if(!is_solid_material(a) || is_grain(a) || !is_solid_material(c) || is_grain(c))continue;
        if(!broken_bonds_.contains(b) || remove.contains(b))insert.push_back(b);
    }
    if(remove.empty() && insert.empty())return true;
    candidate=broken_bonds_;
    for(auto b:remove)candidate->erase(b);
    for(auto b:insert)if(!candidate->insert(b)){candidate.reset();error="capacity";return false;}
    if(candidate->entries()==broken_bonds_.entries())candidate.reset();
    return true;
}
bool Storage::set_chunks(World& world,const std::vector<std::pair<Vec3,Chunk>>& input,std::string& error,const std::vector<VoxelBond>& new_bonds) {
    return commit(world,input,nullptr,error,new_bonds);
}
bool Storage::set_scene(World& world,const std::vector<std::pair<Vec3,Chunk>>& chunks,const std::vector<StoredBody>& bodies,std::string& error,const std::vector<VoxelBond>& new_bonds) {
    if(poisoned_){error="storage";return false;}
    try {auto snapshot=encode_bodies(bodies);return commit(world,chunks,&snapshot,error,new_bonds);}
    catch(const std::exception& e){std::cerr<<"Invalid body snapshot: "<<e.what()<<'\n';error="range";return false;}
}
bool Storage::stage_fast_chunks(World& world,const std::vector<std::pair<Vec3,Chunk>>& input,std::string& error,const std::vector<VoxelBond>& new_bonds) {
    return stage_fast_impl(world,input,nullptr,error,new_bonds);
}
bool Storage::stage_fast_scene(World& world,const std::vector<std::pair<Vec3,Chunk>>& chunks,const std::vector<StoredBody>& bodies,std::string& error,const std::vector<VoxelBond>& new_bonds) {
    if(!fast_io_) return set_scene(world,chunks,bodies,error,new_bonds);
    if(poisoned_){error="storage";return false;}
    try {auto snapshot=encode_bodies(bodies);return stage_fast_impl(world,chunks,&snapshot,error,new_bonds);}
    catch(const std::exception& e){std::cerr<<"Invalid body snapshot: "<<e.what()<<'\n';error="range";return false;}
}
bool Storage::stage_fast_chunks_and_mark_bodies(World& world,const std::vector<std::pair<Vec3,Chunk>>& chunks,bool has_rotation,bool has_rigid6d,std::string& error,const std::vector<VoxelBond>& new_bonds) {
    if(!fast_io_) { error="not_fast"; return false; }
    try {
        pin_body_format();
        if(has_rotation) pin_rotation_format();
        if(has_rigid6d) pin_rigid6d_format();
    } catch(const std::exception& e) {
        std::cerr<<"Metadata pin failed: "<<e.what()<<'\n'; error="storage"; return false;
    }
    return stage_fast_impl(world,chunks,nullptr,error,new_bonds);
}
bool Storage::flush_deferred(World& world,std::string& error) {
    if(!has_deferred()) { error.clear(); return true; }
    return commit(world,{},nullptr,error);
}
bool Storage::stage_fast_impl(World& world,const std::vector<std::pair<Vec3,Chunk>>& input,const std::vector<std::uint8_t>* body_snapshot,std::string& error,const std::vector<VoxelBond>& new_bonds) {
    if(!fast_io_) return commit(world,input,body_snapshot,error,new_bonds);
    if(poisoned_){error="storage";return false;}
    if(input.size()>max_transaction_chunks){error="capacity";return false;}
    ChunkUpdates updates;updates.reserve(input.size());std::unordered_set<Vec3,Vec3Hash> seen;
    seen.reserve(input.size()*2+4);
    std::size_t new_chunks=0,new_deferred=0;bool has_grains=false,has_water=false,has_wide=false;std::uint64_t old_water=0,new_water=0;
    for(const auto& [c,chunk]:input) {
        if(!valid_chunk_position(c) || !seen.insert(c).second) {error="range";return false;}
        const Chunk& old=world.chunk_ref(c);
        bool same=true;
        bool invalid=false;
        std::uint64_t cw_old=0, cw_new=0;
        bool cg=false, cw=false, cwide=false;
        for(std::size_t i=0;i<chunk_volume;++i) {
            const Voxel ov=old[i], nv=chunk[i];
            invalid |= !valid_stored_voxel(nv);
            same &= (ov==nv);
            cw_old += water_amount(ov);
            cw_new += water_amount(nv);
            cg |= is_grain(nv);
            cw |= is_water(nv);
            std::uint8_t dummy=0;
            cwide |= !encode_legacy_voxel_u8(nv,dummy);
        }
        if(invalid) {error="range";return false;}
        if(same) continue;
        old_water += cw_old;
        new_water += cw_new;
        has_grains |= cg;
        has_water |= cw;
        has_wide |= cwide;
        if(!world.has_chunk(c))++new_chunks;
        if(!deferred_disk_chunks_.contains(c))++new_deferred;
        updates.emplace_back(c,chunk);
    }
    if(new_chunks>world.remaining_chunks() || world.water_units()-old_water+new_water>max_water_units){error="capacity";return false;}
    std::optional<BrokenBonds> next_bonds;
    if(!prepare_bonds(world,updates,new_bonds,next_bonds,error))return false;
    std::optional<std::vector<std::uint8_t>> bond_snapshot;
    if(next_bonds)bond_snapshot=encode_broken_bonds(*next_bonds);
    if(updates.empty() && !body_snapshot && !bond_snapshot)return true;
    if(!deferred_disk_chunks_.empty() && deferred_disk_chunks_.size()+new_deferred>max_transaction_chunks) {
        if(!flush_deferred(world,error))return false;
    }
    try {
        if(body_snapshot)pin_body_format();
        if(bond_snapshot)pin_bond_format();
        if(has_grains)pin_grain_format();
        if(has_water)pin_water_format();
        if(body_snapshot && body_snapshot->size()>=5 && (*body_snapshot)[4]=='2')pin_rotation_format();
        if(body_snapshot && body_snapshot->size()>=5 && (*body_snapshot)[4]=='5')pin_body_bond_format();
        if(body_snapshot && body_snapshot->size()>=5 && ((*body_snapshot)[4]=='3' || (*body_snapshot)[4]=='4' || (*body_snapshot)[4]=='5'))pin_rigid6d_format();
        if(has_wide || (body_snapshot && body_snapshot->size()>=5 && ((*body_snapshot)[4]=='4' || (*body_snapshot)[4]=='5')))pin_voxels16_format();
    } catch(const std::exception& e) {
        std::cerr<<"Metadata pin failed: "<<e.what()<<'\n';error="storage";return false;
    }
    for(const auto& [c,chunk]:updates) {
        if(!world.load_chunk(c,chunk)) {error="storage";return false;}
        deferred_disk_chunks_[c]=chunk;
    }
    if(body_snapshot) deferred_body_snapshot_=*body_snapshot;
    if(next_bonds) {broken_bonds_=std::move(*next_bonds);deferred_bond_snapshot_=std::move(*bond_snapshot);}
    return true;
}
bool Storage::commit(World& world,const std::vector<std::pair<Vec3,Chunk>>& input,const std::vector<std::uint8_t>* body_snapshot,std::string& error,const std::vector<VoxelBond>& new_bonds) {
    if(poisoned_){error="storage";return false;}
    if(input.size()>max_transaction_chunks){error="capacity";return false;}
    ChunkUpdates updates;updates.reserve(input.size()+deferred_disk_chunks_.size());
    std::unordered_set<Vec3,Vec3Hash> seen;
    seen.reserve(input.size()*2+4);
    std::size_t new_chunks=0,overlap_deferred=0;
    bool has_grains=false,has_water=false,has_wide=false;std::uint64_t old_water=0,new_water=0;
    for(const auto& [c,chunk]:input) {
        if(!valid_chunk_position(c) || !seen.insert(c).second) {error="range";return false;}
        const bool was_deferred=deferred_disk_chunks_.contains(c);
        if(was_deferred) ++overlap_deferred;
        const Chunk& old=world.chunk_ref(c);
        bool same=true;
        bool invalid=false;
        std::uint64_t cw_old=0, cw_new=0;
        bool cg=false, cw=false, cwide=false;
        for(std::size_t i=0;i<chunk_volume;++i) {
            const Voxel ov=old[i], nv=chunk[i];
            invalid |= !valid_stored_voxel(nv);
            same &= (ov==nv);
            cw_old += water_amount(ov);
            cw_new += water_amount(nv);
            cg |= is_grain(nv);
            cw |= is_water(nv);
            std::uint8_t dummy=0;
            cwide |= !encode_legacy_voxel_u8(nv,dummy);
        }
        if(invalid) {error="range";return false;}
        if(same && !was_deferred) continue;
        old_water += cw_old;
        new_water += cw_new;
        has_grains |= cg;
        has_water |= cw;
        has_wide |= cwide;
        if(!world.has_chunk(c))++new_chunks;
        updates.emplace_back(c,chunk);
    }
    if(new_chunks>world.remaining_chunks() || world.water_units()-old_water+new_water>max_water_units){error="capacity";return false;}
    std::optional<BrokenBonds> next_bonds;
    if(!prepare_bonds(world,updates,new_bonds,next_bonds,error))return false;
    std::optional<std::vector<std::uint8_t>> bond_snapshot;
    if(next_bonds)bond_snapshot=encode_broken_bonds(*next_bonds);
    // If merging deferred_disk_chunks_ would exceed max_transaction_chunks, flush deferred first!
    if(!deferred_disk_chunks_.empty() &&
       (deferred_disk_chunks_.size()-overlap_deferred)+updates.size()>max_transaction_chunks) {
        auto saved_deferred=std::move(deferred_disk_chunks_);
        auto saved_body=std::move(deferred_body_snapshot_);
        auto saved_bonds=std::move(deferred_bond_snapshot_);
        deferred_disk_chunks_.clear();
        deferred_body_snapshot_.reset();deferred_bond_snapshot_.reset();
        ChunkUpdates flush_batch;
        flush_batch.reserve(saved_deferred.size());
        bool fb_grains=false,fb_water=false,fb_wide=false;
        for(auto& [dc,dchunk]:saved_deferred) {
            fb_grains |= std::any_of(dchunk.begin(),dchunk.end(),is_grain);
            fb_water |= std::any_of(dchunk.begin(),dchunk.end(),is_water);
            fb_wide |= chunk_needs_voxels16(dchunk);
            flush_batch.emplace_back(dc,std::move(dchunk));
        }
        std::sort(flush_batch.begin(),flush_batch.end(),[](const auto& a,const auto& b) {
            if(a.first.y!=b.first.y)return a.first.y<b.first.y;
            if(a.first.z!=b.first.z)return a.first.z<b.first.z;
            return a.first.x<b.first.x;
        });
        const std::vector<std::uint8_t>* fb_snap=saved_body?&(*saved_body):nullptr;
        const std::vector<std::uint8_t>* fb_bonds=saved_bonds?&(*saved_bonds):nullptr;
        bool fb_pub=false;
        try {
            if(std::filesystem::exists(directory_/transaction_name)) {poisoned_=true;throw std::runtime_error("Pending transaction journal");}
            if(fb_snap)pin_body_format();
            if(fb_bonds)pin_bond_format();
            if(fb_grains)pin_grain_format();
            if(fb_water)pin_water_format();
            if(fb_snap && fb_snap->size()>=5 && (*fb_snap)[4]=='2')pin_rotation_format();
            if(fb_snap && fb_snap->size()>=5 && (*fb_snap)[4]=='5')pin_body_bond_format();
            if(fb_snap && fb_snap->size()>=5 && ((*fb_snap)[4]=='3' || (*fb_snap)[4]=='4' || (*fb_snap)[4]=='5'))pin_rigid6d_format();
            if(fb_wide || (fb_snap && fb_snap->size()>=5 && ((*fb_snap)[4]=='4' || (*fb_snap)[4]=='5')))pin_voxels16_format();
            auto journal=encode_transaction(flush_batch,fb_snap,fb_bonds);publish_file(directory_,transaction_name,journal,false,fb_pub,!fast_io_);poisoned_=true;
            for(const auto& [dc,dchunk]:flush_batch) if(!write_chunk(world,dc,dchunk,error,true))throw std::runtime_error("Chunk write failed: "+error);
            if(fb_snap) {bool op=false;publish_file(directory_,bodies_name,*fb_snap,true,op,!fast_io_);}
            if(fb_bonds) {bool op=false;publish_file(directory_,bonds_name,*fb_bonds,true,op,!fast_io_);}
            remove_journal(directory_,!fast_io_);poisoned_=false;
        } catch(const std::exception& e) {
            if(fb_pub)poisoned_=true;
            if(!poisoned_) {
                for(auto& [c,chunk]:flush_batch)deferred_disk_chunks_.emplace(c,std::move(chunk));
                deferred_body_snapshot_=std::move(saved_body);
                deferred_bond_snapshot_=std::move(saved_bonds);
            }
            std::cerr<<"Deferred flush failed: "<<e.what()<<'\n';error="storage";return false;
        }
    }
    // Fold any remaining deferred RAM-published chunks into this atomic commit
    std::unordered_set<Vec3,Vec3Hash> force_disk_set;
    if(!deferred_disk_chunks_.empty()) {
        force_disk_set.reserve(deferred_disk_chunks_.size());
        for(const auto& [dc,dchunk]:deferred_disk_chunks_) {
            force_disk_set.insert(dc);
            if(seen.insert(dc).second) {
                has_grains |= std::any_of(dchunk.begin(),dchunk.end(),is_grain);
                has_water |= std::any_of(dchunk.begin(),dchunk.end(),is_water);
                has_wide |= chunk_needs_voxels16(dchunk);
                updates.emplace_back(dc,dchunk);
            }
        }
    }
    const std::vector<std::uint8_t>* eff_body=body_snapshot?body_snapshot:(deferred_body_snapshot_?&(*deferred_body_snapshot_):nullptr);
    const std::vector<std::uint8_t>* eff_bonds=bond_snapshot?&*bond_snapshot:(deferred_bond_snapshot_?&*deferred_bond_snapshot_:nullptr);
    if(updates.empty() && !eff_body && !eff_bonds)return true;
    if(updates.size()==1 && !eff_body && !eff_bonds && force_disk_set.empty() && (!has_grains || grain_format_) && (!has_water || water_format_) && (!has_wide || voxels16_format_))return set_chunk(world,updates[0].first,updates[0].second,error);
    std::sort(updates.begin(),updates.end(),[](const auto& a,const auto& b) {
        if(a.first.y!=b.first.y)return a.first.y<b.first.y;
        if(a.first.z!=b.first.z)return a.first.z<b.first.z;
        return a.first.x<b.first.x;
    });
    bool published=false;
    try {
        if(std::filesystem::exists(directory_/transaction_name)) {poisoned_=true;throw std::runtime_error("Pending transaction journal");}
        if(eff_body)pin_body_format();
        if(eff_bonds)pin_bond_format();
        if(has_grains)pin_grain_format();
        if(has_water)pin_water_format();
        if(eff_body && eff_body->size()>=5 && (*eff_body)[4]=='2')pin_rotation_format();
        if(eff_body && eff_body->size()>=5 && (*eff_body)[4]=='5')pin_body_bond_format();
        if(eff_body && eff_body->size()>=5 && ((*eff_body)[4]=='3' || (*eff_body)[4]=='4' || (*eff_body)[4]=='5'))pin_rigid6d_format();
        if(has_wide || (eff_body && eff_body->size()>=5 && ((*eff_body)[4]=='4' || (*eff_body)[4]=='5')))pin_voxels16_format();
        auto journal=encode_transaction(updates,eff_body,eff_bonds);publish_file(directory_,transaction_name,journal,false,published,!fast_io_);poisoned_=true;
        for(const auto& [c,chunk]:updates) if(!write_chunk(world,c,chunk,error,force_disk_set.contains(c)))throw std::runtime_error("Chunk write failed: "+error);
        if(eff_body) {bool object_published=false;publish_file(directory_,bodies_name,*eff_body,true,object_published,!fast_io_);}
        if(eff_bonds) {bool object_published=false;publish_file(directory_,bonds_name,*eff_bonds,true,object_published,!fast_io_);}
        remove_journal(directory_,!fast_io_);poisoned_=false;
        if(next_bonds)broken_bonds_=std::move(*next_bonds);
        deferred_disk_chunks_.clear();
        deferred_body_snapshot_.reset();deferred_bond_snapshot_.reset();
        return true;
    } catch(const std::exception& e) {
        if(published)poisoned_=true;
        std::cerr<<"Transaction failed: "<<e.what()<<'\n';error="storage";return false;
    }
}
bool Storage::set(World& world, Vec3 p, Voxel value, std::string& error) {
    if(poisoned_) {error="storage"; return false;}
    if (!valid_voxel_position(p) || (value != air && !is_solid_material(value))) { error="range"; return false; }
    if (world.get(p) == value) return true;
    auto a = address_of(p);
    if (!world.can_modify(a.chunk)) { error="capacity"; return false; }
    auto chunk = world.chunk(a.chunk); chunk[index(a.x,a.y,a.z)] = value;
    if (fast_io_) return stage_fast_chunks(world,{{a.chunk,chunk}},error);
    if (has_deferred() || value > legacy_u8_max_material) return commit(world,{{a.chunk,chunk}},nullptr,error);
    return set_chunk(world,a.chunk,chunk,error);
}
bool Storage::set_chunk(World& world, Vec3 c, const Chunk& chunk, std::string& error) {
    if(poisoned_) {error="storage"; return false;}
    if(has_deferred() || (!voxels16_format_ && chunk_needs_voxels16(chunk))) return commit(world,{{c,chunk}},nullptr,error);
    if(broken_bonds_.touches_chunk(c)) {
        std::optional<BrokenBonds> changed;
        if(!prepare_bonds(world,{{c,chunk}},{},changed,error))return false;
        if(changed)return commit(world,{{c,chunk}},nullptr,error);
    }
    std::uint64_t old_water=0,new_water=0;
    if(valid_chunk_position(c)) {
        const Chunk& old=world.chunk_ref(c);
        for(auto v:old)old_water+=water_amount(v);
        for(auto v:chunk)new_water+=water_amount(v);
    }
    if(world.water_units()-old_water+new_water>max_water_units){error="capacity";return false;}
    return write_chunk(world,c,chunk,error,false);
}
bool Storage::write_chunk(World& world, Vec3 c, const Chunk& chunk, std::string& error, bool force_disk) {
    const bool needs_wide = chunk_needs_voxels16(chunk);
    if (!valid_chunk_position(c) || std::any_of(chunk.begin(),chunk.end(),[](Voxel v){return !valid_stored_voxel(v);}) || (!grain_format_ && std::any_of(chunk.begin(),chunk.end(),is_grain)) || (!water_format_ && std::any_of(chunk.begin(),chunk.end(),is_water)) || (needs_wide && !voxels16_format_)) { error="range"; return false; }
    const bool same_in_ram = (world.chunk_ref(c) == chunk);
    if (same_in_ram && !force_disk) return true;
    if (!world.can_modify(c)) { error="capacity"; return false; }
    std::vector<std::uint8_t> frame;
    encode_chunk_frame(chunk, frame);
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
        write_bytes(frame.data(),static_cast<DWORD>(frame.size()));
        if (!fast_io_ && !FlushFileBuffers(fd)) throw std::runtime_error("FlushFileBuffers failed");
        if (!CloseHandle(fd)) { fd=INVALID_HANDLE_VALUE; throw std::runtime_error("CloseHandle failed"); }
        fd=INVALID_HANDLE_VALUE;
        if (!MoveFileExW(temp.c_str(),(directory_/name(c)).c_str(),MOVEFILE_REPLACE_EXISTING|(fast_io_?0:MOVEFILE_WRITE_THROUGH))) throw std::runtime_error("MoveFileEx failed");
        renamed=true;
        if (!same_in_ram && !world.load_chunk(c,chunk)) throw std::runtime_error("Failed to publish chunk");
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
        write_all(fd,frame.data(),frame.size());
        if (!fast_io_ && fsync(fd) != 0) throw std::runtime_error(std::strerror(errno));
        if (close(fd) != 0) { fd=-1; throw std::runtime_error(std::strerror(errno)); }
        fd=-1;
        if (rename(temp.c_str(),(directory_/name(c)).c_str()) != 0) throw std::runtime_error(std::strerror(errno));
        renamed = true;
        // After rename, publish the same state in memory even if directory fsync fails.
        // This avoids contradicting a file already visible on disk.
        if (!same_in_ram && !world.load_chunk(c,chunk)) throw std::runtime_error("Failed to publish chunk");
        if (!fast_io_) {
            int dirfd = open(directory_.c_str(),O_RDONLY);
            if (dirfd < 0) throw std::runtime_error(std::strerror(errno));
            int status = fsync(dirfd); int saved_errno = errno; close(dirfd);
            if (status != 0) throw std::runtime_error(std::strerror(saved_errno));
        }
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
