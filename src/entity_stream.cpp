#include "voxgie/entity_stream.hpp"
#include "voxgie/body_storage.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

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
bool same_bits(double a,double b) noexcept {
    return std::bit_cast<std::uint64_t>(a)==std::bit_cast<std::uint64_t>(b);
}
bool same_pose6d(const EntityPose6D& a,const EntityPose6D& b) noexcept {
    return same_bits(a.com_pos.x,b.com_pos.x) && same_bits(a.com_pos.y,b.com_pos.y) && same_bits(a.com_pos.z,b.com_pos.z) &&
           same_bits(a.local_com.x,b.local_com.x) && same_bits(a.local_com.y,b.local_com.y) && same_bits(a.local_com.z,b.local_com.z) &&
           same_bits(a.orient.w,b.orient.w) && same_bits(a.orient.x,b.orient.x) && same_bits(a.orient.y,b.orient.y) && same_bits(a.orient.z,b.orient.z) &&
           same_bits(a.lin_vel.x,b.lin_vel.x) && same_bits(a.lin_vel.y,b.lin_vel.y) && same_bits(a.lin_vel.z,b.lin_vel.z) &&
           same_bits(a.ang_vel.x,b.ang_vel.x) && same_bits(a.ang_vel.y,b.ang_vel.y) && same_bits(a.ang_vel.z,b.ang_vel.z);
}
}
bool EntityStream::apply_list(std::string_view response) {
    if(response.size()>4194304)return false;
    if(!refresh_needed_ && !last_list_payload_.empty() && response==last_list_payload_)return true;
    std::string_view rest=response,tag,count_tok,extra;
    std::size_t n=0;
    if(!next_token(rest,tag) || tag!="OK" || !next_token(rest,count_tok) || !integer(count_tok,n) || n>max_stored_bodies)return false;
    if(n==0) {
        if(next_token(rest,extra))return false;
        if(download_) {
            if(download_->outstanding)download_->cancelled=true;
            else download_.reset();
        }
        records_.clear();refresh_needed_=false;
        last_list_payload_.assign(response.data(),response.size());
        return true;
    }

    std::unordered_map<std::uint64_t,const Record*> old_by_id;
    if(records_.size()>24) {
        old_by_id.reserve(records_.size()*2);
        for(const auto& rec:records_)old_by_id.emplace(rec.id,&rec);
    }
    auto find_old=[&](std::uint64_t id)->const Record* {
        if(!old_by_id.empty()) {
            auto it=old_by_id.find(id);
            return it==old_by_id.end()?nullptr:it->second;
        }
        auto it=std::find_if(records_.begin(),records_.end(),[&](const auto& a){return a.id==id;});
        return it==records_.end()?nullptr:&(*it);
    };

    if(mode_==EntityProtocolMode::v12_rigid6d) {
        std::vector<Record> next;next.reserve(n);
        std::array<std::uint64_t,64> seen_small{};
        std::unordered_set<std::uint64_t> seen_large;
        if(n>64)seen_large.reserve(n*2);
        for(std::size_t i=0;i<n;++i) {
            std::array<std::string_view,19> t{};
            for(std::size_t k=0;k<19;++k)if(!next_token(rest,t[k]))return false;
            Record r{};
            EntityPose6D pose{};
            if(!integer(t[0],r.id) || !r.id ||
               !integer(t[1],r.revision) || !r.revision ||
               !number(t[2],pose.com_pos.x) || !number(t[3],pose.com_pos.y) || !number(t[4],pose.com_pos.z) ||
               !number(t[5],pose.local_com.x) || !number(t[6],pose.local_com.y) || !number(t[7],pose.local_com.z) ||
               !number(t[8],pose.orient.w) || !number(t[9],pose.orient.x) || !number(t[10],pose.orient.y) || !number(t[11],pose.orient.z) ||
               !number(t[12],pose.lin_vel.x) || !number(t[13],pose.lin_vel.y) || !number(t[14],pose.lin_vel.z) ||
               !number(t[15],pose.ang_vel.x) || !number(t[16],pose.ang_vel.y) || !number(t[17],pose.ang_vel.z) ||
               !integer(t[18],r.count) || !r.count || r.count>VoxelBody::max_voxels)return false;
            if(pose.orient.norm_sq()<1e-8 ||
               std::abs(pose.com_pos.x)>double(coordinate_limit)+512.0 ||
               std::abs(pose.com_pos.z)>double(coordinate_limit)+512.0 ||
               std::abs(pose.com_pos.y)>double(vertical_coordinate_limit)+512.0)return false;
            pose.orient=pose.orient.normalized();
            if(n<=64) {
                for(std::size_t k=0;k<i;++k)if(seen_small[k]==r.id)return false;
                seen_small[i]=r.id;
            } else {
                if(!seen_large.insert(r.id).second)return false;
            }
            r.pose6d=pose;

            if(const Record* old=find_old(r.id)) {
                if(old->revision==r.revision) {
                    if(old->count!=r.count)return false;
                    if(old->ready) {
                        if(old->pose6d && same_pose6d(*old->pose6d,pose)) {
                            r.ready=old->ready;
                        } else {
                            auto updated=std::make_shared<EntityReplica>(*old->ready);
                            if(!updated->set_pose6d(pose))return false;
                            r.ready=std::move(updated);
                        }
                    } else if(old->fallback_ready && old->fallback_ready->pose6d()) {
                        auto updated=std::make_shared<EntityReplica>(*old->fallback_ready);
                        EntityPose6D fb=pose;
                        fb.local_com=old->fallback_ready->pose6d()->local_com;
                        fb.com_pos=pose.com_pos+pose.orient.rotate(fb.local_com-pose.local_com);
                        if(updated->set_pose6d(fb))r.fallback_ready=std::move(updated);
                    }
                } else {
                    const auto prev=old->ready?old->ready:old->fallback_ready;
                    if(prev && prev->pose6d()) {
                        auto updated=std::make_shared<EntityReplica>(*prev);
                        EntityPose6D fb=pose;
                        fb.local_com=prev->pose6d()->local_com;
                        fb.com_pos=pose.com_pos+pose.orient.rotate(fb.local_com-pose.local_com);
                        if(updated->set_pose6d(fb))r.fallback_ready=std::move(updated);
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
        records_=std::move(next);refresh_needed_=false;
        last_list_payload_.assign(response.data(),response.size());
        return true;
    }

    const bool angular=(mode_==EntityProtocolMode::v11_angular);
    const std::size_t width=angular?14:8;
    std::vector<Record> next;next.reserve(n);
    std::array<std::uint64_t,64> seen_small{};
    std::unordered_set<std::uint64_t> seen_large;
    if(n>64)seen_large.reserve(n*2);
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
        if(n<=64) {
            for(std::size_t k=0;k<i;++k)if(seen_small[k]==r.id)return false;
            seen_small[i]=r.id;
        } else {
            if(!seen_large.insert(r.id).second)return false;
        }
        if(angular) {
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
        const Record* old=find_old(r.id);
        if(!old) {r.first_origin=r.origin;r.first_offset=r.offset;r.new_entity=true;}
        if(old && old->revision==r.revision) {
            r.first_origin=old->first_origin;r.first_offset=old->first_offset;r.new_entity=old->new_entity;
            if(old->count!=r.count)return false;
            if(old->ready) {
                if(old->origin==r.origin &&
                   same_bits(old->offset,r.offset) &&
                   old->pivot==r.pivot &&
                   same_bits(old->angle,r.angle)) {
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
    records_=std::move(next);refresh_needed_=false;
    last_list_payload_.assign(response.data(),response.size());
    return true;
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
    const std::size_t page_cap=(mode_==EntityProtocolMode::v12_rigid6d)?std::size_t(2048):std::size_t(128);
    return "ENTITY_PAGE "+std::to_string(download_->id)+" "+std::to_string(download_->revision)+" "+std::to_string(download_->cells.size())+" "+std::to_string(page_cap);
}
bool EntityStream::apply_page(std::string_view response) {
    if(!download_ || !download_->outstanding || response.size()>4194304)return false;
    if(download_->cancelled) {download_.reset();return true;}
    if(response=="ERR stale" || response=="ERR entity") {download_.reset();refresh_needed_=true;last_list_payload_.clear();return true;}
    std::string_view rest=response,h[6],extra;
    for(auto& tok:h)if(!next_token(rest,tok))return false;
    std::uint64_t id=0,rev=0;std::size_t start=0,n=0,total=0;
    const std::size_t max_page=(mode_==EntityProtocolMode::v12_rigid6d)?std::size_t(2048):std::size_t(128);
    if(h[0]!="OK" || !integer(h[1],id) || !integer(h[2],rev) || !integer(h[3],start) ||
       !integer(h[4],n) || !integer(h[5],total) || id!=download_->id || rev!=download_->revision ||
       start!=download_->cells.size() || total!=download_->total || !n || n>max_page || n>total-start)return false;
    std::vector<BodyCell> page;page.reserve(n);
    for(std::size_t i=0;i<n;++i) {
        std::string_view ct[4];
        for(auto& tok:ct)if(!next_token(rest,tok))return false;
        BodyCell cell{};int material=0;
        if(!integer(ct[0],cell.position.x) || !integer(ct[1],cell.position.y) || !integer(ct[2],cell.position.z) ||
           !integer(ct[3],material) || material<=air || material>runtime_max_material() || material==water ||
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
        if(mode_==EntityProtocolMode::v12_rigid6d) {
            if(!it->pose6d)return false;
            auto object=EntityReplica::create_6d(id,rev,*it->pose6d,all);
            if(!object)return false;
            it->ready=std::make_shared<const EntityReplica>(std::move(*object));
            it->fallback_ready.reset();
            download_.reset();
        } else {
            auto object=EntityReplica::create(id,rev,it->origin,it->offset,all);
            if(!object || (it->pivot && !object->set_rotation(it->pivot,it->angle)))return false;
            if(it->new_entity)(void)object->set_initial_pose(it->first_origin,it->first_offset);
            it->ready=std::make_shared<const EntityReplica>(std::move(*object));
            download_.reset();
        }
    } else {
        download_->cells.insert(download_->cells.end(),page.begin(),page.end());
        download_->outstanding=false;
    }
    return true;
}
bool EntityStream::complete() const noexcept {
    if(refresh_needed_ || download_)return false;
    return std::all_of(records_.begin(),records_.end(),[](const auto& r){return bool(r.ready);});
}
std::vector<std::shared_ptr<const EntityReplica>> EntityStream::snapshot() const {
    std::vector<std::shared_ptr<const EntityReplica>> result;result.reserve(records_.size());
    for(const auto& r:records_) {
        if(r.ready)result.push_back(r.ready);
        else if(r.fallback_ready)result.push_back(r.fallback_ready);
    }
    return result;
}
}
