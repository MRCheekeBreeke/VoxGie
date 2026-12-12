#include "voxgie/broken_bonds.hpp"
#include <algorithm>
#include <bit>
#include <stdexcept>
#include <string_view>

namespace voxgie {
namespace {
void put(std::vector<std::uint8_t>& out,std::uint64_t value,int n) {
    for(int i=n-1;i>=0;--i)out.push_back(static_cast<std::uint8_t>(value>>(i*8)));
}
std::uint64_t read(const std::vector<std::uint8_t>& in,std::size_t& pos,int n) {
    if(pos>in.size() || std::size_t(n)>in.size()-pos)throw std::runtime_error("Truncated bond snapshot");
    std::uint64_t value=0;for(int i=0;i<n;++i)value=(value<<8)|in[pos++];return value;
}
std::uint32_t checksum(const std::vector<std::uint8_t>& in,std::size_t size) noexcept {
    std::uint32_t hash=2166136261u;for(std::size_t i=0;i<size;++i)hash=(hash^in[i])*16777619u;return hash;
}
bool less(const VoxelBond& a,const VoxelBond& b) noexcept {
    if(a.first.y!=b.first.y)return a.first.y<b.first.y;
    if(a.first.z!=b.first.z)return a.first.z<b.first.z;
    if(a.first.x!=b.first.x)return a.first.x<b.first.x;
    return a.axis<b.axis;
}
}
bool BrokenBonds::insert(VoxelBond b) {
    if(!valid_voxel_bond(b))return false;
    if(bonds_.contains(b))return true;
    if(bonds_.size()>=max_broken_bonds)return false;
    const Vec3 a=address_of(b.first).chunk,c=address_of(voxel_bond_other(b)).chunk;
    auto undo=[&](Vec3 chunk) noexcept {
        auto it=by_chunk_.find(chunk);
        if(it!=by_chunk_.end()) {it->second.erase(b);if(it->second.empty())by_chunk_.erase(it);}
    };
    try {
        by_chunk_[a].insert(b);
        if(!(a==c))by_chunk_[c].insert(b);
        bonds_.insert(b);
    } catch(...) {
        undo(a);if(!(a==c))undo(c);
        throw;
    }
    return true;
}
bool BrokenBonds::erase(VoxelBond b) {
    if(!bonds_.erase(b))return false;
    const Vec3 a=address_of(b.first).chunk,c=address_of(voxel_bond_other(b)).chunk;
    auto remove=[&](Vec3 chunk) {
        auto it=by_chunk_.find(chunk);
        if(it!=by_chunk_.end()) {it->second.erase(b);if(it->second.empty())by_chunk_.erase(it);}
    };
    remove(a);if(!(a==c))remove(c);
    return true;
}
std::vector<std::uint8_t> encode_broken_bonds(const BrokenBonds& bonds) {
    if(bonds.size()>max_broken_bonds)throw std::runtime_error("Too many broken bonds");
    std::vector<VoxelBond> order(bonds.entries().begin(),bonds.entries().end());
    std::sort(order.begin(),order.end(),less);
    std::vector<std::uint8_t> out;out.reserve(5+4+order.size()*25+4);
    for(char c:std::string_view("VGB01"))out.push_back(static_cast<std::uint8_t>(c));
    put(out,order.size(),4);
    for(auto b:order) {
        if(!valid_voxel_bond(b))throw std::runtime_error("Invalid bond snapshot coordinate");
        put(out,std::bit_cast<std::uint64_t>(b.first.x),8);
        put(out,std::bit_cast<std::uint64_t>(b.first.y),8);
        put(out,std::bit_cast<std::uint64_t>(b.first.z),8);
        put(out,b.axis,1);
    }
    put(out,checksum(out,out.size()),4);return out;
}
BrokenBonds decode_broken_bonds(const std::vector<std::uint8_t>& bytes) {
    if(bytes.size()<13 || bytes.size()>max_bond_snapshot_bytes ||
       !std::equal(bytes.begin(),bytes.begin()+5,"VGB01"))throw std::runtime_error("Invalid bond snapshot header");
    std::size_t pos=5;const auto n=read(bytes,pos,4);
    if(n>max_broken_bonds || bytes.size()!=13+n*25)throw std::runtime_error("Invalid bond snapshot size");
    std::size_t sum_pos=bytes.size()-4;
    if(read(bytes,sum_pos,4)!=checksum(bytes,bytes.size()-4))throw std::runtime_error("Bond snapshot checksum mismatch");
    BrokenBonds result;
    for(std::size_t i=0;i<n;++i) {
        VoxelBond b{{std::bit_cast<std::int64_t>(read(bytes,pos,8)),
                     std::bit_cast<std::int64_t>(read(bytes,pos,8)),
                     std::bit_cast<std::int64_t>(read(bytes,pos,8))},
                    static_cast<std::uint8_t>(read(bytes,pos,1))};
        if(!valid_voxel_bond(b) || result.contains(b) || !result.insert(b))throw std::runtime_error("Invalid or duplicate bond");
    }
    return result;
}
}
