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
std::uint64_t read(const std::vector<std::uint8_t>& data,std::size_t& at,int n) {
    if(at>data.size() || std::size_t(n)>data.size()-at)throw std::runtime_error("Truncated body snapshot");
    std::uint64_t x=0;for(int i=0;i<n;++i)x=(x<<8)|data[at++];return x;
}
std::uint32_t sum(const std::vector<std::uint8_t>& data,std::size_t size) {std::uint32_t h=2166136261u;for(std::size_t i=0;i<size;++i)h=(h^data[i])*16777619u;return h;}
bool less(Vec3 a,Vec3 b) {if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;}
}
std::vector<std::uint8_t> encode_bodies(const std::vector<StoredBody>& bodies) {
    if(bodies.size()>max_stored_bodies)throw std::runtime_error("Too many voxel bodies");
    std::vector<const StoredBody*> order;order.reserve(bodies.size());std::size_t total=0;
    for(const auto& item:bodies) {total+=item.body.cells().size();if(item.id==0 || total>max_stored_body_voxels)throw std::runtime_error("Invalid body snapshot size or ID");order.push_back(&item);}
    std::sort(order.begin(),order.end(),[](auto a,auto b){return a->id<b->id;});
    const bool angular=std::any_of(order.begin(),order.end(),[](const StoredBody* b){return bool(b->rotation);});
    std::vector<std::uint8_t> out;out.reserve(5+4+bodies.size()*(angular?88:52)+total*25+4);
    for(char c:std::string(angular?"VGO02":"VGO01"))out.push_back(static_cast<std::uint8_t>(c));
    put(out,bodies.size(),4);
    std::uint64_t previous=0;
    for(const auto* item:order) {
        if(item->id==previous)throw std::runtime_error("Duplicate body ID");
        previous=item->id;
        auto origin=item->body.origin();put(out,item->id,8);put(out,std::bit_cast<std::uint64_t>(origin.x),8);put(out,std::bit_cast<std::uint64_t>(origin.y),8);put(out,std::bit_cast<std::uint64_t>(origin.z),8);
        put(out,std::bit_cast<std::uint64_t>(item->body.offset_y()),8);put(out,std::bit_cast<std::uint64_t>(item->body.velocity_y()),8);put(out,item->body.cells().size(),4);
        if(angular) {
            put(out,item->rotation?1:0,1);
            if(item->rotation) {
                const auto& rotation=*item->rotation;const auto& b=rotation.body();
                if(!(b.origin()==origin) || b.offset_y()!=item->body.offset_y() || b.velocity_y()!=item->body.velocity_y() || b.cells()!=item->body.cells())
                    throw std::runtime_error("Rotation geometry mismatch");
                auto pivot=rotation.pivot();put(out,pivot.axis,1);put(out,pivot.sign>0?1:255,1);
                put(out,std::bit_cast<std::uint64_t>(pivot.pivot.x),8);put(out,std::bit_cast<std::uint64_t>(pivot.pivot.y),8);put(out,std::bit_cast<std::uint64_t>(pivot.pivot.z),8);
                put(out,std::bit_cast<std::uint64_t>(rotation.angle()),8);put(out,rotation.stopped()?1:0,1);
            }
        }
        std::vector<BodyCell> cells;cells.reserve(item->body.cells().size());for(auto [p,v]:item->body.cells())cells.push_back({p,v});
        std::sort(cells.begin(),cells.end(),[](const BodyCell& a,const BodyCell& b){return less(a.position,b.position);});
        for(auto cell:cells) {put(out,std::bit_cast<std::uint64_t>(cell.position.x),8);put(out,std::bit_cast<std::uint64_t>(cell.position.y),8);put(out,std::bit_cast<std::uint64_t>(cell.position.z),8);out.push_back(cell.material);}
    }
    put(out,sum(out,out.size()),4);return out;
}
std::vector<StoredBody> decode_bodies(const std::vector<std::uint8_t>& data) {
    if(data.size()<13 || data.size()>max_body_snapshot_bytes)throw std::runtime_error("Invalid body snapshot header or size");
    const auto header=std::string(data.begin(),data.begin()+5);const bool angular=header=="VGO02";
    if(!angular && header!="VGO01")throw std::runtime_error("Invalid body snapshot header or size");
    std::size_t end=data.size()-4;std::size_t sum_at=end;auto stored=read(data,sum_at,4);
    if(stored!=sum(data,end))throw std::runtime_error("Body snapshot checksum mismatch");
    std::size_t at=5;auto count=read(data,at,4);if(count>max_stored_bodies)throw std::runtime_error("Too many voxel bodies");
    std::vector<StoredBody> result;result.reserve(static_cast<std::size_t>(count));std::unordered_set<std::uint64_t> ids;std::size_t total=0;
    for(std::size_t i=0;i<count;++i) {
        auto id=read(data,at,8);
        Vec3 origin{std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8))};
        double offset=std::bit_cast<double>(read(data,at,8)),velocity=std::bit_cast<double>(read(data,at,8));auto n=read(data,at,4);
        if(id==0 || !ids.insert(id).second || n==0 || n>VoxelBody::max_voxels || n>max_stored_body_voxels-total)throw std::runtime_error("Invalid voxel body count or ID");
        std::optional<RotationPivot> pivot;double angle=0;bool stopped=false;
        if(angular) {
            auto flag=read(data,at,1);if(flag>1)throw std::runtime_error("Invalid rotation flag");
            if(flag) {
                auto axis=read(data,at,1),sign=read(data,at,1);
                if((axis!=0 && axis!=2) || (sign!=1 && sign!=255))throw std::runtime_error("Invalid rotation axis");
                Vec3 point{std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8))};
                angle=std::bit_cast<double>(read(data,at,8));auto value=read(data,at,1);
                if(value>1)throw std::runtime_error("Invalid rotation status");
                stopped=value!=0;pivot=RotationPivot{static_cast<int>(axis),sign==1?1:-1,point};
            }
        }
        if(at>end || n>(end-at)/25)throw std::runtime_error("Invalid voxel body count");
        total+=static_cast<std::size_t>(n);std::vector<BodyCell> cells;cells.reserve(static_cast<std::size_t>(n));
        for(std::size_t j=0;j<n;++j) {
            Vec3 p{std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8)),std::bit_cast<std::int64_t>(read(data,at,8))};
            auto material=static_cast<Voxel>(read(data,at,1));cells.push_back({p,material});
        }
        auto body=VoxelBody::restore(origin,cells,offset,velocity);if(!body)throw std::runtime_error("Invalid voxel body geometry or motion");
        std::optional<RotationMotion> rotation;
        if(pivot) {
            rotation=RotationMotion::restore(*body,*pivot,angle,stopped,[](Vec3){return false;},250000);
            if(!rotation)throw std::runtime_error("Invalid rotated body state");
        }
        result.push_back({id,std::move(*body),std::move(rotation)});
    }
    if(at!=end)throw std::runtime_error("Trailing body snapshot data");
    return result;
}
}
