#include "voxgie/entity_stream.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>

namespace voxgie {
namespace {
constexpr bool ascii_space(char c) noexcept {
    return c==' ' || static_cast<unsigned>(static_cast<unsigned char>(c)-'\t')<5u;
}
bool next_token(std::string_view& rest,std::string_view& token) noexcept {
    std::size_t i=0;
    while(i<rest.size() && ascii_space(rest[i]))++i;
    if(i==rest.size()) {rest={};return false;}
    std::size_t end=i+1;
    while(end<rest.size() && !ascii_space(rest[end]))++end;
    token=rest.substr(i,end-i);
    rest.remove_prefix(end);
    return true;
}
template<class T> bool integer(std::string_view s,T& v) noexcept {
    auto [p,e]=std::from_chars(s.data(),s.data()+s.size(),v);
    return e==std::errc{} && p==s.data()+s.size();
}
bool number(std::string_view s,double& v) noexcept {
    auto [p,e]=std::from_chars(s.data(),s.data()+s.size(),v);
    return e==std::errc{} && p==s.data()+s.size() && std::isfinite(v);
}
}
bool EntityStream::apply_list(std::string_view response) {
    if(response.size()>65536)return false;
    std::string_view rest=response,tag,count_tok,extra;
    std::size_t n=0;
    if(!next_token(rest,tag) || tag!="OK" || !next_token(rest,count_tok) || !integer(count_tok,n) || n>64)return false;
    if(n==0) {
        if(next_token(rest,extra))return false;
        if(download_) {
            if(download_->outstanding)download_->cancelled=true;
            else download_.reset();
        }
        records_.clear();refresh_needed_=false;return true;
    }
    const std::size_t width=angular_protocol_?14:8;
    std::vector<Record> next;next.reserve(n);
    std::array<std::uint64_t,64> seen_ids{};
    for(std::size_t i=0;i<n;++i) {
        std::array<std::string_view,14> t{};
        for(std::size_t k=0;k<width;++k)if(!next_token(rest,t[k]))return false;
        Record r;
        if(!integer(t[0],r.id) || !r.id ||
           !integer(t[1],r.revision) || !r.revision ||
           !integer(t[2],r.origin.x) || !integer(t[3],r.origin.y) || !integer(t[4],r.origin.z) ||
           !valid_voxel_position(r.origin) || !number(t[5],r.offset) || r.offset<0 || r.offset>=1 ||
           !number(t[6],r.velocity) || r.velocity < -100 || r.velocity>0 ||
           !integer(t[7],r.count) || !r.count || r.count>VoxelBody::max_voxels)return false;
        for(std::size_t k=0;k<i;++k)if(seen_ids[k]==r.id)return false;
        seen_ids[i]=r.id;
        if(angular_protocol_) {
            int axis=0,sign=0;Vec3 pivot{};
            if(!integer(t[8],axis) || !integer(t[9],sign) ||
               !integer(t[10],pivot.x) || !integer(t[11],pivot.y) || !integer(t[12],pivot.z) ||
               !number(t[13],r.angle))return false;
            if(axis==-1) {
                if(sign!=0 || !(pivot==Vec3{}) || r.angle!=0)return false;
            } else {
                constexpr double half_pi=1.57079632679489661923;
                if((axis!=0 && axis!=2) || (axis==0 && pivot.z!=0) || (axis==2 && pivot.x!=0) || (sign!=1 && sign!=-1) || std::abs(r.angle)>half_pi || r.angle*sign>0 || r.offset!=0 || r.velocity!=0 ||
                   pivot.x < -2*coordinate_limit || pivot.x >= 2*coordinate_limit ||
                   pivot.z < -2*coordinate_limit || pivot.z >= 2*coordinate_limit ||
                   pivot.y < -2*vertical_coordinate_limit || pivot.y >= 2*vertical_coordinate_limit)return false;
                r.pivot=RotationPivot{axis,sign,pivot};
            }
        }
        auto old=std::find_if(records_.begin(),records_.end(),[&](const auto& a){return a.id==r.id;});
        if(old==records_.end()) {r.first_origin=r.origin;r.first_offset=r.offset;r.new_entity=true;}
        if(old!=records_.end() && old->revision==r.revision) {
            r.first_origin=old->first_origin;r.first_offset=old->first_offset;r.new_entity=old->new_entity;
            if(old->count!=r.count)return false;
            if(old->ready) {
                if(old->origin==r.origin &&
                   std::bit_cast<std::uint64_t>(old->offset)==std::bit_cast<std::uint64_t>(r.offset) &&
                   old->pivot==r.pivot &&
                   std::bit_cast<std::uint64_t>(old->angle)==std::bit_cast<std::uint64_t>(r.angle)) {
                    r.ready=old->ready;
                } else {
                    auto updated=std::make_shared<EntityReplica>(*old->ready);
                    if((old->pivot && !updated->set_rotation(std::nullopt)) || !updated->set_pose(r.origin,r.offset) ||
                       (r.pivot && !updated->set_rotation(r.pivot,r.angle)))return false;
                    r.ready=std::move(updated);
                }
            }
        }
        next.push_back(std::move(r));
    }
    if(next_token(rest,extra))return false;
    if(download_) {
        auto it=std::find_if(next.begin(),next.end(),[&](const auto& r){return r.id==download_->id && r.revision==download_->revision && r.count==download_->total;});
        if(it==next.end()) {
            if(download_->outstanding)download_->cancelled=true;
            else download_.reset();
        }
    }
    records_=std::move(next);refresh_needed_=false;return true;
}
std::optional<std::string> EntityStream::next_page() {
    if(refresh_needed_ || (download_ && download_->outstanding))return std::nullopt;
    if(!download_) {
        auto it=std::find_if(records_.begin(),records_.end(),[](const auto& r){return !r.ready;});
        if(it==records_.end())return std::nullopt;
        download_.emplace();download_->id=it->id;download_->revision=it->revision;download_->total=it->count;
        download_->cells.reserve(it->count);
    }
    download_->outstanding=true;
    return "ENTITY_PAGE "+std::to_string(download_->id)+" "+std::to_string(download_->revision)+" "+std::to_string(download_->cells.size())+" 128";
}
bool EntityStream::apply_page(std::string_view response) {
    if(!download_ || !download_->outstanding || response.size()>65536)return false;
    // Drain an already-sent request after its list entry was replaced/removed.
    // No new request can be issued until this response has been consumed.
    if(download_->cancelled) {download_.reset();return true;}
    if(response=="ERR stale" || response=="ERR entity") {download_.reset();refresh_needed_=true;return true;}
    std::string_view rest=response,h[6],extra;
    for(auto& tok:h)if(!next_token(rest,tok))return false;
    std::uint64_t id=0,rev=0;std::size_t start=0,n=0,total=0;
    if(h[0]!="OK" || !integer(h[1],id) || !integer(h[2],rev) || !integer(h[3],start) ||
       !integer(h[4],n) || !integer(h[5],total) || id!=download_->id || rev!=download_->revision ||
       start!=download_->cells.size() || total!=download_->total || !n || n>128 || n>total-start)return false;
    std::vector<BodyCell> page;page.reserve(n);
    for(std::size_t i=0;i<n;++i) {
        std::string_view ct[4];
        for(auto& tok:ct)if(!next_token(rest,tok))return false;
        BodyCell cell{};int material=0;
        if(!integer(ct[0],cell.position.x) || !integer(ct[1],cell.position.y) || !integer(ct[2],cell.position.z) ||
           !integer(ct[3],material) || material<=air || material>max_material || material==water ||
           cell.position.x < -2*coordinate_limit || cell.position.x >= 2*coordinate_limit ||
           cell.position.z < -2*coordinate_limit || cell.position.z >= 2*coordinate_limit ||
           cell.position.y < -2*vertical_coordinate_limit || cell.position.y >= 2*vertical_coordinate_limit)return false;
        cell.material=static_cast<Voxel>(material);page.push_back(cell);
    }
    if(next_token(rest,extra))return false;
    if(download_->cells.size()+page.size()==total) {
        auto all=download_->cells;all.insert(all.end(),page.begin(),page.end());
        auto it=std::find_if(records_.begin(),records_.end(),[&](const auto& r){return r.id==id && r.revision==rev;});
        if(it==records_.end())return false;
        auto object=EntityReplica::create(id,rev,it->origin,it->offset,all);
        if(!object || (it->pivot && !object->set_rotation(it->pivot,it->angle)))return false;
        if(it->new_entity)(void)object->set_initial_pose(it->first_origin,it->first_offset);
        it->ready=std::make_shared<const EntityReplica>(std::move(*object));download_.reset();
    } else {download_->cells.insert(download_->cells.end(),page.begin(),page.end());download_->outstanding=false;}
    return true;
}
bool EntityStream::complete() const noexcept {
    if(refresh_needed_ || download_)return false;
    return std::all_of(records_.begin(),records_.end(),[](const auto& r){return bool(r.ready);});
}
std::vector<std::shared_ptr<const EntityReplica>> EntityStream::snapshot() const {
    std::vector<std::shared_ptr<const EntityReplica>> result;result.reserve(records_.size());
    for(const auto& r:records_)if(r.ready)result.push_back(r.ready);
    return result;
}
}
