#include "voxgie/world.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <vector>

namespace voxgie {
namespace {
std::uint64_t mix(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}
std::int64_t floor_div(std::int64_t n, std::int64_t d) noexcept {
    const auto q = n / d, r = n % d;
    return q - (r < 0 ? 1 : 0);
}
int height(std::int64_t x, std::int64_t z) noexcept {
    // Smooth, deterministic integer interpolation between terrain control points.
    constexpr std::int64_t scale = 32;
    const auto gx = floor_div(x, scale), gz = floor_div(z, scale);
    const auto fx = x - gx * scale, fz = z - gz * scale;
    auto sample = [](std::int64_t a, std::int64_t b) -> std::int64_t {
        return static_cast<int>(mix(static_cast<std::uint64_t>(a) ^ mix(static_cast<std::uint64_t>(b))) % 33) - 16;
    };
    auto a = sample(gx, gz) * (scale - fx) + sample(gx + 1, gz) * fx;
    auto b = sample(gx, gz + 1) * (scale - fx) + sample(gx + 1, gz + 1) * fx;
    return static_cast<int>(floor_div(a * (scale - fz) + b * fz, scale * scale));
}
// The landscape uses smooth fields in voxel units (one voxel is ten cm).
double field(std::int64_t x,std::int64_t z,int scale,std::uint64_t seed) noexcept {
    auto gx=floor_div(x,scale),gz=floor_div(z,scale);
    double fx=double(x-gx*scale)/scale, fz=double(z-gz*scale)/scale;
    fx=fx*fx*(3-2*fx); fz=fz*fz*(3-2*fz);
    auto sample=[&](std::int64_t a,std::int64_t b) { return double(mix(std::uint64_t(a)^mix(std::uint64_t(b)+seed))%20001)/10000.0-1.0; };
    auto a=sample(gx,gz)*(1-fx)+sample(gx+1,gz)*fx;
    auto b=sample(gx,gz+1)*(1-fx)+sample(gx+1,gz+1)*fx;
    return a*(1-fz)+b*fz;
}
int natural_height(std::int64_t x,std::int64_t z) noexcept {
    return int(std::floor(field(x,z,280,11)*24 + field(x,z,90,27)*8 + field(x,z,32,52)*2));
}
Voxel ground(std::int64_t y,int h) noexcept {
    if(y>h) return air;
    auto depth=h-y;
    if(h<-13) return depth<5 ? sand : depth<10 ? gravel : stone;
    if(depth==0) return h>22 ? gravel : grass;
    if(depth<=15) return dirt;
    return stone;
}
struct Segment { double ax,ay,az,bx,by,bz,r0,r1; };
struct Leaf { double x,y,z,rx,ry,rz; };
struct Tree { std::vector<Segment> segments; std::vector<Leaf> leaves; };
Tree tree_at(std::int64_t gx,std::int64_t gz) {
    Tree t;
    auto seed=mix(std::uint64_t(gx)^mix(std::uint64_t(gz)+781));
    auto random=[&] {seed=mix(seed); return double(seed%1000000)/1000000.0;};
    double x=double(gx*80)+12+random()*56,z=double(gz*80)+12+random()*56;
    auto ix=std::int64_t(x),iz=std::int64_t(z);
    if((std::abs(x)<105 && std::abs(z)<105) || x<-500 || x>500 || z<-500 || z>500 || random()<0.2) return t;
    double y=natural_height(ix,iz)+1;
    if(y<-11 || y>22) return t;
    double h=48+random()*35, r=2.3+random()*1.6;
    double leanx=(random()-0.5)*6, leanz=(random()-0.5)*6;
    t.segments.push_back({x,y,z,x+leanx,y+h,z+leanz,r,1.15});
    constexpr double tau=6.283185307179586;
    int n=5+int(random()*5);
    for(int i=0;i<n;++i) {
        double fraction=0.43+0.48*random(); double angle=tau*(double(i)/n+random()*0.16);
        double length=10+random()*13, by=y+h*fraction;
        double sx=x+leanx*fraction,sz=z+leanz*fraction;
        double ex=sx+std::cos(angle)*length,ez=sz+std::sin(angle)*length,ey=by+length*(0.25+random()*0.55);
        t.segments.push_back({sx,by,sz,ex,ey,ez,1.7+random()*0.7,0.65});
        // Side twig and irregular clustered foliage at branch ends.
        double a2=angle+(random()-0.5)*1.4;
        double tx=ex+std::cos(a2)*5,tz=ez+std::sin(a2)*5,ty=ey+3+random()*4;
        t.segments.push_back({ex,ey,ez,tx,ty,tz,0.9,0.45});
        t.leaves.push_back({ex,ey+2,ez,6+random()*3,5+random()*3,6+random()*3});
        t.leaves.push_back({tx,ty+1,tz,4+random()*3,4+random()*3,4+random()*3});
    }
    t.leaves.push_back({x+leanx,y+h,z+leanz,8,7,8});
    return t;
}
Voxel tree_sample(const Tree& tree,Vec3 p,bool include_leaves) {
    double x=double(p.x)+0.5,y=double(p.y)+0.5,z=double(p.z)+0.5;
    bool bark=false,wood=false;
    for(const auto& s:tree.segments) {
        // Capsules have a tight AABB; avoid projection and division for distant voxels.
        const double radius=std::max(s.r0,s.r1);
        if(x<std::min(s.ax,s.bx)-radius || x>std::max(s.ax,s.bx)+radius ||
           y<std::min(s.ay,s.by)-radius || y>std::max(s.ay,s.by)+radius ||
           z<std::min(s.az,s.bz)-radius || z>std::max(s.az,s.bz)+radius) continue;
        double dx=s.bx-s.ax,dy=s.by-s.ay,dz=s.bz-s.az;
        double u=std::clamp(((x-s.ax)*dx+(y-s.ay)*dy+(z-s.az)*dz)/(dx*dx+dy*dy+dz*dz),0.0,1.0);
        double vx=x-s.ax-u*dx,vy=y-s.ay-u*dy,vz=z-s.az-u*dz;
        double d2=vx*vx+vy*vy+vz*vz, r=s.r0+(s.r1-s.r0)*u;
        if(d2<=r*r) { bark=true; if(r>1 && d2<(r-1.05)*(r-1.05)) wood=true; }
    }
    if(wood) return oak_wood;
    if(bark) return oak_bark;
    if(!include_leaves) return air;
    for(const auto& l:tree.leaves) {
        if(std::abs(x-l.x)>=l.rx || std::abs(y-l.y)>=l.ry || std::abs(z-l.z)>=l.rz) continue;
        double dx=(x-l.x)/l.rx,dy=(y-l.y)/l.ry,dz=(z-l.z)/l.rz;
        if(dx*dx+dy*dy+dz*dz<1) return oak_leaves;
    }
    return air;
}
std::vector<Tree> nearby_trees(std::int64_t x,std::int64_t z) {
    std::vector<Tree> trees;
    auto gx=floor_div(x,80),gz=floor_div(z,80);
    for(int dz=-1;dz<=1;++dz) for(int dx=-1;dx<=1;++dx) {
        auto t=tree_at(gx+dx,gz+dz); if(!t.segments.empty()) trees.push_back(std::move(t));
    }
    return trees;
}
// Lobed leaves made of actual 10 cm voxels. Each 6x6x6 cell contains at
// most one flat, variably oriented leaf with a five-voxel long axis.
bool leaf_shape(Vec3 p) noexcept {
    constexpr std::int64_t spacing=6;
    auto gx=floor_div(p.x,spacing),gy=floor_div(p.y,spacing),gz=floor_div(p.z,spacing);
    auto hash=mix(std::uint64_t(gx)^mix(std::uint64_t(gy)+81)^mix(std::uint64_t(gz)+741));
    if(hash%9==0) return false;
    int coords[]={int(p.x-gx*spacing),int(p.y-gy*spacing),int(p.z-gz*spacing)};
    int plane=int((hash>>8)%3), a=(plane+1)%3,b=(plane+2)%3;
    if((hash>>12)&1) std::swap(a,b);
    int normal=2+int((hash>>13)&1), centre_a=2+int((hash>>14)&1),centre_b=2+int((hash>>15)&1);
    int length=std::abs(coords[a]-centre_a),width=std::abs(coords[b]-centre_b);
    return coords[plane]==normal && length<=2 && width<=(length==2 ? 0 : 1);
}
Voxel natural_voxel(Vec3 p,const std::vector<Tree>& trees,int h,TerrainVersion version) {
    auto v=ground(p.y,h); if(v!=air) return v;
    Voxel result=air;
    const bool include_leaves=version==TerrainVersion::natural || leaf_shape(p);
    for(const auto& t:trees) {
        // Tree fits within 42 blocks of its trunk.
        if(std::abs(double(p.x)-t.segments[0].ax)>42 || std::abs(double(p.z)-t.segments[0].az)>42 || double(p.y)>t.segments[0].by+20 || double(p.y)<t.segments[0].ay-2) continue;
        auto v2=tree_sample(t,p,include_leaves); if(v2==oak_wood || v2==oak_bark) return v2;
        if(v2==oak_leaves) result=v2;
    }
    return result;
}

}
std::size_t Vec3Hash::operator()(const Vec3& p) const noexcept {
    return static_cast<std::size_t>(mix(static_cast<std::uint64_t>(p.x)) ^ mix(static_cast<std::uint64_t>(p.y) + 1) ^ mix(static_cast<std::uint64_t>(p.z) + 2));
}
Address address_of(Vec3 p) noexcept {
    Vec3 c{floor_div(p.x, chunk_edge), floor_div(p.y, chunk_edge), floor_div(p.z, chunk_edge)};
    return {c, static_cast<int>(p.x - c.x * chunk_edge), static_cast<int>(p.y - c.y * chunk_edge), static_cast<int>(p.z - c.z * chunk_edge)};
}
bool valid_voxel_position(Vec3 p) noexcept {
    auto ok = [](std::int64_t n) { return n >= -coordinate_limit && n < coordinate_limit; };
    return ok(p.x) && p.y >= -vertical_coordinate_limit && p.y < vertical_coordinate_limit && ok(p.z);
}
bool valid_chunk_position(Vec3 p) noexcept {
    // Only complete chunks inside the supported voxel domain are exposed.
    constexpr auto lo = -(coordinate_limit / chunk_edge);
    constexpr auto hi = coordinate_limit / chunk_edge - 1;
    return p.x >= lo && p.x <= hi && p.y >= -vertical_chunk_limit && p.y < vertical_chunk_limit && p.z >= lo && p.z <= hi;
}
std::size_t index(int x, int y, int z) noexcept {
    assert(x >= 0 && x < chunk_edge && y >= 0 && y < chunk_edge && z >= 0 && z < chunk_edge);
    return static_cast<std::size_t>(x + chunk_edge * (z + chunk_edge * y));
}
Voxel generated_voxel(Vec3 p) noexcept {
    // Terrain heights lie within [-16, 16]; skip hashing above and below its surface band.
    if (p.y > 16) return air;
    if (p.y < -31) return stone;
    const auto h = height(p.x, p.z);
    if (p.y > h) return air;
    if (p.y == h) return grass;
    if (p.y >= h - 15) return dirt;
    return stone;
}
Chunk World::generate_chunk(Vec3 c) const {
    Chunk out{};
    const auto base_y = c.y * chunk_edge;
    if(terrain_!=TerrainVersion::legacy) {
        if(base_y>160) { out.fill(air); return out; }
        if(base_y+chunk_edge-1 < -64) { out.fill(stone); return out; }
        auto trees=nearby_trees(c.x*chunk_edge+8,c.z*chunk_edge+8);
        for(int z=0;z<chunk_edge;++z) for(int x=0;x<chunk_edge;++x) {
            auto wx=c.x*chunk_edge+x,wz=c.z*chunk_edge+z; int h=natural_height(wx,wz);
            for(int y=0;y<chunk_edge;++y) out[index(x,y,z)]=natural_voxel({wx,base_y+y,wz},trees,h,terrain_);
        }
        return out;
    }
    if (base_y > 16) { out.fill(air); return out; }
    if (base_y + chunk_edge - 1 < -31) { out.fill(stone); return out; }
    // Height depends only on X/Z: compute it once per column, not once per voxel.
    for (int z=0; z<chunk_edge; ++z) for (int x=0; x<chunk_edge; ++x) {
        const auto h = height(c.x * chunk_edge + x, c.z * chunk_edge + z);
        for (int y=0; y<chunk_edge; ++y) {
            const auto wy=base_y+y;
            out[index(x,y,z)] = wy>h ? air : wy==h ? grass : wy>=h-15 ? dirt : stone;
        }
    }
    return out;
}
Voxel World::get(Vec3 p) const {
    auto a = address_of(p);
    auto it = chunks_.find(a.chunk);
    if(it!=chunks_.end()) return it->second[index(a.x,a.y,a.z)];
    if(terrain_==TerrainVersion::legacy) return generated_voxel(p);
    if(p.y>160) return air;
    if(p.y<-64) return stone;
    return natural_voxel(p,nearby_trees(p.x,p.z),natural_height(p.x,p.z),terrain_);
}
bool World::set(Vec3 p, Voxel value) {
    if (!valid_voxel_position(p) || value > max_material) return false;
    auto a = address_of(p);
    auto it = chunks_.find(a.chunk);
    if (it != chunks_.end() && it->second[index(a.x,a.y,a.z)] == value) return true;
    if (it == chunks_.end()) {
        if (get(p) == value) return true;
        if (chunks_.size() >= max_modified_chunks_) return false;
        it = chunks_.emplace(a.chunk, generate_chunk(a.chunk)).first;
    }
    it->second[index(a.x,a.y,a.z)] = value;
    ++revisions_[a.chunk]; record_change(a.chunk);
    return true;
}
bool World::load_chunk(Vec3 c, const Chunk& data) {
    if (!valid_chunk_position(c) || !can_modify(c) ||
        std::any_of(data.begin(), data.end(), [](Voxel v) { return v > max_material; })) return false;
    chunks_[c] = data;
    ++revisions_[c]; record_change(c);
    return true;
}
void World::record_change(Vec3 c) {
    changes_.push_back({++sequence_,c});
    if (changes_.size()>change_history_limit) changes_.pop_front();
}
bool World::changes_since(std::uint64_t since, std::vector<Vec3>& out) const {
    if (since>sequence_ || (!changes_.empty() && since<changes_.front().sequence-1)) return false;
    for (const auto& change:changes_) if (change.sequence>since) out.push_back(change.chunk);
    return true;
}
std::uint64_t World::revision(Vec3 c) const noexcept {
    auto it=revisions_.find(c); return it==revisions_.end() ? 0 : it->second;
}
Chunk World::chunk(Vec3 c) const {
    auto it = chunks_.find(c);
    return it == chunks_.end() ? generate_chunk(c) : it->second;
}
}
