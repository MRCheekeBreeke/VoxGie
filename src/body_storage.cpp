#include "voxgie/body_storage.hpp"
#include <algorithm>
#include <bit>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_set>
namespace voxgie {
namespace {
static_assert(sizeof(double)==8 && std::numeric_limits<double>::is_iec559);
void put(std::vector<std::uint8_t>& out,std::uint64_t x,int n) {for(int i=n-1;i>=0;--i)out.push_back(static_cast<std::uint8_t>(x>>(8*i)));}
void put_f64(std::vector<std::uint8_t>& out,double v) {put(out,std::bit_cast<std::uint64_t>(v),8);}
std::uint64_t read(const std::vector<std::uint8_t>& data,std::size_t& at,int n) {
    if(at>data.size() || std::size_t(n)>data.size()-at)throw std::runtime_error("Truncated body snapshot");
    std::uint64_t x=0;for(int i=0;i<n;++i)x=(x<<8)|data[at++];return x;
}
double read_f64(const std::vector<std::uint8_t>& data,std::size_t& at) {
    return std::bit_cast<double>(read(data,at,8));
}
std::uint32_t sum(const std::vector<std::uint8_t>& data,std::size_t size) {std::uint32_t h=2166136261u;for(std::size_t i=0;i<size;++i)h=(h^data[i])*16777619u;return h;}
bool less(Vec3 a,Vec3 b) {if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;}
}
std::vector<std::uint8_t> encode_bodies(const std::vector<StoredBody>& bodies) {
    if(bodies.size()>max_stored_bodies)throw std::runtime_error("Too many voxel bodies");
    std::vector<const StoredBody*> order;order.reserve(bodies.size());std::size_t total=0,total_bonds=0;
    for(const auto& item:bodies) {
        total+=item.body.cells().size();total_bonds+=item.body.broken_bonds().size();
        if(total_bonds>max_stored_body_bonds)throw std::runtime_error("Too many broken body bonds");
        if(item.id==0 || total>max_stored_body_voxels)throw std::runtime_error("Invalid body snapshot size or ID");
        if(item.rotation && item.rigid6d)throw std::runtime_error("Mutually exclusive body rotation modes");
        if(item.rigid6d && !item.rigid6d->valid())throw std::runtime_error("Invalid 6-DOF rigid body state");
        order.push_back(&item);
    }
    std::sort(order.begin(),order.end(),[](auto a,auto b){return a->id<b->id;});
    bool has_wide_mat=false;
    for(const auto* b:order) {
        for(const auto& [pos,mat]:b->body.cells()) {
            (void)pos;
            if(mat>255u) { has_wide_mat=true; break; }
        }
        if(has_wide_mat) break;
    }
    const bool has_body_damage=total_bonds!=0;
    has_wide_mat |= has_body_damage;
    const bool has_rigid6d=has_wide_mat || std::any_of(order.begin(),order.end(),[](const StoredBody* b){return bool(b->rigid6d);});
    const bool angular=!has_rigid6d && std::any_of(order.begin(),order.end(),[](const StoredBody* b){return bool(b->rotation);});
    std::vector<std::uint8_t> out;
    out.reserve(5+4+bodies.size()*(has_rigid6d?196:(angular?88:52))+total*(has_wide_mat?26:25)+total_bonds*25+4);
    const char* magic=has_body_damage?"VGO05":has_wide_mat?"VGO04":(has_rigid6d?"VGO03":(angular?"VGO02":"VGO01"));
    for(int k=0;k<5;++k)out.push_back(static_cast<std::uint8_t>(magic[k]));
    put(out,bodies.size(),4);
    std::uint64_t previous=0;
    for(const auto* item:order) {
        if(item->id==previous)throw std::runtime_error("Duplicate body ID");
        previous=item->id;
        auto origin=item->body.origin();
        put(out,item->id,8);
        put(out,std::bit_cast<std::uint64_t>(origin.x),8);
        put(out,std::bit_cast<std::uint64_t>(origin.y),8);
        put(out,std::bit_cast<std::uint64_t>(origin.z),8);
        put_f64(out,item->body.offset_y());
        put_f64(out,item->body.velocity_y());
        put(out,item->body.cells().size(),4);
        if(has_rigid6d) {
            const std::uint8_t mode=item->rigid6d?2u:(item->rotation?1u:0u);
            put(out,mode,1);
            if(mode==1u) {
                const auto& rotation=*item->rotation;const auto& b=rotation.body();
                if(!(b.origin()==origin) || b.offset_y()!=item->body.offset_y() || b.velocity_y()!=item->body.velocity_y() || b.cells()!=item->body.cells() || b.broken_bonds()!=item->body.broken_bonds())
                    throw std::runtime_error("Rotation geometry mismatch");
                auto pivot=rotation.pivot();put(out,pivot.axis,1);put(out,pivot.sign>0?1:255,1);
                put(out,std::bit_cast<std::uint64_t>(pivot.pivot.x),8);put(out,std::bit_cast<std::uint64_t>(pivot.pivot.y),8);put(out,std::bit_cast<std::uint64_t>(pivot.pivot.z),8);
                put_f64(out,rotation.angle());put(out,rotation.stopped()?1:0,1);
            } else if(mode==2u) {
                const auto& st=*item->rigid6d;
                const Quatd q=st.orient.normalized();
                put_f64(out,st.com_pos.x);put_f64(out,st.com_pos.y);put_f64(out,st.com_pos.z);
                put_f64(out,st.local_com.x);put_f64(out,st.local_com.y);put_f64(out,st.local_com.z);
                put_f64(out,q.w);put_f64(out,q.x);put_f64(out,q.y);put_f64(out,q.z);
                put_f64(out,st.lin_vel.x);put_f64(out,st.lin_vel.y);put_f64(out,st.lin_vel.z);
                put_f64(out,st.ang_vel.x);put_f64(out,st.ang_vel.y);put_f64(out,st.ang_vel.z);
                put_f64(out,st.sleep_time);
                put(out,st.sleeping?1:0,1);
            }
        } else if(angular) {
            put(out,item->rotation?1:0,1);
            if(item->rotation) {
                const auto& rotation=*item->rotation;const auto& b=rotation.body();
                if(!(b.origin()==origin) || b.offset_y()!=item->body.offset_y() || b.velocity_y()!=item->body.velocity_y() || b.cells()!=item->body.cells() || b.broken_bonds()!=item->body.broken_bonds())
                    throw std::runtime_error("Rotation geometry mismatch");
                auto pivot=rotation.pivot();put(out,pivot.axis,1);put(out,pivot.sign>0?1:255,1);
                put(out,std::bit_cast<std::uint64_t>(pivot.pivot.x),8);put(out,std::bit_cast<std::uint64_t>(pivot.pivot.y),8);put(out,std::bit_cast<std::uint64_t>(pivot.pivot.z),8);
                put_f64(out,rotation.angle());put(out,rotation.stopped()?1:0,1);
            }
        }
        std::vector<BodyCell> cells;cells.reserve(item->body.cells().size());for(auto [p,v]:item->body.cells())cells.push_back({p,v});
        std::sort(cells.begin(),cells.end(),[](const BodyCell& a,const BodyCell& b){return less(a.position,b.position);});
        for(auto cell:cells) {
            put(out,std::bit_cast<std::uint64_t>(cell.position.x),8);
            put(out,std::bit_cast<std::uint64_t>(cell.position.y),8);
            put(out,std::bit_cast<std::uint64_t>(cell.position.z),8);
            if(has_wide_mat) put(out,cell.material,2);
            else out.push_back(static_cast<std::uint8_t>(cell.material));
        }
        if(has_body_damage) {
            std::vector<VoxelBond> bonds(item->body.broken_bonds().begin(),item->body.broken_bonds().end());
            std::sort(bonds.begin(),bonds.end(),[](const VoxelBond& a,const VoxelBond& b){
                if(a.first==b.first)return a.axis<b.axis;
                return less(a.first,b.first);
            });
            put(out,bonds.size(),4);
            for(const auto bond:bonds) {
                put(out,std::bit_cast<std::uint64_t>(bond.first.x),8);
                put(out,std::bit_cast<std::uint64_t>(bond.first.y),8);
                put(out,std::bit_cast<std::uint64_t>(bond.first.z),8);
                put(out,bond.axis,1);
            }
        }
    }
    put(out,sum(out,out.size()),4);return out;
}
std::vector<StoredBody> decode_bodies(const std::vector<std::uint8_t>& data) {
    if(data.size()<13 || data.size()>max_body_snapshot_bytes)throw std::runtime_error("Invalid body snapshot header or size");
    const auto header=std::string(data.begin(),data.begin()+5);
    const bool angular=(header=="VGO02");
    const bool v5=(header=="VGO05");
    const bool v4=(header=="VGO04") || v5;
    const bool v3=(header=="VGO03") || v4;
    if(!v3 && !angular && header!="VGO01")throw std::runtime_error("Invalid body snapshot header or size");
    std::size_t end=data.size()-4;std::size_t sum_at=end;auto stored=read(data,sum_at,4);
    if(stored!=sum(data,end))throw std::runtime_error("Body snapshot checksum mismatch");
    std::size_t at=5;auto count=read(data,at,4);if(count>max_stored_bodies)throw std::runtime_error("Too many voxel bodies");
    std::vector<StoredBody> result;result.reserve(static_cast<std::size_t>(count));std::unordered_set<std::uint64_t> ids;std::size_t total=0,total_bonds=0;
    for(std::size_t i=0;i<count;++i) {
        auto id=read(data,at,8);
        Vec3 origin{std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8))};
        double offset=read_f64(data,at),velocity=read_f64(data,at);auto n=read(data,at,4);
        if(id==0 || !ids.insert(id).second || n==0 || n>VoxelBody::max_voxels || n>max_stored_body_voxels-total)throw std::runtime_error("Invalid voxel body count or ID");
        std::optional<RotationPivot> pivot;double angle=0;bool stopped=false;
        std::optional<RigidState6D> r6d;
        if(v3) {
            auto mode=read(data,at,1);if(mode>2)throw std::runtime_error("Invalid VGO03 motion mode");
            if(mode==1) {
                auto axis=read(data,at,1),sign=read(data,at,1);
                if((axis!=0 && axis!=2) || (sign!=1 && sign!=255))throw std::runtime_error("Invalid rotation axis");
                Vec3 point{std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8))};
                angle=read_f64(data,at);auto value=read(data,at,1);
                if(value>1)throw std::runtime_error("Invalid rotation status");
                stopped=value!=0;pivot=RotationPivot{static_cast<int>(axis),sign==1?1:-1,point};
            } else if(mode==2) {
                RigidState6D st{};
                st.com_pos={read_f64(data,at),read_f64(data,at),read_f64(data,at)};
                st.local_com={read_f64(data,at),read_f64(data,at),read_f64(data,at)};
                st.orient={read_f64(data,at),read_f64(data,at),read_f64(data,at),read_f64(data,at)};
                st.lin_vel={read_f64(data,at),read_f64(data,at),read_f64(data,at)};
                st.ang_vel={read_f64(data,at),read_f64(data,at),read_f64(data,at)};
                st.sleep_time=read_f64(data,at);
                auto sl=read(data,at,1);if(sl>1)throw std::runtime_error("Invalid sleep status");
                st.sleeping=(sl!=0);
                if(!st.valid())throw std::runtime_error("Invalid saved 6-DOF state");
                st.orient=st.orient.normalized();
                r6d=st;
            }
        } else if(angular) {
            auto flag=read(data,at,1);if(flag>1)throw std::runtime_error("Invalid rotation flag");
            if(flag) {
                auto axis=read(data,at,1),sign=read(data,at,1);
                if((axis!=0 && axis!=2) || (sign!=1 && sign!=255))throw std::runtime_error("Invalid rotation axis");
                Vec3 point{std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8))};
                angle=read_f64(data,at);auto value=read(data,at,1);
                if(value>1)throw std::runtime_error("Invalid rotation status");
                stopped=value!=0;pivot=RotationPivot{static_cast<int>(axis),sign==1?1:-1,point};
            }
        }
        const std::size_t cell_stride=v4?26u:25u;
        if(at>end || n>(end-at)/cell_stride)throw std::runtime_error("Invalid voxel body count");
        total+=static_cast<std::size_t>(n);std::vector<BodyCell> cells;cells.reserve(static_cast<std::size_t>(n));
        for(std::size_t j=0;j<n;++j) {
            Vec3 p{std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8))};
            auto material=static_cast<Voxel>(read(data,at,v4?2:1));cells.push_back({p,material});
        }
        auto body=VoxelBody::restore(origin,cells,offset,velocity);if(!body)throw std::runtime_error("Invalid voxel body geometry or motion");
        if(v5) {
            const auto nb=read(data,at,4);
            if(nb>max_stored_body_bonds-total_bonds || at>end || nb>(end-at)/25)throw std::runtime_error("Invalid body bond count");
            total_bonds+=static_cast<std::size_t>(nb);
            std::vector<VoxelBond> bonds;bonds.reserve(static_cast<std::size_t>(nb));
            for(std::size_t j=0;j<nb;++j) {
                Vec3 p{std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8))};
                const auto axis=read(data,at,1);if(axis>2)throw std::runtime_error("Invalid body bond axis");
                bonds.push_back({p,static_cast<std::uint8_t>(axis)});
            }
            body=body->with_broken_bonds(bonds);
            if(!body)throw std::runtime_error("Invalid or disconnected body bonds");
        }
        std::optional<RotationMotion> rotation;
        if(pivot) {
            rotation=RotationMotion::restore(*body,*pivot,angle,stopped,[](Vec3){return false;},250000);
            if(!rotation)throw std::runtime_error("Invalid rotated body state");
        }
        result.push_back({id,std::move(*body),std::move(rotation),std::move(r6d)});
    }
    if(at!=end)throw std::runtime_error("Trailing body snapshot data");
    return result;
}
}
