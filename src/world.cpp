#include "voxgie/world.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <vector>
#include <memory>
#include <mutex>
#include <unordered_set>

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
// Lobed leaves made of actual 10 cm voxels. Each 5x5x5 cell contains at
// most one flat, variably oriented leaf with a five-voxel long axis.
bool leaf_shape(Vec3 p) noexcept {
    constexpr std::int64_t spacing=5;
    auto gx=floor_div(p.x,spacing),gy=floor_div(p.y,spacing),gz=floor_div(p.z,spacing);
    auto hash=mix(std::uint64_t(gx)^mix(std::uint64_t(gy)+81)^mix(std::uint64_t(gz)+741));
    if(hash%9==0) return false;
    int coords[]={int(p.x-gx*spacing),int(p.y-gy*spacing),int(p.z-gz*spacing)};
    int plane=int((hash>>8)%3), a=(plane+1)%3,b=(plane+2)%3;
    if((hash>>12)&1) std::swap(a,b);
    int normal=1+int((hash>>13)%3), centre_a=2,centre_b=2;
    int length=std::abs(coords[a]-centre_a),width=std::abs(coords[b]-centre_b);
    return coords[plane]==normal && length<=2 && width<=(length==2 ? 0 : 1);
}
std::shared_ptr<const OrganicTree> cached_organic(std::int64_t x,std::int64_t z,bool expanded,bool fuller,bool biome) {
    struct Shard {
        std::mutex mutex;
        std::unordered_map<Vec3,std::shared_ptr<const OrganicTree>,Vec3Hash> cache;
        std::deque<Vec3> insertion_order;
    };
    static constexpr std::size_t shard_count=16, shard_limit=32;
    static std::array<Shard,shard_count> shards;
    // Bound retained geometry across shards even when LOD workers inspect many
    // grid cells concurrently. Active shared_ptrs remain valid on eviction.
    Vec3 key{x,biome ? 3 : fuller ? 2 : expanded ? 1 : 0,z};
    auto& s=shards[Vec3Hash{}(key)%shard_count];
    std::lock_guard lock(s.mutex);
    auto it=s.cache.find(key); if(it!=s.cache.end()) return it->second;
    auto result=std::make_shared<const OrganicTree>(biome ? generate_biome_tree(x,z) : generate_organic_tree(x,z,expanded,fuller));
    if(s.cache.size()>=shard_limit) {s.cache.erase(s.insertion_order.front());s.insertion_order.pop_front();}
    s.cache.emplace(key,result);s.insertion_order.push_back(key);return result;
}
std::vector<std::shared_ptr<const OrganicTree>> organic_near(std::int64_t x,std::int64_t z,bool expanded,bool fuller,bool biome) {
    std::vector<std::shared_ptr<const OrganicTree>> trees;
    auto gx=floor_div(x,80),gz=floor_div(z,80);
    for(int dz=-1;dz<=1;++dz) for(int dx=-1;dx<=1;++dx) {
        auto tx=gx+dx,tz=gz+dz;
        // Reject distant trunk cells before generating their expensive geometry.
        // A tree extends under 48 voxels from its trunk; 56 includes the
        // eight-voxel half-chunk margin when x/z are a chunk centre.
        auto seed=mix(std::uint64_t(tx)^mix(std::uint64_t(tz)+781));
        seed=mix(seed);double px=double(tx*80)+12+double(seed%1000000)/1000000.0*56;
        seed=mix(seed);double pz=double(tz*80)+12+double(seed%1000000)/1000000.0*56;
        if(std::abs(double(x)-px)>56 || std::abs(double(z)-pz)>56) continue;
        auto tree=cached_organic(tx,tz,expanded,fuller,biome); if(!tree->blocks.empty()) trees.push_back(std::move(tree));
    }
    return trees;
}
Voxel overlay_tree(Voxel base,Voxel tree) {
    if(base==air || base==oak_leaves || base==spruce_leaves || base==pine_leaves || base==birch_leaves || base==maple_leaves) return tree;
    if((base==oak_bark && tree==oak_wood) || (base==spruce_bark && tree==spruce_wood) || (base==pine_bark && tree==pine_wood) || (base==birch_bark && tree==birch_wood) || (base==maple_bark && tree==maple_wood)) return tree;
    return base;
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
Biome biome_at(std::int64_t x,std::int64_t z) noexcept {
    const auto temperature=field(x,z,2500,811), moisture=field(x,z,1900,1309);
    if(temperature < -.34) return Biome::tundra;
    if(temperature > .28 && moisture < -.10) return Biome::desert;
    if(temperature < -.05) return Biome::taiga;
    if(moisture > .12) return Biome::forest;
    return Biome::temperate;
}
std::array<float,3> biome_grass_tint(TerrainVersion version, std::int64_t x, std::int64_t z) noexcept {
    if(version != TerrainVersion::biomes) return {1.0f, 1.0f, 1.0f};
    const double temperature=field(x,z,2500,811), moisture=field(x,z,1900,1309);
    auto sstep=[](double e0, double e1, double v) noexcept {
        const double t=std::clamp((v-e0)/(e1-e0), 0.0, 1.0);
        return t*t*(3.0-2.0*t);
    };
    auto blend3=[](const std::array<float,3>& a, const std::array<float,3>& b, double w) noexcept {
        const float wf=static_cast<float>(w);
        return std::array<float,3>{
            a[0]+(b[0]-a[0])*wf,
            a[1]+(b[1]-a[1])*wf,
            a[2]+(b[2]-a[2])*wf
        };
    };
    constexpr std::array<float,3> c_temperate{1.06f, 1.08f, 0.88f};
    constexpr std::array<float,3> c_forest   {0.70f, 1.14f, 0.68f};
    constexpr std::array<float,3> c_desert   {1.42f, 1.00f, 0.62f};
    constexpr std::array<float,3> c_taiga    {0.68f, 0.88f, 1.18f};
    constexpr std::array<float,3> c_tundra   {0.96f, 0.86f, 1.12f};

    const double w_forest = sstep(0.075, 0.165, moisture);
    const double w_desert = sstep(0.235, 0.325, temperature) * (1.0 - sstep(-0.145, -0.055, moisture));
    const double w_taiga  = 1.0 - sstep(-0.095, -0.005, temperature);
    const double w_tundra = 1.0 - sstep(-0.385, -0.295, temperature);

    auto c = blend3(c_temperate, c_forest, w_forest);
    c = blend3(c, c_desert, w_desert);
    c = blend3(c, c_taiga, w_taiga);
    c = blend3(c, c_tundra, w_tundra);
    return c;
}
int terrain_ground_height(TerrainVersion version, std::int64_t x, std::int64_t z) noexcept {
    return version==TerrainVersion::legacy ? height(x,z) : natural_height(x,z);
}
Voxel terrain_ground_voxel(TerrainVersion version, Biome biome, int ground_y, std::int64_t y, bool surface_cell) noexcept {
    if(version==TerrainVersion::legacy) {
        if(surface_cell) return grass;
        return ground_y-y<=15 ? dirt : stone;
    }
    const auto depth = surface_cell ? std::int64_t{0} : std::max<std::int64_t>(1, ground_y - y);
    Voxel v = ground(ground_y - depth, ground_y);
    if(version==TerrainVersion::biomes) {
        if(biome==Biome::desert && depth<5) v=sand;
        if(biome==Biome::tundra && surface_cell && ground_y>=-13) v=snow;
    }
    return v;
}
std::shared_ptr<const OrganicTree> cached_world_tree(TerrainVersion version, std::int64_t gx, std::int64_t gz) {
    if(version<TerrainVersion::organic) return {};
    const auto seed_base=mix(std::uint64_t(gx)^mix(std::uint64_t(gz)+781));
    auto s1=mix(seed_base); double xx=double(gx*80)+12+double(s1%1000000)/1000000.0*56;
    auto s2=mix(s1); double zz=double(gz*80)+12+double(s2%1000000)/1000000.0*56;
    auto s3=mix(s2); double r3=double(s3%1000000)/1000000.0;
    const bool expanded=version!=TerrainVersion::organic;
    if((std::abs(xx)<105 && std::abs(zz)<105) || (!expanded && (xx<-470 || xx>470 || zz<-470 || zz>470)) || r3<0.2) return {};
    return cached_organic(gx,gz,expanded,version==TerrainVersion::canopy,version==TerrainVersion::biomes);
}
DistantTreeSummary describe_world_tree(TerrainVersion version, std::int64_t gx, std::int64_t gz) noexcept {
    DistantTreeSummary out{};
    if(version==TerrainVersion::legacy) return out;
    auto seed=mix(std::uint64_t(gx)^mix(std::uint64_t(gz)+781));
    auto rnd=[&] {seed=mix(seed);return double(seed%1000000)/1000000.0;};
    const double xx=double(gx*80)+12+rnd()*56, zz=double(gz*80)+12+rnd()*56;
    if(version==TerrainVersion::natural || version==TerrainVersion::leafy) {
        const auto ix=std::int64_t(xx), iz=std::int64_t(zz);
        if((std::abs(xx)<105 && std::abs(zz)<105) || xx<-500 || xx>500 || zz<-500 || zz>500 || rnd()<0.2) return out;
        const int by=natural_height(ix,iz)+1;
        if(by<-11 || by>22) return out;
        out.valid=true; out.x=ix; out.base_y=by; out.z=iz;
        out.height=48+int(rnd()*35); out.trunk_radius=2.3+rnd()*1.6;
        out.crown_start=int(out.height*0.42); out.crown_radius=18.5;
        return out;
    }
    const bool expanded=version!=TerrainVersion::organic;
    const bool fuller=version==TerrainVersion::canopy || version==TerrainVersion::biomes;
    if((std::abs(xx)<105 && std::abs(zz)<105) || (!expanded && (xx<-470 || xx>470 || zz<-470 || zz>470)) || rnd()<0.2) return out;
    if(fuller && (xx<-coordinate_limit+56 || xx>=coordinate_limit-56 || zz<-coordinate_limit+56 || zz>=coordinate_limit-56)) return out;
    const auto x=std::int64_t(std::floor(xx)), z=std::int64_t(std::floor(zz));
    const int ground_y=natural_height(x,z);
    if(ground_y<-11 || ground_y>=22) return out;
    int species=0;
    if(version==TerrainVersion::biomes) {
        const auto biome=biome_at(x,z);
        const auto choice=mix(std::uint64_t(gx)^mix(std::uint64_t(gz)+11233));
        if(biome==Biome::desert || (biome==Biome::tundra && choice%5!=0)) return out;
        if(biome==Biome::taiga) species=(choice%5==0?1:choice%2?3:4);
        else if(biome==Biome::tundra) species=3;
        else {int n=int(choice%8);species=n<3?0:n<5?1:n<7?2:n==7?4:3;}
    }
    out.valid=true; out.x=x; out.base_y=ground_y+1; out.z=z;
    if(species<=2) {
        const int trunks=rnd()<0.28 ? (rnd()<0.2 ? 3 : 2) : 1;
        out.height=51+int(rnd()*28);
        out.crown_start=int(out.height*0.38);
        out.crown_radius=fuller ? 19.0 : 16.5;
        out.trunk_radius=trunks>1 ? 3.5 : 2.5;
        out.bark=species==1?birch_bark:species==2?maple_bark:oak_bark;
        out.leaves=species==1?birch_leaves:species==2?maple_leaves:oak_leaves;
    } else {
        out.conical=true;
        out.height=55+int(rnd()*26);
        out.crown_start=species==3 ? 13 : out.height*53/100;
        out.crown_radius=species==3 ? 16.0 : 13.0;
        out.trunk_radius=2.0;
        out.bark=species==3?spruce_bark:pine_bark;
        out.leaves=species==3?spruce_leaves:pine_leaves;
    }
    return out;
}
OrganicTree generate_organic_tree(std::int64_t gx,std::int64_t gz,bool expanded,bool fuller) {
    OrganicTree tree;
    auto seed=mix(std::uint64_t(gx)^mix(std::uint64_t(gz)+781));
    auto rnd=[&] {seed=mix(seed);return double(seed%1000000)/1000000.0;};
    double xx=double(gx*80)+12+rnd()*56,zz=double(gz*80)+12+rnd()*56;
    if((std::abs(xx)<105 && std::abs(zz)<105) || (!expanded && (xx<-470 || xx>470 || zz<-470 || zz>470)) || rnd()<0.2) return tree;
    // Do not clip a new crown at the world edge: a branch could leave and
    // re-enter the domain, producing disconnected foliage or wood.
    if(fuller && (xx<-coordinate_limit+56 || xx>=coordinate_limit-56 || zz<-coordinate_limit+56 || zz>=coordinate_limit-56)) return tree;
    const auto x=std::int64_t(std::floor(xx)),z=std::int64_t(std::floor(zz));
    int ground_y=natural_height(x,z);if(ground_y < -11 || ground_y >= 22) return tree;
    const int base=ground_y+1;
    auto wood=[&](Vec3 p,Voxel v) {
        if(!valid_voxel_position(p)) return;
        auto it=tree.blocks.find(p);
        if(it==tree.blocks.end()) tree.blocks.emplace(p,v);
        else if(v==oak_wood || it->second==oak_leaves) it->second=v;
    };
    auto leaf=[&](Vec3 p) { if(valid_voxel_position(p)) tree.blocks.try_emplace(p,oak_leaves); };
    auto leaf_blade=[&](Vec3 p,Vec3 forward,Vec3 lateral) {
        // First pixel touches the twig. Every other pixel has a face-connected path to it.
        for(int i=1;i<=5;++i) for(int j=-1;j<=1;++j) {
            if((i==1 || i==5) && j!=0) continue;
            leaf({p.x+forward.x*i+lateral.x*j,p.y+forward.y*i+lateral.y*j,p.z+forward.z*i+lateral.z*j});
        }
    };
    auto line=[&](Vec3 start,Vec3 end,int thick) {
        Vec3 current=start;
        auto paint=[&](Vec3 p) {
            wood(p,thick>=2?Voxel(oak_wood):Voxel(oak_bark));
            if(thick>=2) for(auto d : {Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,1,0},Vec3{0,-1,0},Vec3{0,0,1},Vec3{0,0,-1}}) wood({p.x+d.x,p.y+d.y,p.z+d.z},oak_bark);
        };
        paint(current);
        // Interleaved axis steps yield a face-connected skeleton, including diagonal branches.
        auto dx=end.x-start.x,dy=end.y-start.y,dz=end.z-start.z;
        int count=int(std::max({std::abs(dx),std::abs(dy),std::abs(dz)}));
        for(int i=1;i<=count;++i) {
            double f=double(i)/count;
            Vec3 goal{start.x+std::int64_t(std::llround(dx*f)),start.y+std::int64_t(std::llround(dy*f)),start.z+std::int64_t(std::llround(dz*f))};
            while(current.x!=goal.x) {current.x+=current.x<goal.x?1:-1;paint(current);}
            while(current.y!=goal.y) {current.y+=current.y<goal.y?1:-1;paint(current);}
            while(current.z!=goal.z) {current.z+=current.z<goal.z?1:-1;paint(current);}
        }
    };
    tree.trunks=rnd()<0.28 ? (rnd()<0.2 ? 3 : 2) : 1;
    constexpr double tau=6.283185307179586;
    int main_height=51+int(rnd()*28);
    for(int trunk=0;trunk<tree.trunks;++trunk) {
        int h=trunk==0?main_height:main_height-6-int(rnd()*12);
        int angle_index=trunk==0?0:int(rnd()*4);
        int sx=trunk==0?0:(angle_index==0?1:angle_index==1?-1:0);
        int sz=trunk==0?0:(angle_index==2?1:angle_index==3?-1:0);
        int leanx=trunk==0?int(rnd()*5)-2:sx*(4+int(rnd()*4));
        int leanz=trunk==0?int(rnd()*5)-2:sz*(4+int(rnd()*4));
        int radius=trunk==0?3+int(rnd()*2):2;
        for(int y=0;y<=h;++y) {
            double t=double(y)/h; auto cx=x+std::int64_t(std::lround(leanx*t)),cz=z+std::int64_t(std::lround(leanz*t));
            double r=std::max(1.25,double(radius)*(1-t*.62));
            for(int dz=-radius;dz<=radius;++dz) for(int dx=-radius;dx<=radius;++dx) {
                double d=std::sqrt(double(dx*dx+dz*dz));if(d>r)continue;
                wood({cx+dx,base+y,cz+dz},d<r-1.0?Voxel(oak_wood):Voxel(oak_bark));
            }
        }
        int branches=(fuller?9:5)+int(rnd()*4);
        for(int i=0;i<branches;++i) {
            double fraction=fuller ? .43+.46*rnd() : .4+.48*(double(i)+rnd())/branches;
            int yy=base+int(h*fraction),cx=int(x+std::lround(leanx*fraction)),cz=int(z+std::lround(leanz*fraction));
            double angle=tau*(fuller ? double(i)*.61803398875+rnd()*.13 : double(i)/branches+rnd()*.16), len=9+rnd()*9;
            Vec3 start{cx,yy,cz}; Vec3 end{cx+std::int64_t(std::lround(std::cos(angle)*len)),yy+4+int(rnd()*7),cz+std::int64_t(std::lround(std::sin(angle)*len))};
            line(start,end,2);tree.branch_levels=std::max(tree.branch_levels,1);
            // Two to four secondary branches, each with further twig forks.
            int forks=(fuller?3:2)+int(rnd()*3);
            for(int j=0;j<forks;++j) {
                double t=.38+.5*(double(j)+rnd())/forks;
                Vec3 join{start.x+std::int64_t(std::lround((end.x-start.x)*t)),start.y+std::int64_t(std::lround((end.y-start.y)*t)),start.z+std::int64_t(std::lround((end.z-start.z)*t))};
                double a=angle+(j%2?1:-1)*(.4+rnd()*.7),length=4+rnd()*5;
                Vec3 sub{join.x+std::int64_t(std::lround(std::cos(a)*length)),join.y+2+int(rnd()*4),join.z+std::int64_t(std::lround(std::sin(a)*length))};
                line(start,join,1); line(join,sub,1);tree.branch_levels=std::max(tree.branch_levels,2);
                for(int k=0;k<2;++k) {
                    Vec3 twig_start{k==0?sub.x:(join.x+sub.x)/2,k==0?sub.y:(join.y+sub.y)/2,k==0?sub.z:(join.z+sub.z)/2};
                    double a2=a+(k==0?1:-1)*(.5+rnd()*.5);
                    Vec3 tip{twig_start.x+std::int64_t(std::lround(std::cos(a2)*3)),twig_start.y+1+int(rnd()*3),twig_start.z+std::int64_t(std::lround(std::sin(a2)*3))};
                    line(join,twig_start,1); line(twig_start,tip,1);tree.branch_levels=std::max(tree.branch_levels,3);
                    Vec3 forward=(std::abs(std::cos(a2))>std::abs(std::sin(a2)))?Vec3{std::cos(a2)>0?1:-1,0,0}:Vec3{0,0,std::sin(a2)>0?1:-1};
                    Vec3 lateral=forward.x?Vec3{0,0,1}:Vec3{1,0,0};
                    leaf_blade(tip,forward,lateral);
                    if(fuller) {
                        // Individual leaves fan out from each fine twig in different
                        // planes; every blade begins face-adjacent to the wood.
                        leaf_blade(tip,lateral,Vec3{0,1,0});
                        leaf_blade(tip,Vec3{-lateral.x,0,-lateral.z},Vec3{0,1,0});
                        leaf_blade(tip,Vec3{0,1,0},forward);
                        leaf_blade(twig_start,Vec3{-forward.x,0,-forward.z},lateral);
                    }
                }
            }
        }
        if(fuller) {
            // Cover the leader as well: short radial shoots fill the upper
            // crown without replacing the foliage with a solid sphere.
            Vec3 top{x+leanx,base+h-2,z+leanz};
            for(int i=0;i<6;++i) {
                double a=tau*(double(i)/6+.04*rnd());
                Vec3 tip{top.x+std::int64_t(std::lround(std::cos(a)*4)),top.y+1+int(rnd()*3),top.z+std::int64_t(std::lround(std::sin(a)*4))};
                line(top,tip,1);
                Vec3 out=(std::abs(std::cos(a))>std::abs(std::sin(a)))?Vec3{std::cos(a)>0?1:-1,0,0}:Vec3{0,0,std::sin(a)>0?1:-1};
                Vec3 side=out.x?Vec3{0,0,1}:Vec3{1,0,0};
                leaf_blade(tip,out,side);leaf_blade(tip,Vec3{0,1,0},side);
            }
        }
    }
    // Small cavities open through one side of the lower main trunk.
    int hollows=rnd()<.42 ? (rnd()<.25?2:1) : 0;
    for(int i=0;i<hollows;++i) {
        int yc=base+8+i*7;int side=(i%2==0)?1:-1;
        for(int yy=yc-2;yy<=yc+2;++yy) for(int dz=-1;dz<=1;++dz) for(int dx=0;dx<=5;++dx)
            tree.blocks.erase({x+side*dx,yy,z+dz});
    }
    tree.hollows=hollows;
    for(const auto& [position,material]:tree.blocks) {
        auto a=address_of(position);tree.by_chunk[a.chunk].push_back({index(a.x,a.y,a.z),material});
    }
    return tree;
}
OrganicTree generate_biome_tree(std::int64_t gx,std::int64_t gz) {
    OrganicTree tree;
    auto seed=mix(std::uint64_t(gx)^mix(std::uint64_t(gz)+781));
    auto rnd=[&] {seed=mix(seed);return double(seed%1000000)/1000000.0;};
    double xx=double(gx*80)+12+rnd()*56,zz=double(gz*80)+12+rnd()*56;
    if((std::abs(xx)<105 && std::abs(zz)<105) || rnd()<.2 ||
       xx<-coordinate_limit+56 || xx>=coordinate_limit-56 || zz<-coordinate_limit+56 || zz>=coordinate_limit-56) return tree;
    const auto x=std::int64_t(std::floor(xx)),z=std::int64_t(std::floor(zz));
    const int ground_y=natural_height(x,z);if(ground_y < -11 || ground_y >= 22) return tree;
    auto biome=biome_at(x,z);auto choice=mix(std::uint64_t(gx)^mix(std::uint64_t(gz)+11233));
    if(biome==Biome::desert || (biome==Biome::tundra && choice%5!=0)) return tree;
    // 0 oak, 1 birch, 2 maple, 3 spruce, 4 pine.
    int species=0;
    if(biome==Biome::taiga) species=(choice%5==0?1:choice%2?3:4);
    else if(biome==Biome::tundra) species=3;
    else {int n=int(choice%8);species=n<3?0:n<5?1:n<7?2:n==7?4:3;}
    if(species<=2) {
        tree=generate_organic_tree(gx,gz,true,true);
        Voxel bark=species==1?birch_bark:species==2?maple_bark:oak_bark;
        Voxel wood=species==1?birch_wood:species==2?maple_wood:oak_wood;
        Voxel leaves=species==1?birch_leaves:species==2?maple_leaves:oak_leaves;
        for(auto& [p,v]:tree.blocks) { (void)p; if(v==oak_bark)v=bark;else if(v==oak_wood)v=wood;else if(v==oak_leaves)v=leaves; }
        tree.by_chunk.clear();
        for(auto& [p,v]:tree.blocks) {auto a=address_of(p);tree.by_chunk[a.chunk].push_back({index(a.x,a.y,a.z),v});}
        return tree;
    }
    const Voxel bark=species==3?spruce_bark:pine_bark, wood=species==3?spruce_wood:pine_wood, leaves=species==3?spruce_leaves:pine_leaves;
    const int base=ground_y+1, h=55+int(rnd()*26);
    auto put_wood=[&](Vec3 p,Voxel v) {
        if(!valid_voxel_position(p))return;
        auto [it,added]=tree.blocks.try_emplace(p,v);
        if(!added && (v==wood || it->second==leaves))it->second=v;
    };
    auto leaf=[&](Vec3 p) {if(valid_voxel_position(p))tree.blocks.try_emplace(p,leaves);};
    for(int y=0;y<=h;++y) {
        int radius=y<h*2/3?2:1;
        for(int dz=-radius;dz<=radius;++dz) for(int dx=-radius;dx<=radius;++dx)
            if(dx*dx+dz*dz<=radius*radius) put_wood({x+dx,base+y,z+dz},dx==0 && dz==0?wood:bark);
    }
    constexpr double tau=6.283185307179586;
    const int first=species==3?15:h*55/100;
    for(int y=first;y<h-2;y+=species==3?5:6) {
        double frac=double(h-y)/double(h-first);
        int len=2+int((species==3?13:10)*frac);
        double offset=rnd()*.5;
        for(int branch=0;branch<7;++branch) {
            double a=tau*(double(branch)/7+offset);
            Vec3 start{x,base+y,z};
            Vec3 end{x+std::int64_t(std::lround(std::cos(a)*len)),base+y+1,z+std::int64_t(std::lround(std::sin(a)*len))};
            Vec3 cur=start;
            Vec3 side=std::abs(std::cos(a))>std::abs(std::sin(a)) ? Vec3{0,0,1} : Vec3{1,0,0};
            auto needles=[&](Vec3 p) {
                leaf({p.x,p.y-1,p.z});leaf({p.x,p.y-2,p.z});
                leaf({p.x+side.x,p.y,p.z+side.z});leaf({p.x-side.x,p.y,p.z-side.z});
                leaf({p.x+side.x,p.y-1,p.z+side.z});leaf({p.x-side.x,p.y-1,p.z-side.z});
            };
            auto step=[&](Vec3 goal) {
                while(cur.x!=goal.x) {cur.x+=cur.x<goal.x?1:-1;put_wood(cur,bark);needles(cur);}
                while(cur.y!=goal.y) {cur.y+=cur.y<goal.y?1:-1;put_wood(cur,bark);needles(cur);}
                while(cur.z!=goal.z) {cur.z+=cur.z<goal.z?1:-1;put_wood(cur,bark);needles(cur);}
            };
            for(int i=1;i<=len;++i) {
                double f=double(i)/len;
                step({start.x+std::int64_t(std::llround((end.x-start.x)*f)),start.y+std::int64_t(std::llround((end.y-start.y)*f)),start.z+std::int64_t(std::llround((end.z-start.z)*f))});
            }
            leaf({cur.x,cur.y+1,cur.z});
        }
    }
    tree.trunks=1;tree.branch_levels=2;
    for(const auto& [p,v]:tree.blocks) {auto a=address_of(p);tree.by_chunk[a.chunk].push_back({index(a.x,a.y,a.z),v});}
    return tree;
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
std::optional<Voxel> World::known_uniform_chunk(Vec3 c,bool include_body_view) const noexcept {
    if(!valid_chunk_position(c) || chunks_.contains(c) || (include_body_view && overlay_chunks_.contains(c))) return std::nullopt;
    const auto base=c.y*chunk_edge;
    if(terrain_==TerrainVersion::legacy) {
        if(base>16)return air;
        if(base+chunk_edge-1 < -31)return stone;
    } else {
        if(base>160)return air;
        if(base+chunk_edge-1 < -64)return stone;
    }
    return std::nullopt;
}
Chunk World::generate_chunk(Vec3 c) const {
    Chunk out{};
    const auto base_y = c.y * chunk_edge;
    if(terrain_!=TerrainVersion::legacy) {
        if(base_y>160) { out.fill(air); return out; }
        if(base_y+chunk_edge-1 < -64) { out.fill(stone); return out; }
        if(terrain_==TerrainVersion::organic || terrain_==TerrainVersion::expanded || terrain_==TerrainVersion::canopy || terrain_==TerrainVersion::biomes) {
            for(int z=0;z<chunk_edge;++z) for(int x=0;x<chunk_edge;++x) {
                auto wx=c.x*chunk_edge+x,wz=c.z*chunk_edge+z;int h=natural_height(wx,wz);
                auto biome=terrain_==TerrainVersion::biomes ? biome_at(wx,wz) : Biome::temperate;
                for(int y=0;y<chunk_edge;++y) {
                    auto wy=base_y+y;auto v=ground(wy,h);
                    if(biome==Biome::desert && wy<=h && h-wy<5) v=sand;
                    if(biome==Biome::tundra && wy==h && h>=-13) v=snow;
                    out[index(x,y,z)]=v;
                }
            }
            for(const auto& tree:organic_near(c.x*chunk_edge+8,c.z*chunk_edge+8,terrain_!=TerrainVersion::organic,terrain_==TerrainVersion::canopy,terrain_==TerrainVersion::biomes)) {
                auto it=tree->by_chunk.find(c);if(it==tree->by_chunk.end())continue;
                for(auto [i,v]:it->second) out[i]=overlay_tree(out[i],v);
            }
            return out;
        }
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
bool World::is_ground_anchor(Vec3 p,Voxel current) const noexcept {
    if(!valid_voxel_position(p) || current==air || is_grain(current) || is_water(current) || p.y>160)return false;
    const auto h=terrain_==TerrainVersion::legacy?height(p.x,p.z):natural_height(p.x,p.z);
    if(p.y>std::int64_t(h)-4)return false;
    // Only the original ground material is a boundary condition: a block of a
    // different material placed in an excavated cave is not made immovable.
    Voxel generated=terrain_==TerrainVersion::legacy?generated_voxel(p):ground(p.y,h);
    if(terrain_==TerrainVersion::biomes && biome_at(p.x,p.z)==Biome::desert && h-p.y<5)generated=sand;
    return current==generated;
}
Voxel World::get(Vec3 p) const {
    auto a = address_of(p);
    auto it = chunks_.find(a.chunk);
    if(it!=chunks_.end()) return it->second[index(a.x,a.y,a.z)];
    if(terrain_==TerrainVersion::legacy) return generated_voxel(p);
    if(p.y>160) return air;
    if(p.y<-64) return stone;
    if(terrain_==TerrainVersion::organic || terrain_==TerrainVersion::expanded || terrain_==TerrainVersion::canopy || terrain_==TerrainVersion::biomes) {
        int h=natural_height(p.x,p.z);Voxel v=ground(p.y,h);
        if(terrain_==TerrainVersion::biomes) {
            auto biome=biome_at(p.x,p.z);
            if(biome==Biome::desert && p.y<=h && h-p.y<5) v=sand;
            if(biome==Biome::tundra && p.y==h && h>=-13) v=snow;
        }
        for(const auto& tree:organic_near(p.x,p.z,terrain_!=TerrainVersion::organic,terrain_==TerrainVersion::canopy,terrain_==TerrainVersion::biomes)) {auto it=tree->blocks.find(p);if(it!=tree->blocks.end()) v=overlay_tree(v,it->second);}
        return v;
    }
    return natural_voxel(p,nearby_trees(p.x,p.z),natural_height(p.x,p.z),terrain_);
}
Voxel World::view_get(Vec3 p) const {
    auto it=overlay_.find(p);return it==overlay_.end()?material_of(get(p)):it->second;
}
Chunk World::view_chunk(Vec3 c) const {
    auto out=chunk(c);for(auto& v:out)v=material_of(v);auto it=overlay_chunks_.find(c);
    if(it!=overlay_chunks_.end())for(auto [n,v]:it->second)out[n]=v;
    return out;
}
std::optional<SkyOccluders> World::sky_layers(std::int64_t x,std::int64_t z) const {
    if(!valid_chunk_position({x,0,z}))return std::nullopt;
    const Vec3 key{x,0,z};auto cached=sky_cache_.find(key);if(cached!=sky_cache_.end())return cached->second;
    // Generated terrain is solid below -64 and empty above chunk Y=10.
    // For edits below -64, inspect each edited chunk and the chunk below it,
    // which also covers arbitrary gaps without iterating the enormous Y range.
    std::vector<std::int64_t> heights;
    for(std::int64_t y=-5;y<=10;++y)heights.push_back(y);
    auto add=[&](Vec3 c) {
        if(c.x!=x || c.z!=z)return;
        heights.push_back(c.y);
        if(c.y <= -5 && c.y > -vertical_chunk_limit)heights.push_back(c.y-1);
    };
    auto collect=[&](const auto& columns) {
        auto it=columns.find(key);
        if(it!=columns.end())for(auto y:it->second)add({x,y,z});
    };
    collect(modified_columns_);collect(overlay_columns_);
    std::sort(heights.begin(),heights.end(),std::greater<>());
    heights.erase(std::unique(heights.begin(),heights.end()),heights.end());
    SkyOccluders result;result.all.fill(-vertical_coordinate_limit-1);result.solid.fill(-vertical_coordinate_limit-1);
    std::size_t remaining=256;
    for(auto cy:heights) {
        auto cells=view_chunk({x,cy,z});
        for(int lz=0;lz<16;++lz)for(int lx=0;lx<16;++lx) {
            auto n=std::size_t(lx+16*lz);if(result.solid[n]!=-vertical_coordinate_limit-1)continue;
            for(int ly=15;ly>=0;--ly) {
                auto v=cells[index(lx,ly,lz)];if(v==air)continue;
                if(result.all[n]==-vertical_coordinate_limit-1)result.all[n]=cy*16+ly;
                if(!is_foliage(v)) {result.solid[n]=cy*16+ly;--remaining;break;}
            }
        }
        if(!remaining)break;
    }
    // With the edited-chunk budget, unmodified deep stone necessarily exists.
    // The sentinel is retained if that assumption ever changes.
    if(sky_cache_.size()>=256)sky_cache_.erase(sky_cache_.begin());
    sky_cache_.emplace(key,result);return result;
}
std::optional<std::array<std::int64_t,256>> World::sky_occluders(std::int64_t x,std::int64_t z) const {
    auto result=sky_layers(x,z);if(!result)return std::nullopt;return result->all;
}
void World::set_body_overlay(const std::unordered_map<Vec3,Voxel,Vec3Hash>& cells,const std::unordered_set<Vec3,Vec3Hash>& occupancy) {
    std::unordered_set<Vec3,Vec3Hash> dirty;
    for(auto [p,v]:overlay_) {auto it=cells.find(p);if(it==cells.end() || it->second!=v)dirty.insert(address_of(p).chunk);}
    for(auto [p,v]:cells) {auto it=overlay_.find(p);if(it==overlay_.end() || it->second!=v)dirty.insert(address_of(p).chunk);}
    overlay_=cells;body_occupancy_=occupancy;overlay_chunks_.clear();overlay_columns_.clear();
    for(auto [p,v]:overlay_) {auto a=address_of(p);overlay_chunks_[a.chunk].emplace_back(index(a.x,a.y,a.z),v);}
    for(const auto& [c,values]:overlay_chunks_) {(void)values;overlay_columns_[{c.x,0,c.z}].push_back(c.y);}
    for(auto c:dirty){++revisions_[c];record_change(c);}
}
bool World::set(Vec3 p, Voxel value) {
    if (!valid_voxel_position(p) || value > blue_lamp) return false;
    auto a = address_of(p);
    auto it = chunks_.find(a.chunk);
    if (it != chunks_.end() && it->second[index(a.x,a.y,a.z)] == value) return true;
    if (it == chunks_.end()) {
        if (get(p) == value) return true;
        if (chunks_.size() >= max_modified_chunks_) return false;
        it = chunks_.emplace(a.chunk, generate_chunk(a.chunk)).first;
        modified_columns_[{a.chunk.x,0,a.chunk.z}].push_back(a.chunk.y);
    }
    auto& old=it->second[index(a.x,a.y,a.z)];
    if(is_grain(old))grains_.erase(p);
    if(is_water(old)){waters_.erase(p);water_units_-=water_amount(old);}
    old=value;
    ++revisions_[a.chunk]; record_change(a.chunk);record_terrain_change(a.chunk);
    return true;
}
bool World::load_chunk(Vec3 c, const Chunk& data) {
    if (!valid_chunk_position(c) || !can_modify(c) ||
        std::any_of(data.begin(), data.end(), [](Voxel v) { return !valid_stored_voxel(v); })) return false;
    auto old=chunks_.find(c);
    auto pos=[&](std::size_t i) {return Vec3{c.x*16+std::int64_t(i%16),c.y*16+std::int64_t(i/256),c.z*16+std::int64_t((i/16)%16)};};
    if(old!=chunks_.end())for(std::size_t i=0;i<chunk_volume;++i) {
        auto v=old->second[i];if(is_grain(v))grains_.erase(pos(i));
        if(is_water(v)){waters_.erase(pos(i));water_units_-=water_amount(v);}
    }
    if(old==chunks_.end())modified_columns_[{c.x,0,c.z}].push_back(c.y);
    chunks_[c] = data;
    for(std::size_t i=0;i<chunk_volume;++i) {
        auto v=data[i];if(is_grain(v))grains_.insert(pos(i));
        if(is_water(v)){waters_.insert(pos(i));water_units_+=water_amount(v);}
    }
    ++revisions_[c]; record_change(c);record_terrain_change(c);
    return true;
}
void World::record_change(Vec3 c) {
    sky_cache_.erase({c.x,0,c.z});
    changes_.push_back({++sequence_,c});
    if (changes_.size()>change_history_limit) changes_.pop_front();
}
void World::record_terrain_change(Vec3 c) {
    ++terrain_revisions_[c];terrain_changes_.push_back({++terrain_sequence_,c});
    if(terrain_changes_.size()>change_history_limit)terrain_changes_.pop_front();
}
bool World::terrain_changes_since(std::uint64_t since,std::vector<Vec3>& out) const {
    if(since>terrain_sequence_ || (!terrain_changes_.empty() && since<terrain_changes_.front().sequence-1))return false;
    for(const auto& change:terrain_changes_)if(change.sequence>since)out.push_back(change.chunk);
    return true;
}
std::uint64_t World::terrain_revision(Vec3 c) const noexcept {
    auto it=terrain_revisions_.find(c);return it==terrain_revisions_.end()?0:it->second;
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
