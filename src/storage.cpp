#include "voxgie/storage.hpp"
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
std::uint32_t checksum(const Chunk& c) { std::uint32_t h=2166136261u; for (auto v:c) h=(h^v)*16777619u; return h; }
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
constexpr std::size_t max_transaction_chunks = 4096;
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
struct Transaction { ChunkUpdates chunks; std::optional<std::vector<std::uint8_t>> bodies; };
std::vector<std::uint8_t> encode_transaction(const ChunkUpdates& updates,const std::vector<std::uint8_t>* bodies) {
    std::vector<std::uint8_t> bytes;bytes.reserve(5+8+updates.size()*(24+chunk_volume)+(bodies?bodies->size():0)+4);
    for(char c:std::string(bodies?"VGJ02":"VGJ01"))bytes.push_back(static_cast<std::uint8_t>(c));
    append_integer(bytes,updates.size(),4);if(bodies)append_integer(bytes,bodies->size(),4);
    for(const auto& [c,chunk]:updates) {
        append_integer(bytes,std::bit_cast<std::uint64_t>(c.x),8);
        append_integer(bytes,std::bit_cast<std::uint64_t>(c.y),8);
        append_integer(bytes,std::bit_cast<std::uint64_t>(c.z),8);
        bytes.insert(bytes.end(),chunk.begin(),chunk.end());
    }
    if(bodies)bytes.insert(bytes.end(),bodies->begin(),bodies->end());
    append_integer(bytes,transaction_checksum(bytes,bytes.size()),4);return bytes;
}
Transaction decode_transaction(const std::filesystem::path& path) {
    const auto size=std::filesystem::file_size(path);
    constexpr std::size_t max_size=5+8+max_transaction_chunks*(24+chunk_volume)+max_body_snapshot_bytes+4;
    if(size<13 || size>max_size)throw std::runtime_error("Invalid transaction journal size");
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    std::ifstream in(path,std::ios::binary);in.read(reinterpret_cast<char*>(data.data()),static_cast<std::streamsize>(data.size()));
    if(!in || in.peek()!=std::char_traits<char>::eof())throw std::runtime_error("Invalid transaction journal");
    auto header=std::string(data.begin(),data.begin()+5);bool has_bodies=header=="VGJ02";
    if(header!="VGJ01" && !has_bodies)throw std::runtime_error("Invalid transaction journal header");
    if(has_bodies && size<17)throw std::runtime_error("Truncated transaction journal");
    std::size_t pos=5;auto count=read_integer(data,pos,4);auto body_size=has_bodies?read_integer(data,pos,4):0;
    if((!has_bodies && count==0) || count>max_transaction_chunks || (has_bodies && (body_size<13 || body_size>max_body_snapshot_bytes)) || size!=pos+count*(24+chunk_volume)+body_size+4)throw std::runtime_error("Invalid transaction journal count");
    std::size_t sum_pos=data.size()-4;auto stored=read_integer(data,sum_pos,4);
    if(stored!=transaction_checksum(data,data.size()-4))throw std::runtime_error("Transaction journal checksum mismatch");
    Transaction tx;tx.chunks.reserve(static_cast<std::size_t>(count));std::unordered_set<Vec3,Vec3Hash> seen;
    for(std::size_t i=0;i<count;++i) {
        Vec3 c{std::bit_cast<std::int64_t>(read_integer(data,pos,8)),std::bit_cast<std::int64_t>(read_integer(data,pos,8)),std::bit_cast<std::int64_t>(read_integer(data,pos,8))};
        if(!valid_chunk_position(c) || !seen.insert(c).second)throw std::runtime_error("Invalid transaction journal coordinate");
        Chunk chunk;std::copy_n(data.begin()+static_cast<std::ptrdiff_t>(pos),chunk_volume,chunk.begin());pos+=chunk_volume;
        if(std::any_of(chunk.begin(),chunk.end(),[](Voxel v){return !valid_stored_voxel(v);}))throw std::runtime_error("Invalid transaction journal material");
        tx.chunks.emplace_back(c,std::move(chunk));
    }
    if(has_bodies) {
        tx.bodies=std::vector<std::uint8_t>(data.begin()+static_cast<std::ptrdiff_t>(pos),data.begin()+static_cast<std::ptrdiff_t>(pos+body_size));
        (void)decode_bodies(*tx.bodies); // validate before replaying any chunk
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
void publish_file(const std::filesystem::path& dir,const char* name,const std::vector<std::uint8_t>& bytes,bool replace,bool& published) {
#ifdef _WIN32
    static std::atomic<unsigned long> serial{0};
    auto temp=dir/(L".journal-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(serial++)+L".tmp");
    HANDLE fd=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(fd==INVALID_HANDLE_VALUE)throw std::runtime_error("Cannot create transaction journal");
    try {
        DWORD wrote=0;
        if(!WriteFile(fd,bytes.data(),static_cast<DWORD>(bytes.size()),&wrote,nullptr) || wrote!=bytes.size())throw std::runtime_error("Cannot write transaction journal");
        if(!FlushFileBuffers(fd))throw std::runtime_error("Cannot flush transaction journal");
        if(!CloseHandle(fd)) {fd=INVALID_HANDLE_VALUE;throw std::runtime_error("Cannot close transaction journal");}
        fd=INVALID_HANDLE_VALUE;
        if(!MoveFileExW(temp.c_str(),(dir/name).c_str(),MOVEFILE_WRITE_THROUGH|(replace?MOVEFILE_REPLACE_EXISTING:0)))throw std::runtime_error("Cannot publish transaction journal");
        published=true;
    } catch(...) {if(fd!=INVALID_HANDLE_VALUE)CloseHandle(fd);if(!published)DeleteFileW(temp.c_str());throw;}
#else
    std::string temp=(dir/".journal-XXXXXX").string();int fd=mkstemp(temp.data());
    if(fd<0)throw std::runtime_error(std::strerror(errno));
    try {
        write_all(fd,bytes.data(),bytes.size());if(fsync(fd)!=0)throw std::runtime_error(std::strerror(errno));
        if(close(fd)!=0){fd=-1;throw std::runtime_error(std::strerror(errno));}fd=-1;
        (void)replace;
        if(rename(temp.c_str(),(dir/name).c_str())!=0)throw std::runtime_error(std::strerror(errno));
        published=true;sync_directory(dir);
    } catch(...) {if(fd>=0)close(fd);if(!published)unlink(temp.c_str());throw;}
#endif
}
void remove_journal(const std::filesystem::path& dir) {
    if(!std::filesystem::remove(dir/transaction_name))throw std::runtime_error("Cannot remove transaction journal");
#ifndef _WIN32
    sync_directory(dir);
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
#ifdef _WIN32
    if (lock_handle_) CloseHandle(static_cast<HANDLE>(lock_handle_));
#else
    if (lock_fd_ >= 0) close(lock_fd_);
#endif
}
void Storage::load(World& world) {
    if(poisoned_)throw std::runtime_error("Storage recovery requires a new Storage instance");
    body_format_=false;grain_format_=false;water_format_=false;rotation_format_=false;
    // Pin generator before reading chunks. Worlds predating metadata keep legacy terrain.
    auto metadata=directory_/"generator.txt";
    if(std::filesystem::exists(metadata)) {
        std::ifstream input(metadata); std::string version,extra;
        if(!(input>>version) || (input>>extra)) throw std::runtime_error("Invalid generator metadata");
        constexpr std::string_view rotation_suffix="+rotation-1";
        if(version.ends_with(rotation_suffix)) {rotation_format_=true;version.resize(version.size()-rotation_suffix.size());}
        constexpr std::string_view water_suffix="+water-1";
        if(version.ends_with(water_suffix)) {water_format_=true;version.resize(version.size()-water_suffix.size());}
        constexpr std::string_view grains_suffix="+grains-1";
        if(version.ends_with(grains_suffix)) {grain_format_=true;version.resize(version.size()-grains_suffix.size());}
        constexpr std::string_view suffix="+objects-1";
        if(version.ends_with(suffix)) {body_format_=true;version.resize(version.size()-suffix.size());}
        if(water_format_ && !grain_format_)throw std::runtime_error("Water format without grain marker");
        if(rotation_format_ && !body_format_)throw std::runtime_error("Rotation format without body marker");
        if(grain_format_ && !body_format_)throw std::runtime_error("Grain format without body marker");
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
        if(!water_format_ && std::any_of(data.begin(),data.end(),is_water))throw std::runtime_error("Water data without world format marker");
        if(!grain_format_ && std::any_of(data.begin(),data.end(),is_grain))throw std::runtime_error("Grain data without world format marker");
        if (stored != checksum(data) || !world.load_chunk(c,data)) throw std::runtime_error("Invalid chunk content or world capacity exceeded: " + entry.path().string());
    }
    recover(world);
    if(world.water_units()>max_water_units)throw std::runtime_error("World water capacity exceeded");
    (void)load_bodies(); // Reject corrupt body state before the server starts.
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
    return decode_bodies(data);
}
void Storage::recover(World& world) {
    auto path=directory_/transaction_name;
    if(!std::filesystem::exists(path))return;
    poisoned_=true;
    auto tx=decode_transaction(path);
    if(!water_format_)for(const auto& [c,chunk]:tx.chunks) { (void)c;if(std::any_of(chunk.begin(),chunk.end(),is_water))throw std::runtime_error("Water transaction without world format marker"); }
    if(!grain_format_)for(const auto& [c,chunk]:tx.chunks) { (void)c;if(std::any_of(chunk.begin(),chunk.end(),is_grain))throw std::runtime_error("Grain transaction without world format marker"); }
    if(tx.bodies && !body_format_)throw std::runtime_error("Body transaction without world format marker");
    if(tx.bodies && !rotation_format_ && tx.bodies->size()>=5 && (*tx.bodies)[4]=='2')throw std::runtime_error("Rotation transaction without world format marker");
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
    if(tx.bodies) {bool published=false;publish_file(directory_,bodies_name,*tx.bodies,true,published);}
    remove_journal(directory_);poisoned_=false;
}
void Storage::pin_body_format() {
    if(body_format_)return;
    std::ifstream in(directory_/"generator.txt");std::string version,extra;
    if(!(in>>version) || (in>>extra) || version.find('+')!=std::string::npos)throw std::runtime_error("Invalid generator metadata");
    in.close(); // Windows cannot replace a file while the CRT stream holds it open.
    std::string text=version+"+objects-1\n";std::vector<std::uint8_t> bytes(text.begin(),text.end());
    bool published=false;
    try {publish_file(directory_,"generator.txt",bytes,true,published);body_format_=true;}
    catch(...) {if(published)poisoned_=true;throw;}
}
void Storage::pin_grain_format() {
    if(grain_format_)return;
    pin_body_format();
    std::ifstream in(directory_/"generator.txt");std::string version,extra;
    if(!(in>>version) || (in>>extra))throw std::runtime_error("Invalid generator metadata");
    if(rotation_format_) {if(!version.ends_with("+rotation-1"))throw std::runtime_error("Invalid generator metadata");version.resize(version.size()-11);}
    if(!version.ends_with("+objects-1"))throw std::runtime_error("Invalid generator metadata");
    in.close();
    std::string text=version+"+grains-1"+(rotation_format_?"+rotation-1":"")+"\n";std::vector<std::uint8_t> bytes(text.begin(),text.end());
    bool published=false;
    try {publish_file(directory_,"generator.txt",bytes,true,published);grain_format_=true;}
    catch(...) {if(published)poisoned_=true;throw;}
}
void Storage::pin_water_format() {
    if(water_format_)return;
    pin_grain_format();
    std::ifstream in(directory_/"generator.txt");std::string version,extra;
    if(!(in>>version) || (in>>extra))throw std::runtime_error("Invalid generator metadata");
    if(rotation_format_) {if(!version.ends_with("+rotation-1"))throw std::runtime_error("Invalid generator metadata");version.resize(version.size()-11);}
    if(!version.ends_with("+objects-1+grains-1"))throw std::runtime_error("Invalid generator metadata");
    in.close();std::string text=version+"+water-1"+(rotation_format_?"+rotation-1":"")+"\n";std::vector<std::uint8_t> bytes(text.begin(),text.end());bool published=false;
    try {publish_file(directory_,"generator.txt",bytes,true,published);water_format_=true;}
    catch(...) {if(published)poisoned_=true;throw;}
}
void Storage::pin_rotation_format() {
    if(rotation_format_)return;
    pin_body_format();
    std::ifstream in(directory_/"generator.txt");std::string version,extra;
    if(!(in>>version) || (in>>extra) || version.find("+objects-1")==std::string::npos || version.ends_with("+rotation-1"))throw std::runtime_error("Invalid generator metadata");
    in.close();std::string text=version+"+rotation-1\n";std::vector<std::uint8_t> bytes(text.begin(),text.end());bool published=false;
    try {publish_file(directory_,"generator.txt",bytes,true,published);rotation_format_=true;}
    catch(...) {if(published)poisoned_=true;throw;}
}
bool Storage::set_chunks(World& world,const std::vector<std::pair<Vec3,Chunk>>& input,std::string& error) {
    return commit(world,input,nullptr,error);
}
bool Storage::set_scene(World& world,const std::vector<std::pair<Vec3,Chunk>>& chunks,const std::vector<StoredBody>& bodies,std::string& error) {
    if(poisoned_){error="storage";return false;}
    try {auto snapshot=encode_bodies(bodies);return commit(world,chunks,&snapshot,error);}
    catch(const std::exception& e){std::cerr<<"Invalid body snapshot: "<<e.what()<<'\n';error="range";return false;}
}
bool Storage::commit(World& world,const std::vector<std::pair<Vec3,Chunk>>& input,const std::vector<std::uint8_t>* body_snapshot,std::string& error) {
    if(poisoned_){error="storage";return false;}
    if(input.size()>max_transaction_chunks){error="capacity";return false;}
    ChunkUpdates updates;updates.reserve(input.size());std::unordered_set<Vec3,Vec3Hash> seen;
    std::size_t new_chunks=0;bool has_grains=false,has_water=false;std::uint64_t old_water=0,new_water=0;
    for(const auto& [c,chunk]:input) {
        if(!valid_chunk_position(c) || !seen.insert(c).second || std::any_of(chunk.begin(),chunk.end(),[](Voxel v){return !valid_stored_voxel(v);})) {error="range";return false;}
        auto old=world.chunk(c);if(old==chunk)continue;
        for(auto v:old)old_water+=water_amount(v);
        for(auto v:chunk)new_water+=water_amount(v);
        has_grains |= std::any_of(chunk.begin(),chunk.end(),is_grain);
        has_water |= std::any_of(chunk.begin(),chunk.end(),is_water);
        if(!world.has_chunk(c))++new_chunks;
        updates.emplace_back(c,chunk);
    }
    if(new_chunks>world.remaining_chunks() || world.water_units()-old_water+new_water>max_water_units){error="capacity";return false;}
    if(updates.empty() && !body_snapshot)return true;
    if(updates.size()==1 && !body_snapshot && (!has_grains || grain_format_) && (!has_water || water_format_))return set_chunk(world,updates[0].first,updates[0].second,error);
    std::sort(updates.begin(),updates.end(),[](const auto& a,const auto& b) {
        if(a.first.y!=b.first.y)return a.first.y<b.first.y;
        if(a.first.z!=b.first.z)return a.first.z<b.first.z;
        return a.first.x<b.first.x;
    });
    bool published=false;
    try {
        if(std::filesystem::exists(directory_/transaction_name)) {poisoned_=true;throw std::runtime_error("Pending transaction journal");}
        if(body_snapshot)pin_body_format();
        if(has_grains)pin_grain_format();
        if(has_water)pin_water_format();
        if(body_snapshot && body_snapshot->size()>=5 && (*body_snapshot)[4]=='2')pin_rotation_format();
        auto journal=encode_transaction(updates,body_snapshot);publish_file(directory_,transaction_name,journal,false,published);poisoned_=true;
        for(const auto& [c,chunk]:updates) if(!write_chunk(world,c,chunk,error))throw std::runtime_error("Chunk write failed: "+error);
        if(body_snapshot) {bool object_published=false;publish_file(directory_,bodies_name,*body_snapshot,true,object_published);}
        remove_journal(directory_);poisoned_=false;return true;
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
    return set_chunk(world,a.chunk,chunk,error);
}
bool Storage::set_chunk(World& world, Vec3 c, const Chunk& chunk, std::string& error) {
    if(poisoned_) {error="storage"; return false;}
    std::uint64_t old_water=0,new_water=0;
    if(valid_chunk_position(c)) {for(auto v:world.chunk(c))old_water+=water_amount(v);for(auto v:chunk)new_water+=water_amount(v);}
    if(world.water_units()-old_water+new_water>max_water_units){error="capacity";return false;}
    return write_chunk(world,c,chunk,error);
}
bool Storage::write_chunk(World& world, Vec3 c, const Chunk& chunk, std::string& error) {
    if (!valid_chunk_position(c) || std::any_of(chunk.begin(),chunk.end(),[](Voxel v){return !valid_stored_voxel(v);}) || (!grain_format_ && std::any_of(chunk.begin(),chunk.end(),is_grain)) || (!water_format_ && std::any_of(chunk.begin(),chunk.end(),is_water))) { error="range"; return false; }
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
