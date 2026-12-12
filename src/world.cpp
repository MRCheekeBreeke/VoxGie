#include "voxgie/world.hpp"
#include "voxgie/generators.hpp"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <initializer_list>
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
int natural_height(std::int64_t x, std::int64_t z, std::uint64_t wseed = 0) noexcept {
    const std::uint64_t sm = wseed == 0 ? 0ULL : mix(wseed ^ 0xA5A5F0F012345678ULL);
    return int(std::floor(field(x, z, 280, 11ULL ^ sm) * 24 + field(x, z, 90, 27ULL ^ sm) * 8 + field(x, z, 32, 52ULL ^ sm) * 2));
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
std::shared_ptr<const OrganicTree> cached_organic(std::int64_t x, std::int64_t z, bool expanded, bool fuller, bool biome,
                                                  std::uint64_t wseed = 0, TerrainVersion version = TerrainVersion::biomes) {
    struct CacheKey {
        std::int64_t x{}, z{};
        int mode{};
        std::uint64_t seed{};
        bool operator==(const CacheKey&) const = default;
    };
    struct CacheKeyHash {
        std::size_t operator()(const CacheKey& k) const noexcept {
            return static_cast<std::size_t>(mix(static_cast<std::uint64_t>(k.x)) ^
                                            mix(static_cast<std::uint64_t>(k.z) + static_cast<std::uint64_t>(k.mode) * 17ULL) ^
                                            mix(k.seed + 0x9e3779b9ULL));
        }
    };
    const int mode = biome ? (version == TerrainVersion::realistic ? 4 : 3) : (fuller ? 2 : (expanded ? 1 : 0));
    const CacheKey key{x, z, mode, wseed};

    struct TlsEntry {
        CacheKey key{-0x7fffffffffffffffLL, 0, -1, 0};
        std::shared_ptr<const OrganicTree> val;
    };
    thread_local std::array<TlsEntry, 16> tls_org{};
    thread_local unsigned tls_org_hand = 0;
    for (const auto& e : tls_org) {
        if (e.val && e.key == key) return e.val;
    }

    struct Shard {
        std::mutex mutex;
        std::unordered_map<CacheKey, std::shared_ptr<const OrganicTree>, CacheKeyHash> cache;
        std::deque<CacheKey> insertion_order;
    };
    static constexpr std::size_t shard_count = 32, shard_limit = 256;
    static std::array<Shard, shard_count> shards;
    auto& s = shards[CacheKeyHash{}(key) % shard_count];
    {
        std::lock_guard lock(s.mutex);
        auto it = s.cache.find(key);
        if (it != s.cache.end()) {
            tls_org[tls_org_hand++ & 15u] = {key, it->second};
            return it->second;
        }
    }
    auto result = std::make_shared<const OrganicTree>(
        biome ? generate_biome_tree(x, z, wseed, version) : generate_organic_tree(x, z, expanded, fuller, wseed));
    {
        std::lock_guard lock(s.mutex);
        auto it = s.cache.find(key);
        if (it != s.cache.end()) {
            tls_org[tls_org_hand++ & 15u] = {key, it->second};
            return it->second;
        }
        if (s.cache.size() >= shard_limit) {
            s.cache.erase(s.insertion_order.front());
            s.insertion_order.pop_front();
        }
        s.cache.emplace(key, result);
        s.insertion_order.push_back(key);
    }
    tls_org[tls_org_hand++ & 15u] = {key, result};
    return result;
}
std::vector<std::shared_ptr<const OrganicTree>> organic_near(std::int64_t x, std::int64_t z, bool expanded, bool fuller, bool biome,
                                                             std::uint64_t wseed = 0, TerrainVersion version = TerrainVersion::biomes) {
    std::vector<std::shared_ptr<const OrganicTree>> trees;
    const double max_reach = biome ? 72.0 : 56.0;
    const std::uint64_t sm = (!biome && wseed != 0) ? mix(wseed ^ 0xA5A5F0F012345678ULL) : (biome && version == TerrainVersion::realistic ? mix(wseed ^ 0x517cc1b727220a95ULL) : 0ULL);
    auto gx = floor_div(x, 80), gz = floor_div(z, 80);
    for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
        auto tx = gx + dx, tz = gz + dz;
        auto seed = mix(std::uint64_t(tx) ^ mix(std::uint64_t(tz) + (781ULL ^ sm)));
        const double pad = biome ? 16.0 : 12.0, span = biome ? 48.0 : 56.0;
        seed = mix(seed); double px = double(tx * 80) + pad + double(seed % 1000000) / 1000000.0 * span;
        seed = mix(seed); double pz = double(tz * 80) + pad + double(seed % 1000000) / 1000000.0 * span;
        if (std::abs(double(x) - px) > max_reach || std::abs(double(z) - pz) > max_reach) continue;
        auto tree = cached_organic(tx, tz, expanded, fuller, biome, wseed, version);
        if (!tree->blocks.empty()) trees.push_back(std::move(tree));
    }
    return trees;
}
Voxel overlay_tree(Voxel base,Voxel tree) {
    if(base==water) return base;
    if(base==air || is_foliage(base)) return tree;
    if(!is_foliage(tree)) {
        if(is_bark_material(base) && is_wood_material(tree)) return tree;
        if(is_solid_material(base) && !is_wood_or_bark_material(base) && !(base>=red_lamp && base<=blue_lamp)) return tree;
    }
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
namespace {

inline double smooth01(double t) noexcept {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

inline double smooth_range(double e0, double e1, double v) noexcept {
    return smooth01((v - e0) / (e1 - e0));
}

// Continuous C1-smooth value noise in [-1, +1] accepting real-valued (warped) coordinates.
double ffield(double x, double z, double scale, std::uint64_t seed) noexcept {
    const double sx = x / scale, sz = z / scale;
    const double fx0 = std::floor(sx), fz0 = std::floor(sz);
    const auto gx = static_cast<std::int64_t>(fx0), gz = static_cast<std::int64_t>(fz0);
    double tx = sx - fx0, tz = sz - fz0;
    tx = tx * tx * (3.0 - 2.0 * tx);
    tz = tz * tz * (3.0 - 2.0 * tz);

    struct FfieldSlot {
        std::int64_t gx = 0x7fffffffffffffffLL, gz = 0x7fffffffffffffffLL;
        std::uint64_t seed = 0xFFFFFFFFFFFFFFFFULL;
        double s00 = 0.0, s10 = 0.0, s01 = 0.0, s11 = 0.0;
    };
    thread_local std::array<FfieldSlot, 256> tls_ff{};
    auto& slot = tls_ff[static_cast<std::size_t>(((seed * 0x9E3779B97F4A7C15ULL) >> 56) & 255u)];
    if (slot.seed != seed || slot.gx != gx || slot.gz != gz) {
        auto sample = [&](std::int64_t a, std::int64_t b) noexcept -> double {
            return double(mix(static_cast<std::uint64_t>(a) ^ mix(static_cast<std::uint64_t>(b) + seed)) % 20001u) / 10000.0 - 1.0;
        };
        slot.gx = gx;
        slot.gz = gz;
        slot.seed = seed;
        slot.s00 = sample(gx, gz);
        slot.s10 = sample(gx + 1, gz);
        slot.s01 = sample(gx, gz + 1);
        slot.s11 = sample(gx + 1, gz + 1);
    }
    const double a = slot.s00 * (1.0 - tx) + slot.s10 * tx;
    const double b = slot.s01 * (1.0 - tx) + slot.s11 * tx;
    return a * (1.0 - tz) + b * tz;
}

inline double ridge_noise(double x, double z, double scale, std::uint64_t seed) noexcept {
    const double r = 1.0 - std::abs(ffield(x, z, scale, seed));
    return r * r;
}

struct ClimateFields {
    double wx = 0.0, wz = 0.0;
    double temp = 0.0;
    double moist = 0.0;
    double uplift = 0.0;
    double lith = 0.0;
};

ClimateFields sample_climate(std::int64_t x, std::int64_t z) noexcept {
    const double dx = double(x), dz = double(z);
    const double wx = dx + ffield(dx, dz, 920.0, 4101) * 185.0 + ffield(dx, dz, 310.0, 4109) * 42.0;
    const double wz = dz + ffield(dx, dz, 920.0, 4201) * 185.0 + ffield(dx, dz, 310.0, 4209) * 42.0;
    const double temp   = ffield(wx, wz, 3100.0, 811)  * 0.78 + ffield(wx, wz, 1050.0, 823)  * 0.22;
    const double moist  = ffield(wx, wz, 2400.0, 1309) * 0.76 + ffield(wx, wz, 820.0,  1321) * 0.24;
    const double uplift = ffield(wx, wz, 2950.0, 2111) * 0.74 + ffield(wx, wz, 1120.0, 2137) * 0.26;
    const double lith   = ffield(wx, wz, 2150.0, 3307) * 0.80 + ffield(wx, wz, 680.0,  3319) * 0.20;
    return {wx, wz, temp, moist, uplift, lith};
}

struct ElevationCore {
    double h = 10.0;
    int water_y = -1000;
    std::uint8_t flags = 0;
};

// Pure cave-free Earth topography + hydrology evaluator:
// mountains, sopki, sheer cliffs/mesas, incised ravines, hummocks, pits/sinkholes,
// meandering rivers, lowland lakes, and watertight Voronoi highland tarns.
ElevationCore eval_earth_core(std::int64_t x, std::int64_t z, const ClimateFields& cf) noexcept {
    const double dx = double(x), dz = double(z);
    const double r_origin = std::hypot(dx, dz);

    // Smooth spawn clearing (<120 voxels = gentle dry meadow; 120..1080 = full valleys,
    // rivers, lakes, ravines, cliffs & sopki; >=1080 = full towering mountain ranges).
    const double spawn_open = smooth_range(115.0, 285.0, r_origin);
    const double macro_orogeny = smooth_range(1080.0, 1560.0, r_origin);

    const double wx = cf.wx, wz = cf.wz;

    // 1. Continental base & lake basins (y in [-52 .. +44])
    double base_h = 11.0 + cf.uplift * 34.0 + ffield(wx, wz, 480.0, 5003) * 14.0;
    if (cf.uplift < -0.22) {
        const double lake_t = smooth_range(-0.22, -0.68, cf.uplift);
        base_h -= lake_t * 54.0;
    }

    // 2. Sopki & rolling hills (conical/domed hills +30..+155 voxels)
    const double sopka_a = std::max(0.0, ffield(wx, wz, 430.0, 5107));
    const double sopka_b = std::max(0.0, ffield(dx, dz, 215.0, 5119));
    const double sopka_dome = (sopka_a * sopka_a * 88.0 + sopka_b * sopka_b * sopka_b * 46.0)
                            * (0.38 + 0.62 * smooth_range(-0.20, 0.35, cf.uplift));
    base_h += sopka_dome;

    // 3. Steep escarpments, river bluffs, karst scarps & badlands mesas (sheer cliffs!)
    const double cliff_zone = std::max(
        smooth_range(-0.22, -0.46, cf.lith) * smooth_range(-0.18, 0.15, cf.uplift), // limestone karst bluffs
        smooth_range(0.18, 0.36, cf.temp) * (1.0 - smooth_range(-0.02, 0.12, cf.moist)) * smooth_range(0.02, 0.28, cf.lith) // badlands mesas
    );
    std::uint8_t flags = 0;
    if (cliff_zone > 0.01) {
        const double raw_step = ffield(dx + ffield(dx, dz, 140.0, 5209) * 22.0,
                                       dz + ffield(dx, dz, 140.0, 5227) * 22.0, 290.0, 5231);
        // Steep non-linear terrace compression -> sheer cliff walls between flat benches
        const double t1 = smooth_range(-0.16, -0.03, raw_step);
        const double t2 = smooth_range(0.24, 0.36, raw_step);
        const double mesa_lift = (t1 * 42.0 + t2 * 48.0) * cliff_zone * (0.45 + 0.55 * macro_orogeny);
        base_h += mesa_lift;
        if ((raw_step > -0.18 && raw_step < -0.01) || (raw_step > 0.22 && raw_step < 0.38)) {
            flags |= 8u;
        }
    }

    // 4. High Orogenic Mountain Ranges & Jagged Alpine Ridges (up to +418 voxels!)
    const double mtn_mask = smooth_range(0.10, 0.58, cf.uplift) * macro_orogeny;
    if (mtn_mask > 0.001) {
        const double r1 = ridge_noise(wx, wz, 1280.0, 6007);
        const double r2 = ridge_noise(wx * 1.07, wz * 1.07, 490.0, 6029);
        const double r3 = ridge_noise(dx, dz, 185.0, 6043);
        const double crag = ridge_noise(dx, dz, 72.0, 6053);
        double mtn_h = (r1 * 215.0 + r1 * r2 * 115.0 + r2 * r3 * 46.0 + crag * 18.0) * mtn_mask;
        // Steepened alpine cirque/horn walls on upper ridges
        if (r1 > 0.62) {
            mtn_h += smooth_range(0.62, 0.92, r1) * 42.0 * mtn_mask;
        }
        base_h += mtn_h;
    }

    // 5. Meandering River Network (continuous channels carving valleys & river bluffs down to water_y = 0)
    if (spawn_open > 0.25) {
        const double r_warp_x = dx + ffield(dx, dz, 540.0, 7001) * 145.0 + ffield(dx, dz, 170.0, 7013) * 34.0;
        const double r_warp_z = dz + ffield(dx, dz, 540.0, 7027) * 145.0 + ffield(dx, dz, 170.0, 7039) * 34.0;
        const double r_band = std::abs(ffield(r_warp_x, r_warp_z, 1680.0, 7103));
        const double valley_mask = 1.0 - smooth_range(0.0, 0.095, r_band);
        if (valley_mask > 0.001) {
            const double ch_width = 0.017 + 0.010 * (0.5 + 0.5 * ffield(dx, dz, 620.0, 7121));
            const double channel_t = 1.0 - smooth_range(0.0, ch_width, r_band);
            const double gorge_cut = smooth_range(0.0, 0.055, ch_width * 2.4 - r_band);
            const double river_bed = -10.0 - 14.0 * channel_t - 5.0 * (0.5 + 0.5 * ffield(dx, dz, 95.0, 7151)) * channel_t;
            const double blend = std::clamp((valley_mask * 0.72 + gorge_cut * 0.28) * smooth_range(160.0, 310.0, r_origin), 0.0, 1.0);
            base_h = base_h * (1.0 - blend) + river_bed * blend;
            if (channel_t > 0.15 && blend > 0.65) flags |= 1u;
        }
    }

    // 6. Incised Ravines & Gullies (Овраги и балки — sharp erosional cuts -12..-44 voxels)
    if (!(flags & 1u) && r_origin > 165.0) {
        const double gully_gate = smooth_range(0.18, 0.52, ffield(dx, dz, 760.0, 7349)) * smooth_range(165.0, 300.0, r_origin);
        if (gully_gate > 0.02) {
            const double gx_w = dx + ffield(dx, dz, 190.0, 7307) * 38.0;
            const double gz_w = dz + ffield(dx, dz, 190.0, 7321) * 38.0;
            const double gully_f = std::abs(ffield(gx_w, gz_w, 410.0, 7333));
            if (gully_f < 0.055) {
                const double gt = 1.0 - smooth_range(0.0, 0.055, gully_f);
                const double ravine_cut = (gt * gt * (34.0 + 16.0 * macro_orogeny)) * gully_gate;
                base_h -= ravine_cut;
                if (ravine_cut > 6.5) flags |= 4u;
            }
        }
    }

    // 7. Micro-relief: Hummocks/Tussocks (Кочки +2..+7) & Pits/Hollows/Sinkholes (Ямы -6..-24)
    const double hum_patch = smooth_range(0.05, 0.45, cf.moist) + 0.45 * smooth_range(-0.28, -0.45, cf.temp);
    if (hum_patch > 0.12 && !(flags & 1u) && spawn_open > 0.0) {
        const double hum_cell = ffield(dx, dz, 17.0, 7507);
        if (hum_cell > 0.32) {
            const double kh = smooth_range(0.32, 0.88, hum_cell) * (3.2 + 3.8 * std::min(1.0, hum_patch)) * spawn_open;
            base_h += kh;
            if (kh >= 2.0) flags |= 16u;
        }
    }

    if (spawn_open > 0.45 && !(flags & 1u)) {
        const double pit_cell = ffield(dx, dz, 64.0, 7603);
        if (pit_cell < -0.56) {
            const double pit_fine = ffield(dx, dz, 29.0, 7621);
            const double karst_boost = (cf.lith < -0.30) ? 1.65 : 1.0;
            const double pit_depth = smooth_range(-0.56, -0.90, pit_cell) * (11.0 + 7.0 * std::abs(pit_fine)) * karst_boost;
            base_h -= pit_depth;
            if (pit_depth >= 4.5) flags |= 32u;
        }
    }

    // Gentle natural micro-undulation everywhere
    base_h += ffield(dx, dz, 46.0, 7703) * 2.4 + ffield(dx, dz, 19.0, 7717) * 0.85;

    // 8. Watertight Perched Highland Ponds / Mountain Tarns inside Voronoi cells
    int water_y = -1000;
    if (spawn_open > 0.75 && !(flags & 1u)) {
        constexpr std::int64_t tarn_grid = 260;
        const std::int64_t cgx = floor_div(x, tarn_grid), cgz = floor_div(z, tarn_grid);
        const std::uint64_t cseed = mix(static_cast<std::uint64_t>(cgx) ^ mix(static_cast<std::uint64_t>(cgz) + 8803));
        // ~18% of cells host a natural kettle pond or alpine tarn
        if ((cseed % 100u) < 18u) {
            const double cx = double(cgx * tarn_grid) + 72.0 + double((cseed >> 8) % 116u);
            const double cz = double(cgz * tarn_grid) + 72.0 + double((cseed >> 16) % 116u);
            const double d_tarn = std::hypot(dx - cx, dz - cz);
            const double r_tarn = 26.0 + double((cseed >> 24) % 24u); // 26..49 voxels, well inside 72-voxel cell margin!
            if (d_tarn < r_tarn + 16.0) {
                struct TarnMemo {
                    std::int64_t cgx = 0x7fffffffffffffffLL, cgz = 0x7fffffffffffffffLL;
                    int tarn_surface = -9999; // -1 if dry/rejected
                };
                thread_local std::array<TarnMemo, 32> tls_tarn{};
                auto& tm = tls_tarn[static_cast<std::size_t>((cseed >> 40) & 31u)];
                int tarn_surface = tm.tarn_surface;
                if (tm.cgx != cgx || tm.cgz != cgz) {
                    tarn_surface = -1;
                    const auto c_cf = sample_climate(static_cast<std::int64_t>(cx), static_cast<std::int64_t>(cz));
                    if (c_cf.moist > -0.12 && c_cf.uplift > -0.10) {
                        double center_ref = 11.0 + c_cf.uplift * 34.0 + ffield(c_cf.wx, c_cf.wz, 480.0, 5003) * 14.0;
                        const double c_r_orig = std::hypot(cx, cz);
                        const double c_orog = smooth_range(1080.0, 1560.0, c_r_orig);
                        const double c_mtn = smooth_range(0.10, 0.58, c_cf.uplift) * c_orog;
                        if (c_mtn > 0.001) {
                            const double cr1 = ridge_noise(c_cf.wx, c_cf.wz, 1280.0, 6007);
                            center_ref += cr1 * 165.0 * c_mtn;
                        }
                        tarn_surface = std::clamp(static_cast<int>(std::floor(center_ref)) - 2, 4, 240);
                    }
                    tm = {cgx, cgz, tarn_surface};
                }
                if (tarn_surface >= 0) {
                    const double rim_blend = 1.0 - smooth_range(r_tarn * 0.55, r_tarn + 14.0, d_tarn);
                    const double bowl = 1.0 - smooth_range(0.0, r_tarn, d_tarn);
                    const double target_bed = double(tarn_surface) + 3.5 - bowl * (13.0 + double((cseed >> 32) % 9u));
                    base_h = base_h * (1.0 - rim_blend) + target_bed * rim_blend;
                    if (d_tarn < r_tarn + 2.0 && base_h < double(tarn_surface)) {
                        water_y = tarn_surface;
                        flags |= 2u;
                    }
                }
            }
        }
    }

    // Blend spawn meadow smoothly inside r < 285 and enforce sky-rig safety cap inside r < 1080
    if (spawn_open < 1.0) {
        const double spawn_meadow = 9.0 + ffield(dx, dz, 72.0, 7901) * 4.5 + ffield(dx, dz, 28.0, 7919) * 1.5;
        base_h = spawn_meadow * (1.0 - spawn_open) + base_h * spawn_open;
    }
    if (r_origin < 1120.0) {
        const double near_cap = 110.0 + 315.0 * smooth_range(1040.0, 1120.0, r_origin);
        if (base_h > near_cap) base_h = near_cap;
    }

    const int final_y = std::clamp(static_cast<int>(std::floor(base_h)), -94, 422);

    // Regional sea/river/lake base water table at y = 0 (outside spawn clearing)
    if (spawn_open > 0.45 && final_y < 0) {
        // Lowland lakes, river channels, and coastal/wetland basins fill to y = 0;
        // dry upland ravines/pits stay dry unless connected to river/lake basin!
        if ((flags & 1u) || cf.uplift < -0.14 || (cf.moist > 0.24 && cf.uplift < 0.08)) {
            water_y = std::max(water_y, 0);
            if (!(flags & 1u)) flags |= 2u;
        }
    }

    return {double(final_y), water_y, flags};
}

Biome classify_earth_biome(const ClimateFields& cf, int ground_y) noexcept {
    // High-mountain altitudinal belts (like real Earth!)
    const double eff_temp = cf.temp - std::max(0.0, double(ground_y - 110)) * 0.0024;
    if (ground_y >= 295 || (ground_y >= 225 && eff_temp < -0.24)) return Biome::glacier;
    if (ground_y >= 175) return Biome::alpine;

    if (eff_temp < -0.37) return Biome::tundra;
    if (eff_temp > 0.25 && cf.moist < -0.08) {
        return (cf.lith > 0.14) ? Biome::badlands : Biome::desert;
    }
    if (eff_temp < -0.07) return Biome::taiga;
    if (cf.moist > 0.33 && cf.uplift < 0.10) return Biome::wetland;
    if (eff_temp > 0.04 && cf.moist < -0.15) return Biome::steppe;
    if (cf.lith < -0.34 && cf.moist > -0.10) return Biome::karst;
    if (cf.moist > 0.14) return Biome::forest;
    if (cf.lith > 0.22 && cf.moist > -0.10) return Biome::birch_grove;
    return Biome::temperate;
}

} // namespace

EarthColumn sample_earth_column(TerrainVersion version, std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    if (version == TerrainVersion::realistic) {
        return sample_realistic_column(x, z, seed);
    }
    EarthColumn out{};
    if (version == TerrainVersion::legacy) {
        out.ground_y = height(x, z);
        out.biome = Biome::temperate;
        return out;
    }
    if (version != TerrainVersion::biomes) {
        out.ground_y = natural_height(x, z, seed);
        out.biome = Biome::temperate;
        return out;
    }
    const auto cf = sample_climate(x, z);
    const auto center = eval_earth_core(x, z, cf);
    const auto cf_px = sample_climate(x + 2, z);
    const auto cf_pz = sample_climate(x, z + 2);
    const double dhx = (eval_earth_core(x + 2, z, cf_px).h - center.h) * 0.5;
    const double dhz = (eval_earth_core(x, z + 2, cf_pz).h - center.h) * 0.5;
    const double grad = std::hypot(dhx, dhz);

    out.ground_y = static_cast<int>(center.h);
    out.water_y = center.water_y;
    out.biome = classify_earth_biome(cf, out.ground_y);
    out.slope = static_cast<std::uint8_t>(std::clamp(std::lround(grad * 4.0), 0L, 255L));
    out.flags = center.flags;
    if (grad >= 1.35) out.flags |= 8u; // sheer cliff face
    // In extreme polar glacier interiors, shallow tarns freeze solid into glacial blue ice.
    if (out.water_y > out.ground_y && out.biome == Biome::glacier && cf.temp < -0.52 &&
        !(out.flags & 1u) && (out.water_y - out.ground_y) <= 6) {
        out.ground_y = out.water_y;
        out.water_y = -1024;
        out.flags = static_cast<std::uint8_t>((out.flags & ~(2u | 32u)) | 64u);
    }
    out.lithology = static_cast<std::int8_t>(std::clamp(std::lround(cf.lith * 100.0), -100L, 100L));
    return out;
}

EarthColumn sample_earth_column_fast(TerrainVersion version, std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    if (version == TerrainVersion::realistic) {
        return sample_realistic_column_fast(x, z, seed);
    }
    EarthColumn out{};
    if (version == TerrainVersion::legacy) {
        out.ground_y = height(x, z);
        out.biome = Biome::temperate;
        return out;
    }
    if (version != TerrainVersion::biomes) {
        out.ground_y = natural_height(x, z, seed);
        out.biome = Biome::temperate;
        return out;
    }
    const auto cf = sample_climate(x, z);
    const auto center = eval_earth_core(x, z, cf);
    out.ground_y = static_cast<int>(center.h);
    out.water_y = center.water_y;
    out.biome = classify_earth_biome(cf, out.ground_y);
    out.flags = center.flags;
    out.slope = (center.flags & 8u) ? 7u : ((center.flags & 4u) ? 5u : (out.ground_y > 175 ? 5u : 1u));
    if (out.water_y > out.ground_y && out.biome == Biome::glacier && cf.temp < -0.52 &&
        !(out.flags & 1u) && (out.water_y - out.ground_y) <= 6) {
        out.ground_y = out.water_y;
        out.water_y = -1024;
        out.flags = static_cast<std::uint8_t>((out.flags & ~(2u | 32u)) | 64u);
    }
    out.lithology = static_cast<std::int8_t>(std::clamp(std::lround(cf.lith * 100.0), -100L, 100L));
    return out;
}

Voxel sample_earth_voxel(const EarthColumn& col, std::int64_t x, std::int64_t y, std::int64_t z,
                         bool surface_hint, std::uint64_t seed, TerrainVersion version) noexcept {
    if (version == TerrainVersion::realistic) {
        return sample_realistic_voxel(col, x, y, z, surface_hint, seed);
    }
    if (y > col.ground_y) {
        if (col.water_y > col.ground_y && y <= col.water_y) {
            return water;
        }
        return air;
    }
    // Deep planetary mantle below -144 is solid stone (matches uniform chunk < -160)
    if (y < -144) return stone;

    const std::int64_t depth = surface_hint ? std::int64_t{0} : (std::int64_t(col.ground_y) - y);
    const bool submerged = (col.water_y > col.ground_y);
    const bool shoreline = (!submerged && col.water_y >= col.ground_y - 2 && col.water_y > -900);
    if (depth > 52) return stone;

    const bool steep_cliff = (col.slope >= 6);    // >= 1.5 voxels/voxel rise -> bare rock cliff!
    const bool talus_slope = (!steep_cliff && col.slope >= 4); // scree / talus slope
    const std::uint64_t hmix = mix(static_cast<std::uint64_t>(x) ^ mix(static_cast<std::uint64_t>(z) + static_cast<std::uint64_t>(y * 131)));
    const int jitter = int(hmix & 7u);

    // Select regional bedrock lithology (depth 1..52)
    Voxel bedrock = stone;
    if (col.biome == Biome::badlands) {
        const int band = int(floor_div(y + (jitter >> 1), 4) % 5);
        bedrock = (band == 0 || band == 2) ? terracotta : (band == 4 ? clay : sandstone);
    } else if (col.biome == Biome::desert) {
        bedrock = sandstone;
    } else if (col.biome == Biome::karst || col.lithology < -32) {
        bedrock = (depth > 32 && (hmix & 3u) == 0) ? stone : limestone;
    } else if (col.biome == Biome::glacier || col.biome == Biome::alpine) {
        bedrock = (col.lithology > 25) ? basalt : (col.lithology < -10 ? granite : slate);
    } else if (col.lithology > 42) {
        bedrock = (depth > 16) ? basalt : granite;
    } else if (col.lithology > 14) {
        bedrock = granite;
    } else if (col.ground_y > 125) {
        bedrock = slate;
    }

    // Sheer cliffs & deep ravine walls expose stratified rock directly at the surface!
    if (steep_cliff && depth <= 14) {
        if (col.biome == Biome::badlands) {
            const int band = int((y + 512) % 7);
            return (band <= 2) ? terracotta : (band == 3 ? clay : sandstone);
        }
        if ((col.flags & 4u) && depth <= 3 && col.ground_y < 90) {
            return (y & 2) ? clay : gravel; // eroded ravine wall strata
        }
        return bedrock;
    }

    // Underwater riverbeds & lakebeds (alluvial silt, clay, sand & gravel bars)
    if (submerged) {
        const int wdepth = col.water_y - col.ground_y;
        if (depth <= 3) {
            if (col.biome == Biome::glacier) return ice;
            if (wdepth <= 2) return (jitter < 4) ? sand : gravel;
            if (col.flags & 1u) return (jitter < 3) ? gravel : (jitter < 6 ? silt : clay);
            return (wdepth >= 7) ? silt : clay;
        }
        if (depth <= 9) return clay;
        return bedrock;
    }

    // Beaches, river point-bars & lakeshores
    if (shoreline && depth <= 3) {
        if (col.biome == Biome::tundra || col.biome == Biome::glacier) return (jitter < 3) ? ice : gravel;
        if (col.biome == Biome::wetland) return (depth == 0 && jitter < 4) ? peat : silt;
        return (jitter < 5) ? sand : (jitter == 5 ? clay : gravel);
    }

    // Surface & shallow soil horizons by biome
    if (depth == 0) {
        switch (col.biome) {
        case Biome::glacier:
            return ((col.flags & 64u) || col.slope >= 4 || jitter < 3) ? ice : snow;
        case Biome::alpine:
            if (col.ground_y > 265) return (jitter < 5) ? snow : slate;
            if (talus_slope) return (jitter < 5) ? gravel : slate;
            return (jitter < 3) ? moss : (jitter < 5 ? grass : granite);
        case Biome::tundra:
            if (col.flags & 16u) return (jitter < 4) ? moss : peat;
            return (jitter == 0) ? moss : (jitter == 1 ? gravel : snow);
        case Biome::desert:
            return sand;
        case Biome::badlands:
            return (col.ground_y > 48 || talus_slope) ? terracotta : ((jitter < 4) ? sandstone : sand);
        case Biome::wetland:
            if (col.flags & 16u) return (jitter < 5) ? moss : peat;
            return (jitter < 4) ? peat : (jitter < 6 ? moss : grass);
        case Biome::taiga:
            if (talus_slope) return (jitter < 4) ? moss : granite;
            return (jitter < 3) ? podzol : (jitter < 5 ? moss : grass);
        case Biome::karst:
            if (col.flags & 32u) return (jitter < 4) ? limestone : moss;
            return (talus_slope && jitter < 5) ? limestone : grass;
        case Biome::steppe:
            if (talus_slope || (col.ground_y > 95 && jitter < 3)) return granite;
            return grass;
        case Biome::forest:
            if (col.flags & 16u) return moss;
            return (jitter == 0) ? podzol : (jitter == 1 ? moss : grass);
        case Biome::birch_grove:
        case Biome::temperate:
            if (col.flags & 32u) return (jitter < 3) ? clay : gravel;
            return grass;
        default:
            return bedrock;
        }
    }

    // Shallow subsurface soil horizons (depth 1..14)
    if (col.biome == Biome::glacier) {
        if (depth <= 4) return snow;
        if (depth <= 11) return ice;
        return bedrock;
    }
    if (col.biome == Biome::desert) {
        if (depth <= 6) return sand;
        if (depth <= 14) return sandstone;
        return bedrock;
    }
    if (col.biome == Biome::badlands) {
        const int band = int((y + 512) % 6);
        if (depth <= 16) return (band < 3) ? terracotta : (band == 3 ? clay : sandstone);
        return bedrock;
    }
    if (col.biome == Biome::wetland) {
        if (depth <= 4) return peat;
        if (depth <= 9) return silt;
        if (depth <= 14) return clay;
        return bedrock;
    }
    if (col.biome == Biome::alpine) {
        if (depth <= 4) return talus_slope ? gravel : dirt;
        return bedrock;
    }
    if (col.biome == Biome::tundra) {
        if (depth <= 3) return peat;
        if (depth <= 8) return gravel;
        return bedrock;
    }
    if (col.biome == Biome::karst) {
        if (depth <= 4) return dirt;
        return limestone;
    }
    if (talus_slope && depth <= 5) return gravel;
    if ((col.flags & 4u) && depth <= 5) return clay;
    if (depth <= 9) return (col.biome == Biome::taiga && depth <= 2) ? podzol : dirt;
    if (depth <= 13 && (hmix & 3u) == 0) return clay;
    return bedrock;
}

Biome biome_at(std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    return sample_earth_column(TerrainVersion::biomes, x, z, seed).biome;
}
Biome biome_at_3d(TerrainVersion version, std::uint64_t seed, Vec3 pos) noexcept {
    if (version == TerrainVersion::realistic) {
        return sample_realistic_biome_3d(pos, seed);
    }
    if (version == TerrainVersion::flat) {
        const auto col = sample_earth_column(TerrainVersion::flat, pos.x, pos.z, seed);
        const std::int64_t air_agl = pos.y - std::int64_t(col.ground_y);
        if (air_agl >= 24500) return Biome::stratosphere;
        if (air_agl >= 3200) return Biome::cloud_troposphere;
        const std::int64_t depth = std::int64_t(col.ground_y) - pos.y;
        if (depth > 48) {
            if (pos.y < -3150) return Biome::obsidian_abyss;
            if (pos.y < -1450) return Biome::basalt_depths;
            return Biome::limestone_caverns;
        }
        return Biome::temperate;
    }
    if (version == TerrainVersion::islands) {
        const auto col = sample_earth_column(TerrainVersion::islands, pos.x, pos.z, seed);
        const int surf_top = std::max(col.ground_y, col.water_y);
        const std::int64_t air_agl = pos.y - std::int64_t(surf_top);
        if (air_agl >= 24500) return Biome::stratosphere;
        if (air_agl >= 3200) return Biome::cloud_troposphere;
        const std::int64_t depth = std::int64_t(col.ground_y) - pos.y;
        if (depth > 48) {
            if (pos.y < -3150) return Biome::obsidian_abyss;
            if (pos.y < -1450) return Biome::basalt_depths;
            return (depth >= 300) ? Biome::flooded_aquifers : Biome::limestone_caverns;
        }
        return col.biome;
    }
    if (version == TerrainVersion::biomes) {
        const auto col = sample_earth_column(TerrainVersion::biomes, pos.x, pos.z, seed);
        const int surf_top = std::max(col.ground_y, col.water_y);
        const std::int64_t air_agl = pos.y - std::int64_t(surf_top);
        if (air_agl >= 24500) return Biome::stratosphere;
        if (air_agl >= 3200) return Biome::cloud_troposphere;

        const std::int64_t depth = std::int64_t(col.ground_y) - pos.y;
        if (depth > 48) {
            if (pos.y < -3150) return Biome::obsidian_abyss;
            if (pos.y < -1450) return Biome::basalt_depths;
            if (col.biome == Biome::glacier || col.biome == Biome::tundra) return Biome::ice_caverns;
            if (col.biome == Biome::wetland || col.biome == Biome::forest) return Biome::lush_caverns;
            if (col.biome == Biome::karst && depth >= 260) return Biome::dripstone_caverns;
            return Biome::limestone_caverns;
        }
        if (air_agl >= 240 && (col.biome == Biome::alpine || pos.y >= 420)) {
            return (pos.y >= 620) ? Biome::glacier : Biome::alpine;
        }
        return col.biome;
    }
    if (pos.y >= 24500) return Biome::stratosphere;
    if (pos.y >= 3200) return Biome::cloud_troposphere;
    return Biome::temperate;
}
std::array<float,3> biome_grass_tint(TerrainVersion version, std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    if(version == TerrainVersion::realistic) return realistic_grass_tint(x, z, seed);
    if(version == TerrainVersion::islands) return island_grass_tint(x, z, seed);
    if(version != TerrainVersion::biomes) return {1.0f, 1.0f, 1.0f};
    const auto cf = sample_climate(x, z);
    const double temperature = cf.temp, moisture = cf.moist;
    auto blend3=[](const std::array<float,3>& a, const std::array<float,3>& b, double w) noexcept {
        const float wf=static_cast<float>(w);
        return std::array<float,3>{
            a[0]+(b[0]-a[0])*wf,
            a[1]+(b[1]-a[1])*wf,
            a[2]+(b[2]-a[2])*wf
        };
    };
    constexpr std::array<float,3> c_temperate  {1.05f, 1.09f, 0.86f};
    constexpr std::array<float,3> c_birch      {1.00f, 1.16f, 0.80f};
    constexpr std::array<float,3> c_forest     {0.68f, 1.16f, 0.66f};
    constexpr std::array<float,3> c_wetland    {0.78f, 1.02f, 0.62f};
    constexpr std::array<float,3> c_steppe     {1.28f, 1.07f, 0.68f};
    constexpr std::array<float,3> c_desert     {1.45f, 1.00f, 0.60f};
    constexpr std::array<float,3> c_taiga      {0.66f, 0.88f, 1.19f};
    constexpr std::array<float,3> c_tundra     {0.97f, 0.85f, 1.12f};

    const double w_birch   = smooth_range(0.14, 0.30, cf.lith) * (1.0 - smooth_range(0.10, 0.20, moisture));
    const double w_forest  = smooth_range(0.09, 0.19, moisture);
    const double w_wetland = smooth_range(0.28, 0.40, moisture) * (1.0 - smooth_range(0.04, 0.16, cf.uplift));
    const double w_steppe  = smooth_range(0.00, 0.10, temperature) * (1.0 - smooth_range(-0.20, -0.10, moisture));
    const double w_desert  = smooth_range(0.20, 0.30, temperature) * (1.0 - smooth_range(-0.13, -0.04, moisture));
    const double w_taiga   = 1.0 - smooth_range(-0.12, -0.02, temperature);
    const double w_tundra  = 1.0 - smooth_range(-0.42, -0.32, temperature);

    auto c = blend3(c_temperate, c_birch, w_birch);
    c = blend3(c, c_forest, w_forest);
    c = blend3(c, c_wetland, w_wetland);
    c = blend3(c, c_steppe, w_steppe);
    c = blend3(c, c_desert, w_desert);
    c = blend3(c, c_taiga, w_taiga);
    c = blend3(c, c_tundra, w_tundra);
    return c;
}
int terrain_ground_height(TerrainVersion version, std::int64_t x, std::int64_t z, std::uint64_t seed) noexcept {
    if(version==TerrainVersion::legacy) return height(x,z);
    if(version==TerrainVersion::flat) return flat_ground_y;
    if(version==TerrainVersion::islands) {
        const auto ic=sample_island_column(x,z,seed);
        return ic.any() ? ic.highest_y() : -1024;
    }
    if(version==TerrainVersion::realistic) {
        return cached_realistic_column(
            std::clamp(x, -coordinate_limit, coordinate_limit - 1),
            std::clamp(z, -coordinate_limit, coordinate_limit - 1),
            seed).ground_y;
    }
    if(version==TerrainVersion::biomes) return sample_earth_column_fast(version,x,z,seed).ground_y;
    return natural_height(x,z,seed);
}
namespace {
struct ChunkEarthColumns {
    std::array<EarthColumn, chunk_edge * chunk_edge> cols{};
    int min_ground_y = 32767;
    int max_surf_y = -32768;
};
std::shared_ptr<const ChunkEarthColumns> cached_chunk_earth_columns(std::int64_t cx, std::int64_t cz) {
    struct LocalSlot {
        std::int64_t cx = 0x7fffffffffffffffLL, cz = 0x7fffffffffffffffLL;
        std::shared_ptr<const ChunkEarthColumns> value;
    };
    static thread_local std::array<LocalSlot, 8> tl_cache{};
    const std::uint64_t h = mix(static_cast<std::uint64_t>(cx) ^ mix(static_cast<std::uint64_t>(cz) + 0x517cc1b727220a95ULL));
    auto& tls = tl_cache[h & 7u];
    if (tls.value && tls.cx == cx && tls.cz == cz) return tls.value;

    struct Slot {
        std::int64_t cx = 0x7fffffffffffffffLL, cz = 0x7fffffffffffffffLL;
        std::shared_ptr<const ChunkEarthColumns> value;
    };
    struct Shard {
        std::mutex m;
        std::array<Slot, 64> slots{};
    };
    static std::array<Shard, 16> shards;
    auto& shard = shards[h & 15u];
    const std::size_t slot_idx = static_cast<std::size_t>((h >> 4) & 63u);
    {
        std::lock_guard<std::mutex> lock(shard.m);
        const auto& s = shard.slots[slot_idx];
        if (s.value && s.cx == cx && s.cz == cz) {
            tls = {cx, cz, s.value};
            return tls.value;
        }
    }

    struct GridNode {
        ClimateFields cf{};
        ElevationCore core{};
    };
    std::array<GridNode, 18 * 18> grid{};
    const std::int64_t wx0 = cx * chunk_edge;
    const std::int64_t wz0 = cz * chunk_edge;
    for (int iz = 0; iz < 18; ++iz) {
        for (int ix = 0; ix < 18; ++ix) {
            if (ix >= 16 && iz >= 16) continue;
            auto& g = grid[std::size_t(iz * 18 + ix)];
            g.cf = sample_climate(wx0 + ix, wz0 + iz);
            g.core = eval_earth_core(wx0 + ix, wz0 + iz, g.cf);
        }
    }

    auto built = std::make_shared<ChunkEarthColumns>();
    for (int lz = 0; lz < chunk_edge; ++lz) {
        for (int lx = 0; lx < chunk_edge; ++lx) {
            const auto& center_n = grid[std::size_t(lz * 18 + lx)];
            const auto& px_n     = grid[std::size_t(lz * 18 + (lx + 2))];
            const auto& pz_n     = grid[std::size_t((lz + 2) * 18 + lx)];
            const double dhx = (px_n.core.h - center_n.core.h) * 0.5;
            const double dhz = (pz_n.core.h - center_n.core.h) * 0.5;
            const double grad = std::hypot(dhx, dhz);

            EarthColumn out{};
            out.ground_y = static_cast<int>(center_n.core.h);
            out.water_y = center_n.core.water_y;
            out.biome = classify_earth_biome(center_n.cf, out.ground_y);
            out.slope = static_cast<std::uint8_t>(std::clamp(std::lround(grad * 4.0), 0L, 255L));
            out.flags = center_n.core.flags;
            if (grad >= 1.35) out.flags |= 8u;
            if (out.water_y > out.ground_y && out.biome == Biome::glacier && center_n.cf.temp < -0.52 &&
                !(out.flags & 1u) && (out.water_y - out.ground_y) <= 6) {
                out.ground_y = out.water_y;
                out.water_y = -1024;
                out.flags = static_cast<std::uint8_t>((out.flags & ~(2u | 32u)) | 64u);
            }
            out.lithology = static_cast<std::int8_t>(std::clamp(std::lround(center_n.cf.lith * 100.0), -100L, 100L));
            built->min_ground_y = std::min(built->min_ground_y, int(out.ground_y));
            built->max_surf_y = std::max({built->max_surf_y, int(out.ground_y), int(out.water_y)});
            built->cols[std::size_t(lz * chunk_edge + lx)] = out;
        }
    }

    {
        std::lock_guard<std::mutex> lock(shard.m);
        shard.slots[slot_idx] = {cx, cz, built};
    }
    tls = {cx, cz, built};
    return built;
}
EarthColumn cached_biomes_column(std::int64_t x, std::int64_t z) noexcept {
    const std::int64_t cx = floor_div(x, chunk_edge);
    const std::int64_t cz = floor_div(z, chunk_edge);
    const auto cec = cached_chunk_earth_columns(cx, cz);
    const int lx = int(x - cx * chunk_edge);
    const int lz = int(z - cz * chunk_edge);
    return cec->cols[std::size_t(lz * chunk_edge + lx)];
}
} // namespace
Voxel terrain_ground_voxel(TerrainVersion version, Biome biome, int ground_y, std::int64_t y, bool surface_cell) noexcept {
    if(version==TerrainVersion::legacy) {
        if(surface_cell) return grass;
        return ground_y-y<=15 ? dirt : stone;
    }
    if(version==TerrainVersion::flat) {
        return sample_flat_voxel(surface_cell ? flat_ground_y : y);
    }
    const auto depth = surface_cell ? std::int64_t{0} : std::max<std::int64_t>(1, ground_y - y);
    Voxel v = ground(ground_y - depth, ground_y);
    if(version==TerrainVersion::biomes || version==TerrainVersion::realistic) {
        EarthColumn col{};
        col.ground_y = ground_y;
        col.biome = biome;
        return sample_earth_voxel(col, 0, surface_cell ? ground_y : y, 0, surface_cell, 0, version);
    }
    return v;
}
namespace {
struct BiomeTreePlan {
    bool valid = false;
    int species = 0; // 0 oak, 1 birch, 2 maple, 3 spruce, 4 pine
    Biome biome = Biome::temperate;
    std::int64_t x = 0, z = 0;
    int ground_y = 0, base_y = 0;
    int height = 0;
    int trunks = 1;
    int posture = 0; // 0 very straight, 1 natural sway, 2 strongly curved / gnarled
    int crown_start = 0;
    double base_radius = 2.0;
    double crown_radius = 12.0;
    double main_lean_x = 0.0, main_lean_z = 0.0;
    double main_bow_x = 0.0, main_bow_z = 0.0;
    int bend_mode = 0; // 0 single C-arc, 1 S-bend
    bool dead = false;
    std::uint8_t crown_shape = 0;
    std::uint64_t detail_seed = 0;
    Voxel bark = oak_bark, wood = oak_wood, leaves = oak_leaves;
};

BiomeTreePlan plan_biome_tree(std::int64_t gx, std::int64_t gz,
                              std::uint64_t wseed = 0,
                              TerrainVersion version = TerrainVersion::biomes) noexcept {
    BiomeTreePlan out{};
    const bool is_real = (version == TerrainVersion::realistic);
    const std::uint64_t sm = is_real ? mix(wseed ^ 0x517cc1b727220a95ULL) : 0ULL;
    auto seed = mix(std::uint64_t(gx) ^ mix(std::uint64_t(gz) + (781ULL ^ sm)));
    auto rnd = [&] { seed = mix(seed); return double(seed % 1000000) / 1000000.0; };
    const double xx = double(gx * 80) + 16.0 + rnd() * 48.0;
    const double zz = double(gz * 80) + 16.0 + rnd() * 48.0;
    const double r_spawn = rnd();
    if ((std::abs(xx) < 105.0 && std::abs(zz) < 105.0) || r_spawn < 0.2 ||
        xx < -coordinate_limit + 72 || xx >= coordinate_limit - 72 ||
        zz < -coordinate_limit + 72 || zz >= coordinate_limit - 72) {
        return out;
    }
    const auto x = std::int64_t(std::floor(xx)), z = std::int64_t(std::floor(zz));
    EarthColumn col{};
    if (is_real) {
        if (!probe_cached_realistic_column(x, z, wseed, col)) {
            int rgy = 0, rwy = 0;
            sample_realistic_heights_only(x, z, wseed, rgy, rwy);
            if (rwy > rgy || rgy < -48 || rgy > 11800) return out;
            col = sample_realistic_column(x, z, wseed);
        }
    } else {
        col = sample_earth_column(version, x, z, wseed);
    }
    const int ground_y = col.ground_y;
    const int max_tree_elev = is_real ? 11800 : 240;
    const int max_tree_slope = is_real ? 8 : 5;
    // Never spawn underwater, above alpine treeline, or on sheer cliffs / water edges.
    if (col.water_y > ground_y || ground_y < -48 || ground_y > max_tree_elev || int(col.slope) >= max_tree_slope) return out;

    auto biome = col.biome;
    const auto choice = mix(std::uint64_t(gx) ^ mix(std::uint64_t(gz) + (11233ULL ^ sm)));
    if (biome == Biome::glacier) return out;
    if (!is_real) {
        if (biome == Biome::desert) return out;
        if (biome == Biome::badlands && choice % 16 != 0) return out;
        if (biome == Biome::tundra && choice % 5 != 0) return out;
        if (biome == Biome::alpine && (ground_y > 220 || choice % 3 != 0)) return out;
        if (biome == Biome::steppe && choice % 6 != 0) return out;
        if (biome == Biome::wetland && choice % 3 == 0) return out;
    } else {
        auto tree_permille = [](Biome b, int gy) noexcept -> unsigned {
            switch (b) {
                case Biome::glacier:             return 0u;
                case Biome::desert:
                case Biome::red_desert:          return 36u;
                case Biome::volcanic_wastes:     return 55u;
                case Biome::badlands:            return 72u;
                case Biome::steppe:              return 165u;
                case Biome::tundra:              return 200u;
                case Biome::shrubland:           return 250u;
                case Biome::savanna:             return 333u;
                case Biome::alpine:              return (gy > 11200) ? 0u : 333u;
                case Biome::wetland:             return 667u;
                case Biome::dead_forest:         return 800u;
                default:                         return 1000u;
            }
        };
        const auto c_px = cached_realistic_column(std::clamp(x + 56, -coordinate_limit, coordinate_limit - 1), z, wseed);
        const auto c_mx = cached_realistic_column(std::clamp(x - 56, -coordinate_limit, coordinate_limit - 1), z, wseed);
        const auto c_pz = cached_realistic_column(x, std::clamp(z + 56, -coordinate_limit, coordinate_limit - 1), wseed);
        const auto c_mz = cached_realistic_column(x, std::clamp(z - 56, -coordinate_limit, coordinate_limit - 1), wseed);
        const unsigned p_center = tree_permille(biome, ground_y);
        const unsigned p_blend = (2u * p_center +
                                  tree_permille(c_px.biome, c_px.ground_y) +
                                  tree_permille(c_mx.biome, c_mx.ground_y) +
                                  tree_permille(c_pz.biome, c_pz.ground_y) +
                                  tree_permille(c_mz.biome, c_mz.ground_y)) / 6u;
        if (unsigned(choice % 1000u) >= p_blend) return out;

        // Smooth species intergradation across forest/woodland ecotones:
        if (((choice >> 20) % 100u) < 36u) {
            const std::array<Biome, 4> nb = {c_px.biome, c_mx.biome, c_pz.biome, c_mz.biome};
            const Biome cand = nb[std::size_t((choice >> 28) & 3u)];
            if (cand != biome && tree_permille(cand, ground_y) >= 165u) {
                biome = cand;
            }
        }
    }

    {
        auto sample_foot_heights = [&](std::int64_t sx, std::int64_t sz, int& gy, int& wy) noexcept {
            if (is_real) {
                sample_realistic_heights_only(sx, sz, wseed, gy, wy);
            } else {
                const auto c = sample_earth_column(version, sx, sz, wseed);
                gy = c.ground_y;
                wy = c.water_y;
            }
        };
        int nx_gy = 0, nx_wy = 0, px_gy = 0, px_wy = 0;
        sample_foot_heights(x - 4, z, nx_gy, nx_wy);
        if (nx_wy > nx_gy) return out;
        sample_foot_heights(x + 4, z, px_gy, px_wy);
        if (px_wy > px_gy) return out;
        const int max_foot_diff = is_real ? 14 : 9;
        if (std::abs(px_gy - nx_gy) > max_foot_diff) return out;
        int nz_gy = 0, nz_wy = 0, pz_gy = 0, pz_wy = 0;
        sample_foot_heights(x, z - 4, nz_gy, nz_wy);
        if (nz_wy > nz_gy) return out;
        sample_foot_heights(x, z + 4, pz_gy, pz_wy);
        if (pz_wy > pz_gy || std::abs(pz_gy - nz_gy) > max_foot_diff) return out;

        // Canopy cliff-clearance & solid cave-roof check in realistic mode:
        // prevent wide crowns from growing into sheer rock walls AND never spawn floating trees over cave portals!
        if (is_real) {
            int cx_neg = 0, cx_pos = 0, cz_neg = 0, cz_pos = 0, dummy_w = 0;
            sample_foot_heights(x - 18, z, cx_neg, dummy_w);
            sample_foot_heights(x + 18, z, cx_pos, dummy_w);
            sample_foot_heights(x, z - 18, cz_neg, dummy_w);
            sample_foot_heights(x, z + 18, cz_pos, dummy_w);
            const int max_wall_rise = 34;
            if (cx_neg - ground_y > max_wall_rise || cx_pos - ground_y > max_wall_rise ||
                cz_neg - ground_y > max_wall_rise || cz_pos - ground_y > max_wall_rise) {
                return out;
            }
            auto has_solid_terrain = [&](std::int64_t rx, int ry, std::int64_t rz) noexcept {
                const auto rcol = cached_realistic_column(
                    std::clamp(rx, -coordinate_limit, coordinate_limit - 1),
                    std::clamp(rz, -coordinate_limit, coordinate_limit - 1), wseed);
                return is_solid_material(sample_realistic_voxel(rcol, rx, ry, rz, false, wseed));
            };
            if (!has_solid_terrain(x, ground_y, z) ||
                !has_solid_terrain(x, ground_y - 3, z) ||
                !has_solid_terrain(x - 4, nx_gy, z) ||
                !has_solid_terrain(x + 4, px_gy, z) ||
                !has_solid_terrain(x, nz_gy, z - 4) ||
                !has_solid_terrain(x, pz_gy, z + 4)) {
                return out;
            }
        }
    }

    int species = 0;
    bool is_dead = false;
    if (!is_real) {
        if (biome == Biome::taiga) species = (choice % 5 == 0 ? 1 : choice % 2 ? 3 : 4);
        else if (biome == Biome::tundra) species = 3;
        else if (biome == Biome::alpine) species = (choice % 3 == 0 ? 4 : 3);
        else if (biome == Biome::badlands) species = 4;
        else if (biome == Biome::steppe) species = (choice % 3 == 0 ? 1 : 4);
        else if (biome == Biome::birch_grove) { int n = int(choice % 10); species = n < 7 ? 1 : (n < 9 ? 2 : 0); }
        else if (biome == Biome::wetland) { int n = int(choice % 6); species = n < 3 ? 1 : (n < 5 ? 0 : 3); }
        else if (biome == Biome::karst) { int n = int(choice % 7); species = n < 3 ? 0 : (n < 5 ? 2 : 4); }
        else { int n = int(choice % 9); species = n < 3 ? 0 : n < 5 ? 1 : n < 7 ? 2 : n == 7 ? 4 : 3; }
    } else {
        const unsigned r100 = unsigned((choice >> 12) % 100u);
        switch (biome) {
            case Biome::savanna:
                species = (r100 < 68) ? 6 : ((r100 < 88) ? 12 : 0); // umbrella acacia + baobab + dry oak
                break;
            case Biome::tropical_rainforest:
                species = (r100 < 72) ? 9 : ((r100 < 88) ? 11 : 5); // giant jungle kapok + palms + riverside willow
                break;
            case Biome::redwood_forest:
                species = (r100 < 72) ? 7 : ((r100 < 90) ? 3 : 4);  // towering coast redwood + spruce + pine
                break;
            case Biome::cherry_blossom_grove:
                species = (r100 < 74) ? 8 : ((r100 < 88) ? 2 : 1);  // sakura cherry + maple + birch
                break;
            case Biome::larch_taiga:
                species = (r100 < 68) ? 10 : ((r100 < 88) ? 3 : 1); // golden larch + spruce + birch
                break;
            case Biome::willow_fen:
                species = (r100 < 72) ? 5 : ((r100 < 88) ? 1 : 0);  // weeping willow + birch + swamp oak
                break;
            case Biome::oasis:
                species = (r100 < 78) ? 11 : ((r100 < 92) ? 6 : 5); // date palm + acacia + willow
                break;
            case Biome::autumn_woodland:
                species = (r100 < 52) ? 2 : ((r100 < 78) ? 1 : ((r100 < 92) ? 10 : 0)); // crimson maple + birch + golden larch + oak
                break;
            case Biome::shrubland:
                species = (r100 < 45) ? 13 : ((r100 < 78) ? 6 : 4); // columnar cypress + scrub acacia + pine
                break;
            case Biome::dead_forest:
                species = (r100 < 40) ? 0 : ((r100 < 75) ? 4 : 3);
                break;
            case Biome::volcanic_wastes:
            case Biome::desert:
            case Biome::red_desert:
                species = (r100 < 55) ? 6 : 4;
                break;
            case Biome::taiga:
                species = (r100 < 15) ? 1 : ((r100 < 28) ? 10 : ((r100 < 66) ? 3 : 4));
                break;
            case Biome::tundra:
                species = (r100 < 35) ? 10 : 3;
                break;
            case Biome::alpine:
                species = (r100 < 30) ? 10 : ((r100 < 60) ? 4 : 3);
                break;
            case Biome::badlands:
                species = (r100 < 50) ? 4 : 6;
                break;
            case Biome::steppe:
                species = (r100 < 30) ? 1 : ((r100 < 65) ? 4 : 13);
                break;
            case Biome::birch_grove:
                species = (r100 < 68) ? 1 : ((r100 < 84) ? 2 : ((r100 < 93) ? 8 : 0));
                break;
            case Biome::wetland:
                species = (r100 < 46) ? 5 : ((r100 < 72) ? 1 : ((r100 < 88) ? 0 : 3));
                break;
            case Biome::karst:
                species = (r100 < 32) ? 0 : ((r100 < 54) ? 2 : ((r100 < 76) ? 13 : 4));
                break;
            default: {
                species = (r100 < 28) ? 0 : ((r100 < 48) ? 1 : ((r100 < 66) ? 2 :
                          ((r100 < 76) ? 4 : ((r100 < 85) ? 3 : ((r100 < 93) ? 5 : 8)))));
                break;
            }
        }

        // Conditional leafless deadwood snags driven by climate, drought, volcanism, waterlogging & treeline stress:
        const unsigned dead_roll = unsigned((mix(choice ^ 0xDEAD5EEDULL) >> 16) % 1000u);
        unsigned dead_permille = 32u; // ~3.2% natural ancient forest snags
        if (biome == Biome::dead_forest) dead_permille = 880u;
        else if (biome == Biome::volcanic_wastes || biome == Biome::desert || biome == Biome::red_desert) dead_permille = 1000u;
        else if (biome == Biome::badlands) dead_permille = 560u;
        else if (biome == Biome::tundra || (biome == Biome::alpine && ground_y > 8600)) dead_permille = 92u;
        else if (biome == Biome::savanna || biome == Biome::steppe || biome == Biome::shrubland) dead_permille = 120u;
        else if (biome == Biome::wetland || biome == Biome::willow_fen) dead_permille = 105u;
        else if (biome == Biome::oasis || biome == Biome::cherry_blossom_grove) dead_permille = 12u;
        is_dead = (dead_roll < dead_permille);
    }

    std::uint64_t tseed = mix(seed ^ 0xd6e8feb86659fd93ULL);
    auto trnd = [&] { tseed = mix(tseed); return double(tseed % 1000000) / 1000000.0; };

    const double u_size = trnd();
    const double u_inner = trnd();
    int h = 56;
    if (species == 7) {
        // Giant Coast Redwood: towering cathedrals up to ~18.5 m!
        if (u_size < 0.18) h = 48 + int(u_inner * 28.0);
        else if (u_size < 0.56) h = 88 + int(u_inner * 42.0);
        else h = 132 + int(u_inner * 52.0); // 132..184
    } else if (species == 9) {
        // Tropical Emergent Kapok / Jungle tree:
        if (u_size < 0.22) h = 36 + int(u_inner * 24.0);
        else if (u_size < 0.65) h = 68 + int(u_inner * 38.0);
        else h = 108 + int(u_inner * 54.0); // 108..162
    } else if (species == 11) {
        // Oasis Date Palm: graceful curved trunk 3.5..9.5 m
        h = 34 + int((u_size * 0.65 + u_inner * 0.35) * 58.0);
    } else if (species == 12) {
        // Savanna Baobab: thick bottle trunk 4.2..9.8 m
        h = 42 + int((u_size * 0.6 + u_inner * 0.4) * 56.0);
    } else if (species == 13) {
        // Columnar Cypress: slender spire 3.6..11.2 m
        h = 36 + int((u_size * 0.7 + u_inner * 0.3) * 76.0);
    } else if (species == 6) {
        // Umbrella Acacia: 2.8..7.8 m wide flat-topped savanna crown
        h = 28 + int((u_size * 0.6 + u_inner * 0.4) * 50.0);
    } else if (biome == Biome::tundra || biome == Biome::alpine || biome == Biome::badlands ||
               biome == Biome::desert || biome == Biome::red_desert || biome == Biome::volcanic_wastes) {
        if (u_size < 0.45) h = 16 + int(u_inner * 11.0);      // 16..26 (human-height tundra/alpine sapling)
        else if (u_size < 0.84) h = 27 + int(u_inner * 17.0); // 27..43
        else h = 44 + int(u_inner * 17.0);                    // 44..60
    } else if (biome == Biome::steppe || biome == Biome::shrubland) {
        if (u_size < 0.42) h = 18 + int(u_inner * 14.0);
        else h = 33 + int(u_inner * 28.0);
    } else {
        if (u_size < 0.17) {
            h = 16 + int(u_inner * 11.0); // 16..26 (tiny human-sized sapling, all species)
        } else if (u_size < 0.37) {
            h = 28 + int(u_inner * 19.0); // 28..46 (young understory tree)
        } else if (u_size < 0.70) {
            h = 50 + int(u_inner * 30.0); // 50..79 (mature forest tree)
        } else if (u_size < 0.89) {
            h = 81 + int(u_inner * 33.0); // 81..113 (tall canopy tree)
        } else {
            // Colossal ancient giant (cathedral spruces, pines, oaks, birches, maples, larches, willows, cherries)
            if (species == 3 || species == 4 || species == 10) h = 118 + int(u_inner * 41.0); // 118..158
            else h = 112 + int(u_inner * 35.0);                                              // 112..146
        }
    }
    if (is_dead) {
        // Broken weathered snags are slightly shorter than living crowns:
        h = std::max(16, int(std::lround(double(h) * (0.68 + 0.24 * u_inner))));
    }
    if (is_real) {
        const int max_h_cap = (species == 7) ? 186 : ((species == 9) ? 164 : 158);
        // Natural subalpine treeline taper from 1,000 m up to 1,850 m:
        if (ground_y > 10000) {
            const double taper = std::clamp(1.0 - double(ground_y - 10000) / 9500.0, 0.18, 1.0);
            h = int(std::lround(double(h) * taper));
        }
        h = std::clamp(h, 16, max_h_cap);
    } else {
        const double r_origin = std::hypot(double(x), double(z));
        const int sky_cap = (r_origin < 1120.0) ? 176 : 446;
        h = std::clamp(std::min(h, sky_cap - (ground_y + 1)), 16, 158);
    }

    const double u_trunks = trnd();
    const double u_trunks2 = trnd();
    int trunks = 1;
    if (h >= 21 && species != 7 && species != 11 && species != 12 && species != 13) {
        double multi_prob = 0.24;
        if (species == 1 || species == 6 || species == 8) multi_prob = 0.42; // birch, acacia, cherry fork often
        else if (species == 5) multi_prob = 0.38;                            // willow multi-stem
        else if (species == 0 || species == 2) multi_prob = 0.32;            // oak / maple
        else if (species == 4 || species == 9) multi_prob = 0.24;            // pine / jungle
        else multi_prob = 0.19;                                              // spruce / larch
        if (h < 30) multi_prob *= 0.55;
        if (u_trunks < multi_prob) trunks = (u_trunks2 < 0.30 && h >= 28) ? 3 : 2;
    }

    const double u_posture = trnd();
    int posture = 1;
    if (species == 7 || species == 13) {
        posture = (u_posture < 0.78) ? 0 : 1; // redwoods & cypresses stand straight and tall
    } else if (species == 11 || species == 6 || species == 5 || species == 8) {
        posture = (u_posture < 0.12) ? 0 : ((u_posture < 0.48) ? 1 : 2); // palms, acacias, willows, cherries arch gracefully
    } else if (species == 3 || species == 10) {
        posture = (biome == Biome::tundra)
            ? (u_posture < 0.25 ? 0 : (u_posture < 0.60 ? 1 : 2))
            : (u_posture < 0.46 ? 0 : (u_posture < 0.80 ? 1 : 2));
    } else if (species == 4 || species == 0 || species == 12) {
        posture = u_posture < 0.24 ? 0 : (u_posture < 0.62 ? 1 : 2);
    } else {
        posture = u_posture < 0.30 ? 0 : (u_posture < 0.72 ? 1 : 2);
    }

    constexpr double tau = 6.283185307179586;
    double lean_ang = trnd() * tau;
    const double bow_ang = lean_ang + (trnd() < 0.5 ? 1.25 : -1.25) + (trnd() - 0.5) * 0.6;
    double lean_mag = 0.0, bow_mag = 0.0;
    if (posture == 0) {
        lean_mag = (trnd() < 0.55) ? 0.0 : std::min(1.2, h * 0.015);
        bow_mag = 0.0;
    } else if (posture == 1) {
        lean_mag = std::clamp(h * (0.045 + 0.055 * trnd()), 1.0, 9.0);
        bow_mag = std::clamp(h * (0.020 + 0.035 * trnd()), 0.6, 5.0);
    } else {
        lean_mag = std::clamp(h * (0.12 + 0.14 * trnd()), 3.0, 16.5);
        bow_mag = std::clamp(h * (0.06 + 0.09 * trnd()), 2.0, 10.5);
    }
    if (lean_mag > 3.5) {
        const double cell_cx = double(gx * 80) + 39.5;
        const double cell_cz = double(gz * 80) + 39.5;
        if (std::cos(lean_ang) * (cell_cx - double(x)) + std::sin(lean_ang) * (cell_cz - double(z)) < -4.0) {
            lean_ang += 3.141592653589793;
        }
    }
    const int bend_mode = (posture == 2 && trnd() < 0.44) ? 1 : 0;

    double base_r = 1.0;
    if (h < 27) base_r = 0.85 + (h - 16) * 0.05;
    else if (h < 48) base_r = 1.35 + (h - 27) * 0.036;
    else if (h < 82) base_r = 2.10 + (h - 48) * 0.028;
    else if (h < 115) base_r = 3.05 + (h - 82) * 0.022;
    else base_r = 3.75 + (h - 115) * 0.014;
    if (species == 12) base_r = std::clamp(base_r * 1.68 + 0.9, 2.4, 4.65); // bottle-trunk baobab
    else if (species == 7) base_r = std::clamp(base_r * 1.28, 1.8, 4.55);   // massive redwood trunk
    else if (species == 9) base_r *= 1.18;                                  // buttressed jungle trunk
    else if (species == 0 || species == 5) base_r *= 1.12;                  // stout oak & willow
    else if (species == 1 || species == 11 || species == 13) base_r *= 0.80;// slender birch, palm, cypress
    else if (species == 3 || species == 10) base_r *= 0.90;                 // spruce & larch
    if (trunks == 2) base_r *= 0.82;
    else if (trunks >= 3) base_r *= 0.72;
    if (is_dead) {
        // Ancient weathered snags have broken storm-snapped tops and sturdy flared root collars
        h = std::max(14, int(std::llround(double(h) * (0.72 + 0.16 * trnd()))));
        base_r = std::max(base_r * 1.15, 1.15);
    }
    base_r = std::clamp(base_r, 0.80, 4.65);

    int crown_start = int(h * 0.38);
    double crown_r = 12.0;
    std::uint8_t crown_shape = 0;
    if (species == 3 || species == 10) {
        crown_start = std::max(3, int(h * (0.17 + 0.07 * trnd())));
        crown_r = std::clamp(2.5 + h * 0.195, 3.2, 24.0);
        crown_shape = 1;
    } else if (species == 7) {
        crown_start = std::max(12, int(h * (0.38 + 0.12 * trnd())));
        crown_r = std::clamp(4.0 + h * 0.155, 5.0, 24.0);
        crown_shape = 1;
    } else if (species == 13) {
        crown_start = std::max(3, int(h * 0.16));
        crown_r = std::clamp(2.0 + h * 0.085, 2.4, 9.5);
        crown_shape = 5;
    } else if (species == 4) {
        crown_start = std::max(5, int(h * (h < 32 ? 0.38 : (0.50 + 0.14 * trnd()))));
        crown_r = std::clamp(2.8 + h * 0.175, 3.5, 22.5);
        crown_shape = 2;
    } else if (species == 6) {
        crown_start = std::max(6, int(h * (0.56 + 0.12 * trnd())));
        crown_r = std::clamp(4.5 + h * 0.28, 5.5, 26.0);
        crown_shape = 2;
    } else if (species == 11) {
        crown_start = std::max(6, h - 8);
        crown_r = std::clamp(5.0 + h * 0.17, 6.0, 18.0);
        crown_shape = 4;
    } else if (species == 5) {
        crown_start = std::max(4, int(h * 0.26));
        crown_r = std::clamp(4.0 + h * 0.26, 5.0, 26.0);
        crown_shape = 3;
    } else if (species == 9 || species == 12) {
        crown_start = std::max(8, int(h * 0.56));
        crown_r = std::clamp(5.0 + h * 0.23, 6.0, 27.5);
        crown_shape = 2;
    } else {
        crown_start = std::max(4, int(h * (0.33 + 0.11 * trnd())));
        const double width_factor = (species == 0 || species == 8) ? 0.27 : (species == 2 ? 0.24 : 0.20);
        crown_r = std::clamp(3.2 + h * width_factor, 4.0, 27.0);
        crown_shape = 0;
    }
    if (trunks > 1) crown_r = std::min(29.0, crown_r + (trunks - 1) * std::min(3.5, h * 0.05));
    if (is_dead) crown_r = std::max(3.0, crown_r * 0.62);

    out.valid = true;
    out.species = species;
    out.biome = biome;
    out.x = x; out.z = z;
    out.ground_y = ground_y;
    out.base_y = ground_y + 1;
    out.height = h;
    out.trunks = trunks;
    out.posture = posture;
    out.crown_start = crown_start;
    out.base_radius = base_r;
    out.crown_radius = crown_r;
    out.main_lean_x = std::cos(lean_ang) * lean_mag;
    out.main_lean_z = std::sin(lean_ang) * lean_mag;
    out.main_bow_x = std::cos(bow_ang) * bow_mag;
    out.main_bow_z = std::sin(bow_ang) * bow_mag;
    out.bend_mode = bend_mode;
    out.dead = is_dead;
    out.crown_shape = crown_shape;
    out.detail_seed = tseed;
    if (is_dead) {
        out.bark = dead_bark;
        out.wood = dead_wood;
        out.leaves = air;
    } else {
        switch (species) {
            case 0:  out.bark = oak_bark;     out.wood = oak_wood;     out.leaves = oak_leaves;     break;
            case 1:  out.bark = birch_bark;   out.wood = birch_wood;   out.leaves = birch_leaves;   break;
            case 2:  out.bark = maple_bark;   out.wood = maple_wood;   out.leaves = maple_leaves;   break;
            case 3:  out.bark = spruce_bark;  out.wood = spruce_wood;  out.leaves = spruce_leaves;  break;
            case 4:  out.bark = pine_bark;    out.wood = pine_wood;    out.leaves = pine_leaves;    break;
            case 5:  out.bark = willow_bark;  out.wood = willow_wood;  out.leaves = willow_leaves;  break;
            case 6:  out.bark = acacia_bark;  out.wood = acacia_wood;  out.leaves = acacia_leaves;  break;
            case 7:  out.bark = redwood_bark; out.wood = redwood_wood; out.leaves = redwood_leaves; break;
            case 8:  out.bark = cherry_bark;  out.wood = cherry_wood;  out.leaves = cherry_leaves;  break;
            case 9:  out.bark = jungle_bark;  out.wood = jungle_wood;  out.leaves = jungle_leaves;  break;
            case 10: out.bark = spruce_bark;  out.wood = spruce_wood;  out.leaves = larch_leaves;   break;
            case 11: out.bark = jungle_bark;  out.wood = jungle_wood;  out.leaves = jungle_leaves;  break;
            case 12: out.bark = acacia_bark;  out.wood = acacia_wood;  out.leaves = acacia_leaves;  break;
            case 13: out.bark = pine_bark;    out.wood = pine_wood;    out.leaves = spruce_leaves;  break;
            default: out.bark = oak_bark;     out.wood = oak_wood;     out.leaves = oak_leaves;     break;
        }
    }
    return out;
}
} // namespace

std::shared_ptr<const OrganicTree> cached_world_tree(TerrainVersion version, std::int64_t gx, std::int64_t gz, std::uint64_t wseed) {
    if(version<TerrainVersion::organic || version==TerrainVersion::flat) return {};
    if(version==TerrainVersion::islands) {
        auto t=cached_island_tree(gx,gz,wseed);
        return (t && !t->blocks.empty()) ? t : std::shared_ptr<const OrganicTree>{};
    }
    if(version==TerrainVersion::biomes || version==TerrainVersion::realistic) {
        if(!describe_world_tree(version,gx,gz,wseed).valid) return {};
        return cached_organic(gx,gz,true,false,true,wseed,version);
    }
    const std::uint64_t sm = wseed == 0 ? 0ULL : mix(wseed ^ 0xA5A5F0F012345678ULL);
    const auto seed_base=mix(std::uint64_t(gx)^mix(std::uint64_t(gz)+(781ULL^sm)));
    auto s1=mix(seed_base); double xx=double(gx*80)+12+double(s1%1000000)/1000000.0*56;
    auto s2=mix(s1); double zz=double(gz*80)+12+double(s2%1000000)/1000000.0*56;
    auto s3=mix(s2); double r3=double(s3%1000000)/1000000.0;
    const bool expanded=version!=TerrainVersion::organic;
    if((std::abs(xx)<105 && std::abs(zz)<105) || (!expanded && (xx<-470 || xx>470 || zz<-470 || zz>470)) || r3<0.2) return {};
    if(version>=TerrainVersion::canopy && (xx<-coordinate_limit+56.0 || xx>=coordinate_limit-56.0 || zz<-coordinate_limit+56.0 || zz>=coordinate_limit-56.0)) return {};
    return cached_organic(gx,gz,expanded,version==TerrainVersion::canopy,false,wseed,version);
}
DistantTreeSummary describe_world_tree(TerrainVersion version, std::int64_t gx, std::int64_t gz, std::uint64_t wseed) noexcept {
    if(version==TerrainVersion::legacy || version==TerrainVersion::flat) return {};
    struct TreeSummaryEntry {
        std::int64_t gx = 0x7fffffffffffffffLL;
        std::int64_t gz = 0x7fffffffffffffffLL;
        int ver = -1;
        std::uint64_t seed = 0;
        DistantTreeSummary summary{};
    };
    const int ver_id = static_cast<int>(version);
    thread_local std::array<TreeSummaryEntry, 16> tls_trees{};
    thread_local unsigned tls_hand = 0;
    for(const auto& e : tls_trees) {
        if(e.ver == ver_id && e.gx == gx && e.gz == gz && e.seed == wseed) return e.summary;
    }
    struct Shard {
        std::mutex m;
        std::array<TreeSummaryEntry, 256> slots{};
        std::array<std::uint8_t, 64> hands{};
    };
    static std::array<Shard, 64> shards;
    const std::uint64_t h = mix(static_cast<std::uint64_t>(gx) ^
                                mix(static_cast<std::uint64_t>(gz) + static_cast<std::uint64_t>(ver_id) * 0x9E3779B1u) ^
                                wseed);
    auto& shard = shards[h & 63u];
    const std::size_t set_idx = static_cast<std::size_t>((h >> 6) & 63u);
    const std::size_t base_slot = set_idx * 4u;
    {
        std::lock_guard lock(shard.m);
        for(std::size_t w = 0; w < 4u; ++w) {
            const auto& s = shard.slots[base_slot + w];
            if(s.ver == ver_id && s.gx == gx && s.gz == gz && s.seed == wseed) {
                tls_trees[tls_hand++ & 15u] = s;
                return s.summary;
            }
        }
    }

    auto compute_uncached = [&]() noexcept -> DistantTreeSummary {
        DistantTreeSummary out{};
        if(version==TerrainVersion::islands) return describe_island_tree(gx,gz,wseed);
        if(version==TerrainVersion::biomes || version==TerrainVersion::realistic) {
            const auto plan=plan_biome_tree(gx,gz,wseed,version);
            if(!plan.valid) return out;
            out.valid=true;
            out.conical=(plan.species==3 || plan.species==4 || plan.species==7 || plan.species==10 || plan.species==13);
            out.dead=plan.dead;
            out.crown_shape=plan.crown_shape;
            out.x=plan.x; out.base_y=plan.base_y; out.z=plan.z;
            out.height=plan.height;
            out.crown_start=plan.crown_start;
            out.crown_radius=plan.crown_radius;
            out.trunk_radius=plan.base_radius+(plan.trunks>1?1.0:0.0);
            out.lean_x=plan.main_lean_x;
            out.lean_z=plan.main_lean_z;
            out.bark=plan.bark;
            out.leaves=plan.leaves;
            return out;
        }
        const std::uint64_t sm = wseed == 0 ? 0ULL : mix(wseed ^ 0xA5A5F0F012345678ULL);
        auto seed=mix(std::uint64_t(gx)^mix(std::uint64_t(gz)+(781ULL^sm)));
        auto rnd=[&] {seed=mix(seed);return double(seed%1000000)/1000000.0;};
        const double xx=double(gx*80)+12+rnd()*56, zz=double(gz*80)+12+rnd()*56;
        if(version==TerrainVersion::natural || version==TerrainVersion::leafy) {
            const auto ix=std::int64_t(xx), iz=std::int64_t(zz);
            if((std::abs(xx)<105 && std::abs(zz)<105) || xx<-500 || xx>500 || zz<-500 || zz>500 || rnd()<0.2) return out;
            const int by=natural_height(ix,iz,wseed)+1;
            if(by<-11 || by>22) return out;
            out.valid=true; out.x=ix; out.base_y=by; out.z=iz;
            out.height=48+int(rnd()*35); out.trunk_radius=2.3+rnd()*1.6;
            out.crown_start=int(out.height*0.42); out.crown_radius=18.5;
            return out;
        }
        const bool expanded=version!=TerrainVersion::organic;
        const bool fuller=version==TerrainVersion::canopy;
        if((std::abs(xx)<105 && std::abs(zz)<105) || (!expanded && (xx<-470 || xx>470 || zz<-470 || zz>470)) || rnd()<0.2) return out;
        if(fuller && (xx<-coordinate_limit+56 || xx>=coordinate_limit-56 || zz<-coordinate_limit+56 || zz>=coordinate_limit-56)) return out;
        const auto x=std::int64_t(std::floor(xx)), z=std::int64_t(std::floor(zz));
        const int ground_y=natural_height(x,z,wseed);
        if(ground_y<-11 || ground_y>=22) return out;
        out.valid=true; out.x=x; out.base_y=ground_y+1; out.z=z;
        const int trunks=rnd()<0.28 ? (rnd()<0.2 ? 3 : 2) : 1;
        out.height=51+int(rnd()*28);
        out.crown_start=int(out.height*0.38);
        out.crown_radius=fuller ? 19.0 : 16.5;
        out.trunk_radius=trunks>1 ? 3.5 : 2.5;
        out.bark=oak_bark;
        out.leaves=oak_leaves;
        return out;
    };

    const DistantTreeSummary computed = compute_uncached();
    const TreeSummaryEntry built{gx, gz, ver_id, wseed, computed};
    {
        std::lock_guard lock(shard.m);
        const std::size_t way = shard.hands[set_idx]++ & 3u;
        shard.slots[base_slot + way] = built;
    }
    tls_trees[tls_hand++ & 15u] = built;
    return computed;
}
OrganicTree generate_organic_tree(std::int64_t gx, std::int64_t gz, bool expanded, bool fuller, std::uint64_t wseed) {
    OrganicTree tree;
    const std::uint64_t sm = wseed == 0 ? 0ULL : mix(wseed ^ 0xA5A5F0F012345678ULL);
    auto seed=mix(std::uint64_t(gx)^mix(std::uint64_t(gz)+(781ULL^sm)));
    auto rnd=[&] {seed=mix(seed);return double(seed%1000000)/1000000.0;};
    double xx=double(gx*80)+12+rnd()*56,zz=double(gz*80)+12+rnd()*56;
    if((std::abs(xx)<105 && std::abs(zz)<105) || (!expanded && (xx<-470 || xx>470 || zz<-470 || zz>470)) || rnd()<0.2) return tree;
    // Do not clip a new crown at the world edge: a branch could leave and
    // re-enter the domain, producing disconnected foliage or wood.
    if(fuller && (xx<-coordinate_limit+56 || xx>=coordinate_limit-56 || zz<-coordinate_limit+56 || zz>=coordinate_limit-56)) return tree;
    const auto x=std::int64_t(std::floor(xx)),z=std::int64_t(std::floor(zz));
    int ground_y=natural_height(x,z,wseed);if(ground_y < -11 || ground_y >= 22) return tree;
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
    tree.finalize_index();
    return tree;
}
OrganicTree generate_biome_tree(std::int64_t gx, std::int64_t gz, std::uint64_t wseed, TerrainVersion version) {
    OrganicTree tree;
    const auto plan = plan_biome_tree(gx, gz, wseed, version);
    if (!plan.valid) return tree;

    const bool is_real = (version == TerrainVersion::realistic);
    const std::int64_t max_goal_y = is_real ? realistic_sky_top - 6 : 458;
    const std::int64_t max_leaf_y = is_real ? realistic_sky_top - 2 : 462;
    const std::int64_t min_goal_y = is_real ? realistic_stone_floor + 64 : -110;

    std::uint64_t rseed = plan.detail_seed;
    auto rnd = [&] { rseed = mix(rseed); return double(rseed % 1000000) / 1000000.0; };
    constexpr double tau = 6.283185307179586;
    constexpr double pi  = 3.141592653589793;

    const Voxel bark = plan.bark, wood = plan.wood, leaves = plan.leaves;
    const std::int64_t x = plan.x, z = plan.z;
    const int ground_y = plan.ground_y;
    const int base = plan.base_y;

    tree.ground_y = ground_y;
    tree.height = plan.height;
    tree.trunks = plan.trunks;

    const std::int64_t cell_min_x = gx * 80 + 1, cell_max_x = gx * 80 + 78;
    const std::int64_t cell_min_z = gz * 80 + 1, cell_max_z = gz * 80 + 78;
    tree.blocks.reserve(std::size_t(std::clamp(plan.height * 140, 2048, 24576)));
    std::array<int, 80 * 80> local_gh_grid;
    local_gh_grid.fill(std::numeric_limits<int>::min());
    auto fast_gh = [&](std::int64_t rx, std::int64_t rz) noexcept -> int {
        const std::int64_t dx = rx - gx * 80;
        const std::int64_t dz = rz - gz * 80;
        if (dx >= 0 && dx < 80 && dz >= 0 && dz < 80) {
            int& slot = local_gh_grid[std::size_t(dz * 80 + dx)];
            if (slot == std::numeric_limits<int>::min()) {
                slot = terrain_ground_height(version, rx, rz, wseed);
            }
            return slot;
        }
        return terrain_ground_height(version, rx, rz, wseed);
    };
    auto clamp_goal = [&](Vec3 p) noexcept -> Vec3 {
        p.x = std::clamp(p.x, cell_min_x + 4, cell_max_x - 4);
        p.z = std::clamp(p.z, cell_min_z + 4, cell_max_z - 4);
        p.y = std::clamp<std::int64_t>(p.y, min_goal_y, max_goal_y);
        return p;
    };
    auto put_wood = [&](Vec3 p, Voxel v) {
        if (!valid_voxel_position(p) || p.x < cell_min_x || p.x > cell_max_x || p.z < cell_min_z || p.z > cell_max_z) return;
        auto [it, added] = tree.blocks.try_emplace(p, v);
        if (!added && (v == wood || is_foliage(it->second))) it->second = v;
    };
    auto put_leaf = [&](Vec3 p) {
        if (plan.dead || leaves == air) return;
        if (valid_voxel_position(p) && p.x >= cell_min_x && p.x <= cell_max_x && p.z >= cell_min_z && p.z <= cell_max_z && p.y <= max_leaf_y) {
            if (p.y <= std::int64_t(fast_gh(p.x, p.z) + 2)) return;
            tree.blocks.try_emplace(p, leaves);
        }
    };
    auto weathered_snag_mat = [&](Vec3 p, bool is_core) noexcept -> Voxel {
        if (!plan.dead) return is_core ? wood : bark;
        if (is_core) return wood;
        // Sun-bleached bark peeling streaks & shattered upper wood core give natural silver-ochre snag relief:
        const std::uint64_t hsh = mix(static_cast<std::uint64_t>(p.x * 73856093LL) ^
                                      static_cast<std::uint64_t>((p.y >> 2) * 19349663LL) ^
                                      static_cast<std::uint64_t>(p.z * 83492791LL));
        const bool upper_shatter = (p.y - base) > int(plan.height * 0.72);
        if (upper_shatter ? ((hsh & 7u) < 5u) : ((hsh & 7u) < 3u)) return wood;
        return bark;
    };
    auto paint_disk = [&](Vec3 c, double r) {
        if (r < 0.95) {
            put_wood(c, weathered_snag_mat(c, false));
            return;
        }
        const int ir = int(std::ceil(r));
        const double r2 = r * r;
        const double core_r = r - 0.98;
        const double core_r2 = (core_r > 0.0) ? (core_r * core_r) : -1.0;
        for (int dz = -ir; dz <= ir; ++dz) {
            for (int dx = -ir; dx <= ir; ++dx) {
                const double d2 = double(dx * dx + dz * dz);
                if (d2 > r2) continue;
                const Vec3 wp{c.x + dx, c.y, c.z + dz};
                put_wood(wp, weathered_snag_mat(wp, r >= 1.45 && d2 < core_r2));
            }
        }
    };
    auto step_disk = [&](Vec3& cur, Vec3 goal, double r) {
        goal = clamp_goal(goal);
        paint_disk(cur, r);
        while (cur.x != goal.x || cur.y != goal.y || cur.z != goal.z) {
            const auto ax = std::abs(goal.x - cur.x);
            const auto ay = std::abs(goal.y - cur.y);
            const auto az = std::abs(goal.z - cur.z);
            if (ay >= ax && ay >= az && cur.y != goal.y) cur.y += (cur.y < goal.y ? 1 : -1);
            else if (ax >= az && cur.x != goal.x) cur.x += (cur.x < goal.x ? 1 : -1);
            else if (cur.z != goal.z) cur.z += (cur.z < goal.z ? 1 : -1);
            paint_disk(cur, r);
        }
    };
    auto step_branch_line = [&](Vec3 start, Vec3 end, int thick) -> Vec3 {
        start = clamp_goal(start);
        end = clamp_goal(end);
        Vec3 cur = start;
        auto paint = [&](Vec3 p) {
            put_wood(p, thick >= 2 ? wood : bark);
            if (thick >= 2) {
                for (Vec3 d : {Vec3{1,0,0}, Vec3{-1,0,0}, Vec3{0,1,0}, Vec3{0,-1,0}, Vec3{0,0,1}, Vec3{0,0,-1}}) {
                    put_wood({p.x + d.x, p.y + d.y, p.z + d.z}, bark);
                }
            }
            if (thick >= 3) {
                for (Vec3 d : {Vec3{1,0,1}, Vec3{1,0,-1}, Vec3{-1,0,1}, Vec3{-1,0,-1}}) {
                    put_wood({p.x + d.x, p.y, p.z + d.z}, bark);
                }
            }
        };
        paint(cur);
        const auto dx = end.x - start.x, dy = end.y - start.y, dz = end.z - start.z;
        const int steps = int(std::max({std::abs(dx), std::abs(dy), std::abs(dz)}));
        for (int i = 1; i <= steps; ++i) {
            const double f = double(i) / double(steps);
            const Vec3 goal{
                start.x + std::int64_t(std::llround(double(dx) * f)),
                start.y + std::int64_t(std::llround(double(dy) * f)),
                start.z + std::int64_t(std::llround(double(dz) * f))
            };
            while (cur.x != goal.x) { cur.x += (cur.x < goal.x ? 1 : -1); paint(cur); }
            while (cur.y != goal.y) { cur.y += (cur.y < goal.y ? 1 : -1); paint(cur); }
            while (cur.z != goal.z) { cur.z += (cur.z < goal.z ? 1 : -1); paint(cur); }
        }
        return cur;
    };
    auto leaf_blade = [&](Vec3 p, Vec3 forward, Vec3 lateral, int blade_len = 5) {
        for (int i = 1; i <= blade_len; ++i) {
            for (int j = -1; j <= 1; ++j) {
                if ((i == 1 || i == blade_len) && j != 0 && blade_len >= 3) continue;
                if (blade_len <= 2 && j != 0 && i == blade_len) continue;
                put_leaf({
                    p.x + forward.x * i + lateral.x * j,
                    p.y + forward.y * i + lateral.y * j,
                    p.z + forward.z * i + lateral.z * j
                });
            }
        }
    };

    // 1. Build 1..3 trunks with straight, swaying, or strongly curved spines.
    struct BuiltTrunk {
        int height = 0;
        double base_r = 1.0;
        std::vector<Vec3> spine;
    };
    std::vector<BuiltTrunk> built_trunks;
    built_trunks.reserve(std::size_t(plan.trunks));

    const double fork_base_ang = rnd() * tau;
    for (int tk = 0; tk < plan.trunks; ++tk) {
        const int hk = (tk == 0)
            ? plan.height
            : std::max(14, int(plan.height * (0.64 + 0.26 * rnd())));
        const double rk_base = (tk == 0)
            ? plan.base_radius
            : std::max(0.80, plan.base_radius * (0.66 + 0.18 * rnd()));

        double off_x = 0.0, off_z = 0.0;
        double lx = plan.main_lean_x, lz = plan.main_lean_z;
        double bx = plan.main_bow_x,  bz = plan.main_bow_z;
        if (tk > 0 || plan.trunks > 1) {
            const double ang = fork_base_ang + tau * (double(tk) / double(plan.trunks)) + (rnd() - 0.5) * 0.45;
            const double collar_sep = (tk == 0)
                ? (plan.height >= 40 ? 1.0 : 0.0)
                : std::clamp(plan.base_radius * 0.65 + 0.8, 1.0, 3.2);
            off_x = std::cos(ang) * collar_sep;
            off_z = std::sin(ang) * collar_sep;
            const double spread = std::clamp(hk * (0.09 + 0.11 * rnd()), 2.5, 14.5);
            lx = plan.main_lean_x * 0.55 + std::cos(ang) * spread;
            lz = plan.main_lean_z * 0.55 + std::sin(ang) * spread;
            if (plan.posture == 0) {
                bx = 0.0; bz = 0.0;
            } else {
                const double perp = ang + (tk % 2 == 0 ? 1.3 : -1.3);
                const double bmag = (plan.posture == 2 ? 0.09 : 0.03) * hk * (0.6 + 0.7 * rnd());
                bx = std::cos(perp) * bmag;
                bz = std::sin(perp) * bmag;
            }
        }

        BuiltTrunk bt;
        bt.height = hk;
        bt.base_r = rk_base;
        bt.spine.resize(std::size_t(hk + 1));

        const Vec3 start_pos = clamp_goal({
            x + std::int64_t(std::llround(off_x)),
            base,
            z + std::int64_t(std::llround(off_z))
        });
        if (tk > 0) {
            // Bridge secondary trunk collar solidly into primary trunk base.
            Vec3 bridge_cur{x, base, z};
            step_disk(bridge_cur, start_pos, std::max(0.9, rk_base * 0.90));
        }

        Vec3 cur = start_pos;
        const double taper = (plan.species >= 3) ? 0.76 : 0.64;
        for (int y = 0; y <= hk; ++y) {
            const double t = double(y) / double(std::max(1, hk));
            const double arch = (plan.bend_mode == 1)
                ? (std::sin(tau * t) * (0.40 + 0.60 * t))
                : std::sin(pi * t);
            const double curve_t = (plan.posture == 2) ? std::pow(t, 1.18) : t;
            const double fx = double(x) + off_x + lx * curve_t + bx * arch;
            const double fz = double(z) + off_z + lz * curve_t + bz * arch;
            // Subtle root-collar flare near the bottom of large trunks.
            const double flare = (y <= 5 && rk_base >= 2.0)
                ? (1.0 + 0.22 * std::pow(1.0 - double(y) / 6.0, 2.0))
                : 1.0;
            const double r_here = (hk < 27)
                ? std::max(0.65, rk_base * (1.0 - t * 0.55))
                : std::max(0.75, rk_base * flare * (1.0 - t * taper));
            const Vec3 goal = clamp_goal({
                std::int64_t(std::llround(fx)),
                base + y,
                std::int64_t(std::llround(fz))
            });
            step_disk(cur, goal, r_here);
            bt.spine[std::size_t(y)] = cur;
        }
        built_trunks.push_back(std::move(bt));
    }

    // 2. Build surface (above-ground buttress/creeping) & underground root network.
    int max_flare_h = 0;
    std::int64_t max_root_y = base;
    {
        const int root_count = (plan.height < 27)
            ? (2 + int(rnd() * 2))
            : (plan.height < 55 ? (4 + int(rnd() * 3))
            : (plan.height < 95 ? (5 + int(rnd() * 3))
                                : (7 + int(rnd() * 3))));
        tree.roots = root_count;
        const double root_ang0 = rnd() * tau;
        const auto& main_spine = built_trunks[0].spine;

        auto clamp_soil_y = [&](std::int64_t rx, std::int64_t rz, std::int64_t target_y) noexcept {
            const int gh = terrain_ground_height(version, rx, rz, wseed);
            return std::clamp<std::int64_t>(target_y, std::int64_t(gh - 6), std::int64_t(ground_y + 5));
        };

        auto solid_root_ground = [&](std::int64_t rx, int gh, std::int64_t rz) noexcept {
            if (version != TerrainVersion::realistic) return true;
            const auto rcol = cached_realistic_column(
                std::clamp(rx, -coordinate_limit, coordinate_limit - 1),
                std::clamp(rz, -coordinate_limit, coordinate_limit - 1), wseed);
            return is_solid_material(sample_realistic_voxel(rcol, rx, gh, rz, false, wseed));
        };

        for (int ri = 0; ri < root_count; ++ri) {
            const double ang = root_ang0 + tau * (double(ri) / double(root_count)) + (rnd() - 0.5) * 0.48;
            const double ca = std::cos(ang), sa = std::sin(ang);
            const double perp_a = ang + (ri % 2 == 0 ? 1.57 : -1.57);
            const double cp = std::cos(perp_a), sp = std::sin(perp_a);

            const int flare_h = (plan.height < 27)
                ? int(rnd() * 1.6)
                : std::min(plan.height / 4, 1 + int((plan.base_radius * 0.85 + rnd() * 1.8)));
            max_flare_h = std::max(max_flare_h, flare_h);
            max_root_y = std::max<std::int64_t>(max_root_y, base + flare_h);

            const double total_len = (plan.height < 27)
                ? (2.4 + rnd() * 2.2)
                : std::clamp(plan.base_radius * 2.6 + 2.0 + rnd() * 4.5, 4.5, 15.5);
            const bool surface_exposed = (rnd() < 0.78); // most roots show gnarled surface arches before diving underground
            const int under_depth = (plan.height < 27) ? (2 + int(rnd() * 2)) : (3 + int(rnd() * 4)); // 2..6 voxels deep in soil

            Vec3 cur = main_spine[std::size_t(std::clamp(flare_h, 0, built_trunks[0].height))];
            const double r_start = std::clamp(plan.base_radius * 0.52, 0.75, 2.35);

            // Waypoint 1: Buttress / collar sweep to terrain surface
            const double d1 = total_len * 0.36;
            const std::int64_t x1 = x + std::int64_t(std::llround(ca * d1));
            const std::int64_t z1 = z + std::int64_t(std::llround(sa * d1));
            const int gh1 = terrain_ground_height(version, x1, z1, wseed);
            if (!solid_root_ground(x1, gh1, z1)) {
                step_disk(cur, {x, ground_y - 2, z}, r_start);
                continue;
            }
            const std::int64_t y1 = clamp_soil_y(x1, z1, surface_exposed ? (gh1 + 1 + (plan.height >= 80 ? 1 : 0)) : gh1);
            step_disk(cur, {x1, y1, z1}, r_start);
            max_root_y = std::max(max_root_y, cur.y);

            // Waypoint 2: Creeping surface knuckle or shallow soil run
            const double d2 = total_len * 0.70;
            const double wiggle = (rnd() - 0.5) * (total_len * 0.24);
            const std::int64_t x2 = x + std::int64_t(std::llround(ca * d2 + cp * wiggle));
            const std::int64_t z2 = z + std::int64_t(std::llround(sa * d2 + sp * wiggle));
            const int gh2 = terrain_ground_height(version, x2, z2, wseed);
            if (!solid_root_ground(x2, gh2, z2)) {
                step_disk(cur, {x1, gh1 - 3, z1}, 0.70);
                continue;
            }
            const std::int64_t y2 = clamp_soil_y(x2, z2, surface_exposed ? (gh2 + (rnd() < 0.55 ? 1 : 0)) : (gh2 - 2));
            step_disk(cur, {x2, y2, z2}, std::max(0.70, r_start * 0.68));
            max_root_y = std::max(max_root_y, cur.y);
            const Vec3 mid_root = cur;

            // Waypoint 3: Underground root tip plunging into dirt/sand
            const std::int64_t x3 = x + std::int64_t(std::llround(ca * total_len + cp * wiggle * 1.3));
            const std::int64_t z3 = z + std::int64_t(std::llround(sa * total_len + sp * wiggle * 1.3));
            const int gh3 = terrain_ground_height(version, x3, z3, wseed);
            if (!solid_root_ground(x3, gh3, z3)) {
                step_disk(cur, {x2, gh2 - 3, z2}, 0.70);
                continue;
            }
            const std::int64_t y3 = clamp_soil_y(x3, z3, gh3 - under_depth);
            step_disk(cur, {x3, y3, z3}, 0.70);
            max_root_y = std::max(max_root_y, cur.y);

            // Underground forked rootlet on mature & giant trees
            if (plan.height >= 48 && rnd() < 0.65) {
                const double fork_a = ang + (ri % 2 == 0 ? 0.65 : -0.65);
                const double flen = 2.5 + rnd() * 3.0;
                const std::int64_t fx = mid_root.x + std::int64_t(std::llround(std::cos(fork_a) * flen));
                const std::int64_t fz = mid_root.z + std::int64_t(std::llround(std::sin(fork_a) * flen));
                const std::int64_t fy = clamp_soil_y(fx, fz, terrain_ground_height(version, fx, fz, wseed) - (2 + int(rnd() * 4)));
                Vec3 fcur = mid_root;
                step_disk(fcur, {fx, fy, fz}, 0.70);
            }
        }

        // Central underground taproot(s) anchoring deep into the earth beneath the trunk
        const int tap_depth = (plan.height < 27) ? 2 : std::min(6, 3 + plan.height / 32);
        Vec3 tap_cur = main_spine[0];
        const std::int64_t tx_end = x + std::int64_t(std::llround((rnd() - 0.5) * 2.0));
        const std::int64_t tz_end = z + std::int64_t(std::llround((rnd() - 0.5) * 2.0));
        step_disk(tap_cur, {tx_end, clamp_soil_y(tx_end, tz_end, ground_y - tap_depth), tz_end},
                  std::clamp(plan.base_radius * 0.48, 0.70, 1.80));
        ++tree.roots;
    }
    tree.collar_y = int(max_root_y) + 1;

    // Optional shallow trunk hollow on thick mature broadleaf/pine trees (never severing spine).
    if (plan.species != 3 && plan.height >= 68 && plan.base_radius >= 3.0 && rnd() < 0.35) {
        const int hy = std::min(built_trunks[0].height / 3, max_flare_h + 6 + int(rnd() * 6));
        const Vec3 sp = built_trunks[0].spine[std::size_t(hy)];
        const int side = (rnd() < 0.5) ? 1 : -1;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = 2; dx <= 5; ++dx) {
                tree.blocks.erase({sp.x + side * dx, sp.y + dy, sp.z});
            }
        }
        tree.hollows = 1;
    }

    // 3. Crown, branches, twigs, and foliage for each trunk & species.
    if (plan.species == 3 || plan.species == 7 || plan.species == 10 || plan.species == 13) {
        // CONICAL / COLUMNAR CONIFERS: Spruce (3), Giant Redwood (7), Golden Larch (10), Columnar Cypress (13).
        for (int tk = 0; tk < int(built_trunks.size()); ++tk) {
            const auto& bt = built_trunks[std::size_t(tk)];
            const int hk = bt.height;
            const bool is_cypress = (plan.species == 13);
            const bool is_redwood = (plan.species == 7);
            const int first = is_redwood
                ? std::max(10, int(hk * 0.36))
                : (is_cypress ? std::max(4, int(hk * 0.16)) : std::max(6, int(hk * (tk == 0 ? 0.21 : 0.28))));
            const int base_step = is_cypress
                ? ((hk < 45) ? 2 : 3)
                : ((hk < 27) ? 2 : (hk < 55 ? 3 : (hk < 95 ? 4 : (hk < 128 ? 5 : 6))));
            const int whorl_step = base_step + (plan.trunks >= 2 && hk >= 85 ? 1 : 0);
            const int branches_per_whorl = is_cypress ? 4 : ((hk < 24) ? 4 : (hk < 48 ? 5 : (hk < 95 ? 6 : (plan.trunks > 1 ? 5 : 6))));
            const double max_bough = is_cypress
                ? std::clamp(hk * 0.075 + 1.0, 1.8, 7.5)
                : (std::clamp(hk * (is_redwood ? 0.145 : 0.165) + 1.2, 2.2, 21.0) * (tk == 0 ? 1.0 : 0.78));

            if (is_redwood && hk >= 60) {
                // Weathered lower redwood branch stubs below high canopy
                for (int sy = 14; sy < first - 4; sy += 9) {
                    const double sa = rnd() * tau;
                    const int slen = 2 + int(rnd() * 3.0);
                    const Vec3 st = bt.spine[std::size_t(sy)];
                    step_branch_line(st, {st.x + std::int64_t(std::llround(std::cos(sa) * slen)), st.y, st.z + std::int64_t(std::llround(std::sin(sa) * slen))}, 1);
                }
            }

            if (plan.dead) {
                // NATURAL WEATHERED CONIFER SNAG: irregular storm-snapped top, sparse asymmetric gnarled skeletal limbs,
                // sun-bleached silver-ochre deadwood splinters & wide vertical spacing so AO stays crisp and bright!
                const int snag_first = std::max(5, int(hk * 0.24));
                const int snag_step = std::max(5, whorl_step * 2 - 1);
                const double snag_span = std::clamp(hk * 0.22 + 2.2, 4.0, 17.5) * (tk == 0 ? 1.0 : 0.78);
                double prev_ang = rnd() * tau;

                for (int y = snag_first; y <= hk - 3; y += snag_step) {
                    const double frac = std::clamp(double(hk - y) / double(std::max(1, hk - snag_first)), 0.0, 1.0);
                    const Vec3 start = bt.spine[std::size_t(y)];
                    const int limb_cnt = 1 + int(rnd() * (frac > 0.35 ? 2.6 : 1.8)); // 1..3 asymmetric limbs per node
                    prev_ang += 2.15 + (rnd() - 0.5) * 0.75; // golden-angle spiral avoids uniform spokes

                    for (int b = 0; b < limb_cnt; ++b) {
                        const double a = prev_ang + b * (2.35 + (rnd() - 0.5) * 0.65);
                        const double ca = std::cos(a), sa = std::sin(a);
                        const double pa = a + 1.57079632679;
                        const double cpa = std::cos(pa), spa = std::sin(pa);
                        const bool broken_stub = (b == limb_cnt - 1 && limb_cnt >= 2 && rnd() < 0.48);
                        const int len = broken_stub
                            ? (2 + int(rnd() * 2.4))
                            : std::max(3, int(std::llround(snag_span * (0.42 + 0.58 * std::pow(frac, 0.72)) * (0.76 + 0.36 * rnd()))));
                        const int arch_up = (frac < 0.32) ? 1 : 0;
                        const int droop = broken_stub ? 0 : std::max(1, len / 4);
                        const double crook = (rnd() - 0.5) * (len * 0.28);

                        const Vec3 mid = clamp_goal({
                            start.x + std::int64_t(std::llround(ca * (len * 0.52) + cpa * (crook * 0.5))),
                            start.y + arch_up - droop / 3,
                            start.z + std::int64_t(std::llround(sa * (len * 0.52) + spa * (crook * 0.5)))
                        });
                        const Vec3 end = clamp_goal({
                            start.x + std::int64_t(std::llround(ca * len + cpa * crook)),
                            start.y + arch_up - droop,
                            start.z + std::int64_t(std::llround(sa * len + spa * crook))
                        });

                        auto trace_snag_seg = [&](Vec3 s0, Vec3 s1, bool bleached_tip) {
                            Vec3 c = s0;
                            const int st = int(std::max({std::abs(s1.x - s0.x), std::abs(s1.y - s0.y), std::abs(s1.z - s0.z)}));
                            for (int i = 1; i <= st; ++i) {
                                const double f = double(i) / double(st);
                                const Vec3 g{
                                    s0.x + std::int64_t(std::llround(double(s1.x - s0.x) * f)),
                                    s0.y + std::int64_t(std::llround(double(s1.y - s0.y) * f)),
                                    s0.z + std::int64_t(std::llround(double(s1.z - s0.z) * f))
                                };
                                const Voxel m = (bleached_tip && i * 2 >= st) ? wood : weathered_snag_mat(g, false);
                                while (c.x != g.x) { c.x += (c.x < g.x ? 1 : -1); put_wood(c, m); }
                                while (c.y != g.y) { c.y += (c.y < g.y ? 1 : -1); put_wood(c, m); }
                                while (c.z != g.z) { c.z += (c.z < g.z ? 1 : -1); put_wood(c, m); }
                            }
                        };

                        trace_snag_seg(start, mid, broken_stub);
                        if (!broken_stub) {
                            trace_snag_seg(mid, end, true);
                            if (len >= 5 && rnd() < 0.72) {
                                const double fa = a + (rnd() < 0.5 ? 0.68 : -0.68);
                                const int flen = std::max(2, len / 3);
                                const Vec3 fork_end = clamp_goal({
                                    mid.x + std::int64_t(std::llround(std::cos(fa) * flen)),
                                    mid.y - (rnd() < 0.65 ? 1 : 0),
                                    mid.z + std::int64_t(std::llround(std::sin(fa) * flen))
                                });
                                trace_snag_seg(mid, fork_end, true);
                                tree.branch_levels = std::max(tree.branch_levels, 3);
                            }
                        }
                        tree.branch_levels = std::max(tree.branch_levels, 2);
                    }
                }
                // Storm-shattered jagged wood-splinter crown instead of an unnatural needle-straight spire!
                const Vec3 apex = bt.spine.back();
                const double split_a = rnd() * tau;
                const int jag1 = 1 + int(rnd() * 2.0);
                for (int sy = 0; sy <= jag1; ++sy) {
                    put_wood(clamp_goal({
                        apex.x + (sy == jag1 ? std::int64_t(std::llround(std::cos(split_a))) : 0),
                        apex.y + sy,
                        apex.z + (sy == jag1 ? std::int64_t(std::llround(std::sin(split_a))) : 0)
                    }), wood);
                }
                if (bt.base_r >= 1.25) {
                    put_wood(clamp_goal({
                        apex.x - std::int64_t(std::llround(std::cos(split_a))),
                        apex.y,
                        apex.z - std::int64_t(std::llround(std::sin(split_a)))
                    }), wood);
                }
                continue;
            }

            for (int y = first; y <= hk - 2; y += whorl_step) {
                const double frac = std::clamp(double(hk - y) / double(std::max(1, hk - first)), 0.0, 1.0);
                const double profile = is_cypress
                    ? (std::sin(pi * std::clamp(0.15 + 0.78 * frac, 0.08, 0.96)) * (0.88 + 0.20 * rnd()))
                    : (std::pow(frac, is_redwood ? 0.68 : 0.86) * (0.86 + 0.24 * rnd()));
                const int len = std::max(1, int(std::llround(1.2 + max_bough * profile * (plan.dead ? 0.68 : 1.0))));
                const double ang_off = rnd() * tau;
                const Vec3 start = bt.spine[std::size_t(y)];

                for (int b = 0; b < branches_per_whorl; ++b) {
                    const double a = ang_off + tau * (double(b) / double(branches_per_whorl)) + (rnd() - 0.5) * 0.22;
                    const double ca = std::cos(a), sa = std::sin(a);
                    const int dy_tip = is_cypress
                        ? std::max(1, len / 2)
                        : ((hk < 28) ? 0 : (frac > 0.55 ? -int(1 + len / 7) : (frac < 0.22 ? 1 : 0)));
                    const Vec3 end = clamp_goal({
                        start.x + std::int64_t(std::llround(ca * len)),
                        start.y + dy_tip,
                        start.z + std::int64_t(std::llround(sa * len))
                    });
                    const Vec3 side = (std::abs(ca) > std::abs(sa)) ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
                    const int skirt_drop = is_cypress ? 1 : ((hk < 26) ? 1 : ((len >= 10 && frac > 0.35) ? 3 : 2));
                    auto spruce_needles = [&](Vec3 p, bool dense_tip) {
                        for (int d = 1; d <= skirt_drop; ++d) put_leaf({p.x, p.y - d, p.z});
                        put_leaf({p.x + side.x, p.y, p.z + side.z});
                        put_leaf({p.x - side.x, p.y, p.z - side.z});
                        if (hk >= 24 || dense_tip) {
                            put_leaf({p.x + side.x, p.y - 1, p.z + side.z});
                            put_leaf({p.x - side.x, p.y - 1, p.z - side.z});
                        }
                        if (dense_tip || is_cypress) put_leaf({p.x, p.y + 1, p.z});
                    };

                    Vec3 cur = start;
                    const int thick = (len >= 13 && y < hk / 2) ? 2 : 1;
                    for (int i = 1; i <= len; ++i) {
                        const double f = double(i) / double(len);
                        const Vec3 goal = clamp_goal({
                            start.x + std::int64_t(std::llround(double(end.x - start.x) * f)),
                            start.y + std::int64_t(std::llround(double(end.y - start.y) * f)),
                            start.z + std::int64_t(std::llround(double(end.z - start.z) * f))
                        });
                        while (cur.x != goal.x) { cur.x += (cur.x < goal.x ? 1 : -1); put_wood(cur, thick >= 2 && i < len / 2 ? wood : bark); spruce_needles(cur, i == len); }
                        while (cur.y != goal.y) { cur.y += (cur.y < goal.y ? 1 : -1); put_wood(cur, bark); spruce_needles(cur, i == len); }
                        while (cur.z != goal.z) { cur.z += (cur.z < goal.z ? 1 : -1); put_wood(cur, thick >= 2 && i < len / 2 ? wood : bark); spruce_needles(cur, i == len); }

                        if (len >= 9 && (i == len / 2 || i == (len * 3) / 4)) {
                            for (int sdir : {-1, 1}) {
                                const double sa2 = a + sdir * 0.62;
                                const int slen = std::max(2, len / 4);
                                Vec3 scur = cur;
                                const Vec3 sgoal = clamp_goal({
                                    cur.x + std::int64_t(std::llround(std::cos(sa2) * slen)),
                                    cur.y - (frac > 0.5 ? 1 : 0),
                                    cur.z + std::int64_t(std::llround(std::sin(sa2) * slen))
                                });
                                while (scur.x != sgoal.x) { scur.x += (scur.x < sgoal.x ? 1 : -1); put_wood(scur, bark); spruce_needles(scur, false); }
                                while (scur.y != sgoal.y) { scur.y += (scur.y < sgoal.y ? 1 : -1); put_wood(scur, bark); spruce_needles(scur, false); }
                                while (scur.z != sgoal.z) { scur.z += (scur.z < sgoal.z ? 1 : -1); put_wood(scur, bark); spruce_needles(scur, false); }
                                tree.branch_levels = std::max(tree.branch_levels, 3);
                            }
                        }
                    }
                    put_leaf({cur.x + (ca >= 0 ? 1 : -1), cur.y, cur.z});
                    put_leaf({cur.x, cur.y, cur.z + (sa >= 0 ? 1 : -1)});
                    tree.branch_levels = std::max(tree.branch_levels, 2);
                }
            }
            const Vec3 apex = bt.spine.back();
            const int spire_h = (hk < 26) ? 2 : (hk < 80 ? 3 : 5);
            Vec3 scur = apex;
            step_disk(scur, {apex.x, apex.y + spire_h - 1, apex.z}, 0.70);
            for (int sy = 0; sy <= spire_h; ++sy) {
                const Vec3 sp{apex.x, apex.y + sy, apex.z};
                put_leaf({sp.x, sp.y + 1, sp.z});
                if (sy < spire_h - 1) {
                    for (Vec3 d : {Vec3{1,0,0}, Vec3{-1,0,0}, Vec3{0,0,1}, Vec3{0,0,-1}}) {
                        put_leaf({sp.x + d.x, sp.y, sp.z + d.z});
                    }
                }
            }
        }
    } else if (plan.species == 11) {
        // OASIS DATE PALM (11): curved unbranched trunk crowned by arched radiating palm fronds!
        for (int tk = 0; tk < int(built_trunks.size()); ++tk) {
            const auto& bt = built_trunks[std::size_t(tk)];
            const Vec3 apex = bt.spine.back();
            const int fronds = 7 + int(rnd() * 4.0);
            const double frond_len = std::clamp(bt.height * 0.22 + 4.0, 6.0, 16.0) * (plan.dead ? 0.45 : 1.0);
            const double a0 = rnd() * tau;
            for (int fi = 0; fi < fronds; ++fi) {
                const double a = a0 + tau * (double(fi) / double(fronds)) + (rnd() - 0.5) * 0.18;
                const double ca = std::cos(a), sa = std::sin(a);
                const Vec3 lat = (std::abs(ca) > std::abs(sa)) ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
                const int steps = std::max(3, int(std::llround(frond_len)));
                Vec3 cur = apex;
                for (int s = 1; s <= steps; ++s) {
                    const double ft = double(s) / double(steps);
                    const double arch_y = 2.6 * std::sin(pi * ft * 0.88) - 4.2 * ft * ft;
                    const Vec3 goal = clamp_goal({
                        apex.x + std::int64_t(std::llround(ca * frond_len * ft)),
                        apex.y + std::int64_t(std::llround(arch_y)),
                        apex.z + std::int64_t(std::llround(sa * frond_len * ft))
                    });
                    if (s <= std::max(2, steps / 3)) {
                        cur = step_branch_line(cur, goal, 1);
                    } else {
                        while (cur.x != goal.x) { cur.x += (cur.x < goal.x ? 1 : -1); put_leaf(cur); }
                        while (cur.y != goal.y) { cur.y += (cur.y < goal.y ? 1 : -1); put_leaf(cur); }
                        while (cur.z != goal.z) { cur.z += (cur.z < goal.z ? 1 : -1); put_leaf(cur); }
                    }
                    put_leaf(cur);
                    if (s >= 2 && s < steps) {
                        put_leaf({cur.x + lat.x, cur.y - (s > steps / 2 ? 1 : 0), cur.z + lat.z});
                        put_leaf({cur.x - lat.x, cur.y - (s > steps / 2 ? 1 : 0), cur.z - lat.z});
                    }
                }
                tree.branch_levels = std::max(tree.branch_levels, 2);
            }
            put_leaf({apex.x, apex.y + 1, apex.z});
            put_leaf({apex.x, apex.y + 2, apex.z});
        }
    } else if (plan.species == 4 || plan.species == 6) {
        // PINE (4) & SAVANNA UMBRELLA ACACIA (6): bare/angled lower trunk + wide flat umbrella pads!
        const bool is_acacia = (plan.species == 6);
        for (int tk = 0; tk < int(built_trunks.size()); ++tk) {
            const auto& bt = built_trunks[std::size_t(tk)];
            const int hk = bt.height;
            const int first = is_acacia
                ? std::max(5, int(hk * (0.55 + 0.12 * rnd())))
                : std::max(4, int(hk * (hk < 30 ? 0.36 : (0.48 + 0.12 * rnd()))));

            if (!is_acacia && hk >= 44) {
                const int stubs = 1 + int(rnd() * 3);
                for (int s = 0; s < stubs; ++s) {
                    const int sy = std::clamp(first / 2 + s * 6, 6, first - 2);
                    const double sa = rnd() * tau;
                    const int slen = 2 + int(rnd() * 3);
                    const Vec3 st = bt.spine[std::size_t(sy)];
                    step_branch_line(st, {st.x + std::int64_t(std::llround(std::cos(sa) * slen)), st.y, st.z + std::int64_t(std::llround(std::sin(sa) * slen))}, 1);
                }
            }

            auto umbrella_pad = [&](Vec3 tip, int rx, int rz) {
                put_leaf({tip.x, tip.y + 1, tip.z});
                for (int r = 1; r <= std::max(rx, rz); ++r) {
                    for (int dz = -r; dz <= r; ++dz) {
                        for (int dx = -r; dx <= r; ++dx) {
                            if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                            const double nx = double(dx) / double(std::max(1, rx));
                            const double nz = double(dz) / double(std::max(1, rz));
                            if (nx * nx + nz * nz <= 1.15) {
                                put_leaf({tip.x + dx, tip.y, tip.z + dz});
                                if (nx * nx + nz * nz <= (is_acacia ? 0.52 : 0.62)) {
                                    put_leaf({tip.x + dx, tip.y + 1, tip.z + dz});
                                }
                            }
                        }
                    }
                }
            };

            const int base_tiers = is_acacia
                ? ((hk < 34) ? 2 : 3)
                : ((hk < 27) ? 3 : std::clamp((hk - first) / 6 + 2, 4, 11));
            const int tiers = (plan.trunks == 1) ? base_tiers : std::max(2, (base_tiers * 2) / 3);
            for (int ti = 0; ti < tiers; ++ti) {
                const double tf = double(ti) / double(std::max(1, tiers - 1));
                const int y = std::clamp(first + int(std::llround(tf * double(hk - 2 - first))), 2, hk - 1);
                const Vec3 start = bt.spine[std::size_t(y)];
                const int bcount = is_acacia ? (4 + int(rnd() * 3)) : ((hk < 27) ? 3 : (3 + int(rnd() * 3)));
                const double env = is_acacia ? (0.78 + 0.28 * tf) : std::sin(pi * (0.22 + 0.68 * (1.0 - tf)));
                const double max_len = std::clamp(hk * (is_acacia ? 0.26 : 0.165) + 1.8, 3.0, 22.0) *
                                       env * (tk == 0 ? 1.0 : 0.82) * (plan.dead ? 0.72 : 1.0);
                const double a0 = rnd() * tau;

                for (int b = 0; b < bcount; ++b) {
                    const double a = a0 + tau * (double(b) / double(bcount)) + (rnd() - 0.5) * 0.35;
                    const int len = std::max(2, int(std::llround(max_len * (0.78 + 0.38 * rnd()))));
                    const int rise = is_acacia ? std::max(2, int(len * 0.42)) : (hk < 28 ? 1 : int(1 + len / 5));
                    const Vec3 end = clamp_goal({
                        start.x + std::int64_t(std::llround(std::cos(a) * len)),
                        start.y + rise,
                        start.z + std::int64_t(std::llround(std::sin(a) * len))
                    });
                    const Vec3 tip = step_branch_line(start, end, (len >= 10 ? 2 : 1));
                    const int pad_r = (hk < 27) ? 2 : std::clamp(2 + len / (is_acacia ? 3 : 4), 2, is_acacia ? 7 : 5);
                    umbrella_pad(tip, pad_r, pad_r);
                    tree.branch_levels = std::max(tree.branch_levels, 2);

                    if (len >= 6) {
                        const Vec3 mid = clamp_goal({(start.x + end.x) / 2, (start.y + end.y) / 2, (start.z + end.z) / 2});
                        const double fa = a + (b % 2 == 0 ? 0.68 : -0.68);
                        const int flen = std::max(2, len / 2);
                        const Vec3 ftip = step_branch_line(mid, {
                            mid.x + std::int64_t(std::llround(std::cos(fa) * flen)),
                            mid.y + (is_acacia ? 2 : 1),
                            mid.z + std::int64_t(std::llround(std::sin(fa) * flen))
                        }, 1);
                        umbrella_pad(ftip, std::max(2, pad_r - 1), std::max(2, pad_r - 1));
                        tree.branch_levels = std::max(tree.branch_levels, 3);
                    }
                }
            }
            const Vec3 apex = bt.spine.back();
            const int top_pad = hk < 27 ? 2 : std::clamp(3 + hk / (is_acacia ? 20 : 28), 3, is_acacia ? 8 : 6);
            umbrella_pad(apex, top_pad, top_pad);
        }
    } else {
        // BROADLEAF: Oak (0), Birch (1), Maple (2), Weeping Willow (5), Cherry Blossom (8), Jungle Kapok (9), Baobab (12)!
        const bool is_willow = (plan.species == 5);
        const bool is_cherry = (plan.species == 8);
        const bool is_jungle = (plan.species == 9);
        const bool is_baobab = (plan.species == 12);
        for (int tk = 0; tk < int(built_trunks.size()); ++tk) {
            const auto& bt = built_trunks[std::size_t(tk)];
            const int hk = bt.height;
            const int blade_len = (hk < 24) ? 2 : (hk < 38 ? 3 : 5);
            const int base_branches = (hk < 25)
                ? (4 + int(rnd() * 3))
                : (hk < 48 ? (6 + int(rnd() * 3))
                : (hk < 95 ? (8 + int(rnd() * 4))
                           : (10 + int(rnd() * 3))));
            const double stem_share = (plan.trunks == 1) ? 1.0 : (plan.trunks == 2 ? 0.68 : 0.52);
            const int branches = std::max(3, int(std::llround(double(base_branches) * stem_share)));
            const double sp_len_mult = (plan.species == 0 || is_willow || is_cherry || is_jungle) ? 1.14
                                     : ((plan.species == 1) ? 0.84 : (is_baobab ? 0.92 : 1.0));
            const double len_scale = sp_len_mult * (tk == 0 ? 1.0 : 0.84) * (plan.dead ? 0.72 : 1.0);
            const double crown_lo_f = (is_jungle || is_baobab) ? 0.62 : (is_willow ? 0.30 : 0.36);
            const double crown_span_f = (is_jungle || is_baobab) ? 0.34 : (is_willow ? 0.62 : 0.54);

            auto hang_vine = [&](Vec3 anchor, int max_drop) {
                if (plan.dead) return;
                const int drop = std::max(2, max_drop);
                for (int dy = 1; dy <= drop; ++dy) {
                    const Vec3 vp{anchor.x, anchor.y - dy, anchor.z};
                    if (vp.y <= std::int64_t(terrain_ground_height(version, vp.x, vp.z, wseed) + 3)) break;
                    put_leaf(vp);
                }
            };

            for (int i = 0; i < branches; ++i) {
                const double fraction = crown_lo_f + crown_span_f * ((double(i) + rnd() * 0.85) / double(branches));
                const int yy = std::clamp(int(std::llround(hk * fraction)), 2, hk - 1);
                const Vec3 start = bt.spine[std::size_t(yy)];
                const double angle = tau * (double(i) * 0.61803398875 + rnd() * 0.14);
                const double env = std::sin(pi * std::clamp((fraction - 0.25) / 0.78, 0.15, 0.95));
                const double len = std::clamp((2.2 + hk * 0.175) * len_scale * (0.72 + 0.42 * env), 2.2, 22.0);
                const int rise = is_willow
                    ? int(len * (0.12 + 0.16 * rnd()))
                    : ((plan.species == 1)
                        ? int(1 + len * (0.28 + 0.25 * rnd()))
                        : int(1 + len * (0.22 + 0.34 * rnd())));
                const Vec3 end = clamp_goal({
                    start.x + std::int64_t(std::llround(std::cos(angle) * len)),
                    start.y + rise,
                    start.z + std::int64_t(std::llround(std::sin(angle) * len))
                });
                const int bthick = ((len >= 14 && hk >= 85) || (is_baobab && len >= 8)) ? 3 : (len >= 6 ? 2 : 1);
                const Vec3 btip = step_branch_line(start, end, bthick);
                tree.branch_levels = std::max(tree.branch_levels, 1);

                if (is_jungle && len >= 8 && rnd() < 0.65) {
                    hang_vine({(start.x + btip.x) / 2, (start.y + btip.y) / 2 - 1, (start.z + btip.z) / 2}, 4 + int(rnd() * 8));
                }

                if (hk < 26) {
                    const Vec3 fwd = (std::abs(std::cos(angle)) > std::abs(std::sin(angle)))
                        ? Vec3{std::cos(angle) > 0 ? 1 : -1, 0, 0}
                        : Vec3{0, 0, std::sin(angle) > 0 ? 1 : -1};
                    const Vec3 lat = fwd.x ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
                    leaf_blade(btip, fwd, lat, blade_len);
                    leaf_blade(btip, Vec3{0, 1, 0}, lat, blade_len);
                    if (plan.species == 1 || is_willow) leaf_blade(btip, Vec3{0, -1, 0}, lat, 2);
                    if (is_willow) hang_vine(btip, 4 + int(rnd() * 4));
                    continue;
                }

                const int forks = (hk < 45 ? 2 : 3) + int(rnd() * 2);
                for (int j = 0; j < forks; ++j) {
                    const double ft = 0.36 + 0.54 * (double(j) + rnd()) / double(forks);
                    const Vec3 join = clamp_goal({
                        start.x + std::int64_t(std::llround(double(end.x - start.x) * ft)),
                        start.y + std::int64_t(std::llround(double(end.y - start.y) * ft)),
                        start.z + std::int64_t(std::llround(double(end.z - start.z) * ft))
                    });
                    const double a = angle + (j % 2 ? 1 : -1) * (0.42 + rnd() * 0.68);
                    const double sub_len = std::clamp(len * (0.42 + 0.22 * rnd()), 2.5, 9.5);
                    const int sub_dy = is_willow ? -1 : ((plan.species == 1 && rnd() < 0.45) ? 0 : (1 + int(rnd() * 4)));
                    const Vec3 sub = clamp_goal({
                        join.x + std::int64_t(std::llround(std::cos(a) * sub_len)),
                        join.y + sub_dy,
                        join.z + std::int64_t(std::llround(std::sin(a) * sub_len))
                    });
                    step_branch_line(start, join, 1);
                    step_branch_line(join, sub, 1);
                    tree.branch_levels = std::max(tree.branch_levels, 2);

                    const int twigs = 2;
                    for (int k = 0; k < twigs; ++k) {
                        const Vec3 twig_start = (k == 0)
                            ? sub
                            : Vec3{(join.x + sub.x) / 2, (join.y + sub.y) / 2, (join.z + sub.z) / 2};
                        const double a2 = a + (k == 0 ? 1 : -1) * (0.48 + rnd() * 0.52);
                        const double tlen = (hk < 45) ? 2.2 : 3.2;
                        const int twig_dy = is_willow ? -2 : ((plan.species == 1 && k == 0) ? -1 : (1 + int(rnd() * 2)));
                        const Vec3 tip = clamp_goal({
                            twig_start.x + std::int64_t(std::llround(std::cos(a2) * tlen)),
                            twig_start.y + twig_dy,
                            twig_start.z + std::int64_t(std::llround(std::sin(a2) * tlen))
                        });
                        step_branch_line(join, twig_start, 1);
                        const Vec3 actual_tip = step_branch_line(twig_start, tip, 1);
                        tree.branch_levels = std::max(tree.branch_levels, 3);

                        const Vec3 forward = (std::abs(std::cos(a2)) > std::abs(std::sin(a2)))
                            ? Vec3{std::cos(a2) > 0 ? 1 : -1, 0, 0}
                            : Vec3{0, 0, std::sin(a2) > 0 ? 1 : -1};
                        const Vec3 lateral = forward.x ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
                        leaf_blade(actual_tip, forward, lateral, blade_len);
                        leaf_blade(actual_tip, lateral, Vec3{0, 1, 0}, blade_len);
                        leaf_blade(actual_tip, Vec3{-lateral.x, 0, -lateral.z}, Vec3{0, 1, 0}, blade_len);
                        if (is_willow) {
                            leaf_blade(actual_tip, Vec3{0, -1, 0}, forward, blade_len);
                            hang_vine(actual_tip, 5 + int(rnd() * 7));
                            hang_vine({actual_tip.x + lateral.x, actual_tip.y, actual_tip.z + lateral.z}, 3 + int(rnd() * 5));
                        } else if (plan.species == 1) {
                            leaf_blade(actual_tip, Vec3{0, -1, 0}, forward, std::min(4, blade_len));
                        } else {
                            leaf_blade(actual_tip, Vec3{0, 1, 0}, forward, blade_len);
                            leaf_blade(twig_start, Vec3{-forward.x, 0, -forward.z}, lateral, std::max(3, blade_len - 1));
                            if (is_cherry && rnd() < 0.55) {
                                hang_vine(actual_tip, 2 + int(rnd() * 2));
                            } else if (is_jungle && rnd() < 0.45) {
                                hang_vine(actual_tip, 4 + int(rnd() * 7));
                            }
                        }
                    }
                }
            }

            // Crown apex radial leader shoots
            const Vec3 top = bt.spine[std::size_t(std::max(0, hk - 1))];
            const int top_shoots = (hk < 27) ? 3 : 6;
            const double shoot_len = ((hk < 27) ? 2.0 : 4.2) * (plan.dead ? 0.65 : 1.0);
            for (int i = 0; i < top_shoots; ++i) {
                const double a = tau * (double(i) / double(top_shoots) + 0.05 * rnd());
                const Vec3 tip = step_branch_line(top, {
                    top.x + std::int64_t(std::llround(std::cos(a) * shoot_len)),
                    top.y + 1 + int(rnd() * (hk < 27 ? 2 : 3)),
                    top.z + std::int64_t(std::llround(std::sin(a) * shoot_len))
                }, 1);
                const Vec3 out = (std::abs(std::cos(a)) > std::abs(std::sin(a)))
                    ? Vec3{std::cos(a) > 0 ? 1 : -1, 0, 0}
                    : Vec3{0, 0, std::sin(a) > 0 ? 1 : -1};
                const Vec3 side = out.x ? Vec3{0, 0, 1} : Vec3{1, 0, 0};
                leaf_blade(tip, out, side, blade_len);
                leaf_blade(tip, Vec3{0, 1, 0}, side, blade_len);
            }
        }
    }

    for (const auto& [p, v] : tree.blocks) {
        const auto a = address_of(p);
        tree.by_chunk[a.chunk].push_back({index(a.x, a.y, a.z), v});
    }
    tree.finalize_index();
    return tree;
}

namespace {
struct BushPlan {
    bool valid = false, dead = false;
    std::int64_t x = 0, z = 0;
    int ground_y = 0, base_y = 0, height = 0, radius = 0, stems = 3;
    Voxel bark = oak_bark, leaves = bush_leaves;
    std::uint64_t detail_seed = 0;
};

BushPlan plan_world_bush(std::int64_t bx, std::int64_t bz, std::uint64_t wseed, TerrainVersion version) noexcept {
    BushPlan out{};
    if (version != TerrainVersion::realistic) return out;
    const std::uint64_t sm = mix(wseed ^ 0xB05477EED9E3779BULL);
    std::uint64_t s = mix(static_cast<std::uint64_t>(bx) ^ mix(static_cast<std::uint64_t>(bz) + (0x4B1DULL ^ sm)));
    auto rnd = [&] { s = mix(s); return double(s % 1000000) / 1000000.0; };

    const double xx = double(bx * bush_grid_step) + 8.0 + rnd() * double(bush_grid_step - 16);
    const double zz = double(bz * bush_grid_step) + 8.0 + rnd() * double(bush_grid_step - 16);
    if ((std::abs(xx) < 88.0 && std::abs(zz) < 88.0) ||
        xx < -coordinate_limit + 48 || xx >= coordinate_limit - 48 ||
        zz < -coordinate_limit + 48 || zz >= coordinate_limit - 48) {
        return out;
    }
    const auto x = std::int64_t(std::floor(xx));
    const auto z = std::int64_t(std::floor(zz));
    EarthColumn col{};
    if (!probe_cached_realistic_column(x, z, wseed, col)) {
        int rgy = 0, rwy = 0;
        sample_realistic_heights_only(x, z, wseed, rgy, rwy);
        if (rwy > rgy || rgy < -48 || rgy > 13400) return out;
        col = sample_realistic_column(x, z, wseed);
    }
    if (col.water_y > col.ground_y || col.ground_y < -48 || col.ground_y > 13400 || col.slope >= 9) return out;
    if (col.biome == Biome::glacier) return out;

    const unsigned roll = unsigned((mix(s ^ 0x99117733ULL) >> 16) % 100u);
    auto bush_pct_for = [](Biome b, int gy) noexcept -> unsigned {
        switch (b) {
            case Biome::glacier:             return 0u;
            case Biome::shrubland:           return 72u;
            case Biome::tropical_rainforest: return 64u;
            case Biome::willow_fen:
            case Biome::oasis:               return 58u;
            case Biome::cherry_blossom_grove:
            case Biome::redwood_forest:
            case Biome::forest:
            case Biome::autumn_woodland:     return 48u;
            case Biome::savanna:
            case Biome::birch_grove:
            case Biome::taiga:
            case Biome::larch_taiga:
            case Biome::karst:
            case Biome::temperate:
            case Biome::wetland:             return 40u;
            case Biome::steppe:
            case Biome::tundra:
            case Biome::dead_forest:         return 26u;
            case Biome::alpine:              return (gy < 12600) ? 22u : 0u;
            case Biome::badlands:            return 18u;
            case Biome::desert:
            case Biome::red_desert:
            case Biome::volcanic_wastes:     return 10u;
            default:                         return 32u;
        }
    };
    const auto nb_a = cached_realistic_column(
        std::clamp(x + 32, -coordinate_limit, coordinate_limit - 1),
        std::clamp(z + 32, -coordinate_limit, coordinate_limit - 1), wseed);
    const auto nb_b = cached_realistic_column(
        std::clamp(x - 32, -coordinate_limit, coordinate_limit - 1),
        std::clamp(z - 32, -coordinate_limit, coordinate_limit - 1), wseed);
    const unsigned spawn_pct = (2u * bush_pct_for(col.biome, col.ground_y) +
                                bush_pct_for(nb_a.biome, nb_a.ground_y) +
                                bush_pct_for(nb_b.biome, nb_b.ground_y)) / 4u;
    if (roll >= spawn_pct) return out;
    Biome bush_biome = col.biome;
    if (((s >> 24) % 100u) < 32u) {
        const Biome cand = ((s >> 32) & 1u) ? nb_a.biome : nb_b.biome;
        if (cand != Biome::glacier) bush_biome = cand;
    }

    // Avoid growing directly inside a nearby tree's trunk collar:
    const std::int64_t tgx = floor_div(x, 80), tgz = floor_div(z, 80);
    const auto td = describe_world_tree(version, tgx, tgz, wseed);
    if (td.valid) {
        const double dx = double(x - td.x), dz = double(z - td.z);
        const double min_sep = td.trunk_radius + 4.5;
        if (dx * dx + dz * dz < min_sep * min_sep) return out;
    }

    int ny_m = 0, wy_m = 0, ny_p = 0, wy_p = 0;
    sample_realistic_heights_only(x - 2, z, wseed, ny_m, wy_m);
    if (wy_m > ny_m) return out;
    sample_realistic_heights_only(x + 2, z, wseed, ny_p, wy_p);
    if (wy_p > ny_p || std::abs(ny_p - ny_m) > 8) return out;
    if (!is_solid_material(sample_realistic_voxel(col, x, col.ground_y, z, false, wseed)) ||
        !is_solid_material(sample_realistic_voxel(col, x, col.ground_y - 2, z, false, wseed))) {
        return out;
    }

    const unsigned kind_roll = unsigned((mix(s ^ 0x55AA33CCULL) >> 12) % 100u);
    bool dead = false;
    Voxel bark = oak_bark;
    Voxel leaves = bush_leaves;
    switch (bush_biome) {
        case Biome::desert:
        case Biome::red_desert:
        case Biome::volcanic_wastes:
            dead = true; bark = dead_bark; leaves = air;
            break;
        case Biome::dead_forest:
            dead = (kind_roll < 85); bark = dead ? dead_bark : spruce_bark; leaves = dead ? Voxel(air) : Voxel(berry_bush_leaves);
            break;
        case Biome::badlands:
            dead = (kind_roll < 65); bark = dead ? dead_bark : acacia_bark; leaves = dead ? Voxel(air) : Voxel(bush_leaves);
            break;
        case Biome::savanna:
        case Biome::shrubland:
            dead = (kind_roll < 22);
            bark = dead ? dead_bark : acacia_bark;
            leaves = dead ? Voxel(air) : Voxel((kind_roll < 46) ? acacia_leaves : ((kind_roll < 82) ? bush_leaves : flowering_bush_leaves));
            break;
        case Biome::cherry_blossom_grove:
            bark = cherry_bark;
            leaves = (kind_roll < 62) ? flowering_bush_leaves : ((kind_roll < 82) ? cherry_leaves : bush_leaves);
            break;
        case Biome::tropical_rainforest:
        case Biome::oasis:
            bark = jungle_bark;
            leaves = (kind_roll < 42) ? flowering_bush_leaves : ((kind_roll < 74) ? bush_leaves : berry_bush_leaves);
            break;
        case Biome::taiga:
        case Biome::larch_taiga:
        case Biome::tundra:
        case Biome::redwood_forest:
            bark = (bush_biome == Biome::redwood_forest) ? redwood_bark : spruce_bark;
            leaves = (kind_roll < 56) ? berry_bush_leaves : bush_leaves;
            break;
        case Biome::willow_fen:
        case Biome::wetland:
            bark = willow_bark;
            leaves = (kind_roll < 45) ? willow_leaves : ((kind_roll < 78) ? bush_leaves : berry_bush_leaves);
            break;
        case Biome::autumn_woodland:
            bark = maple_bark;
            leaves = (kind_roll < 48) ? berry_bush_leaves : ((kind_roll < 76) ? bush_leaves : flowering_bush_leaves);
            break;
        default:
            bark = oak_bark;
            leaves = (kind_roll < 52) ? bush_leaves : ((kind_roll < 80) ? flowering_bush_leaves : berry_bush_leaves);
            break;
    }

    const int h = 7 + int(rnd() * (col.biome == Biome::tundra || col.biome == Biome::alpine ? 6.0 : 11.0)); // 7..17 voxels (0.7..1.7 m)
    const int rad = std::clamp(3 + h / 2 + int(rnd() * 2.5), 4, 12);
    out.valid = true;
    out.dead = dead;
    out.x = x;
    out.z = z;
    out.ground_y = col.ground_y;
    out.base_y = col.ground_y + 1;
    out.height = h;
    out.radius = rad;
    out.stems = 2 + int(rnd() * 3.8); // 2..5 woody stems
    out.bark = bark;
    out.leaves = leaves;
    out.detail_seed = mix(s ^ 0xA3C59AC3ULL);
    return out;
}
} // namespace

DistantBushSummary describe_world_bush(TerrainVersion version, std::int64_t bx, std::int64_t bz, std::uint64_t wseed) noexcept {
    if (version != TerrainVersion::realistic) return {};
    struct BushSummaryEntry {
        std::int64_t bx = 0x7fffffffffffffffLL, bz = 0x7fffffffffffffffLL;
        std::uint64_t seed = 0;
        DistantBushSummary summary{};
    };
    thread_local std::array<BushSummaryEntry, 32> tls_bushes{};
    thread_local unsigned tls_hand = 0;
    for (const auto& e : tls_bushes) {
        if (e.bx == bx && e.bz == bz && e.seed == wseed) return e.summary;
    }
    const auto plan = plan_world_bush(bx, bz, wseed, version);
    DistantBushSummary s{};
    if (plan.valid) {
        s.valid = true;
        s.dead = plan.dead;
        s.x = plan.x;
        s.base_y = plan.base_y;
        s.z = plan.z;
        s.height = plan.height;
        s.radius = plan.radius;
        s.bark = plan.bark;
        s.leaves = plan.leaves;
    }
    tls_bushes[tls_hand++ & 31u] = {bx, bz, wseed, s};
    return s;
}

OrganicTree generate_world_bush(std::int64_t bx, std::int64_t bz, std::uint64_t wseed, TerrainVersion version) {
    OrganicTree bush;
    const auto plan = plan_world_bush(bx, bz, wseed, version);
    if (!plan.valid) return bush;

    std::uint64_t rseed = plan.detail_seed;
    auto rnd = [&] { rseed = mix(rseed); return double(rseed % 1000000) / 1000000.0; };
    constexpr double tau = 6.283185307179586;

    const std::int64_t cell_min_x = bx * bush_grid_step + 1;
    bush.blocks.reserve(512);
    const std::int64_t cell_max_x = bx * bush_grid_step + bush_grid_step - 2;
    const std::int64_t cell_min_z = bz * bush_grid_step + 1;
    const std::int64_t cell_max_z = bz * bush_grid_step + bush_grid_step - 2;

    bush.ground_y = plan.ground_y;
    bush.collar_y = plan.base_y;
    bush.height = plan.height;
    bush.trunks = plan.stems;
    bush.roots = 1;

    std::array<int, bush_grid_step * bush_grid_step> bush_gh;
    bush_gh.fill(std::numeric_limits<int>::min());
    auto put_wood = [&](Vec3 p) {
        if (!valid_voxel_position(p) || p.x < cell_min_x || p.x > cell_max_x || p.z < cell_min_z || p.z > cell_max_z) return;
        bush.blocks[p] = plan.bark;
    };
    auto put_leaf = [&](Vec3 p) {
        if (plan.dead || plan.leaves == air) return;
        if (!valid_voxel_position(p) || p.x < cell_min_x || p.x > cell_max_x || p.z < cell_min_z || p.z > cell_max_z) return;
        const std::int64_t dx = p.x - bx * bush_grid_step;
        const std::int64_t dz = p.z - bz * bush_grid_step;
        int min_clear_y = 0;
        if (dx >= 0 && dx < bush_grid_step && dz >= 0 && dz < bush_grid_step) {
            int& slot = bush_gh[std::size_t(dz * bush_grid_step + dx)];
            if (slot == std::numeric_limits<int>::min()) {
                const auto rcol = cached_realistic_column(p.x, p.z, wseed);
                slot = (rcol.water_y > rcol.ground_y) ? std::numeric_limits<int>::max() : rcol.ground_y;
            }
            min_clear_y = slot;
        } else {
            const auto rcol = cached_realistic_column(p.x, p.z, wseed);
            min_clear_y = (rcol.water_y > rcol.ground_y) ? std::numeric_limits<int>::max() : rcol.ground_y;
        }
        if (p.y <= std::int64_t(min_clear_y)) return;
        bush.blocks.try_emplace(p, plan.leaves);
    };
    auto step_stem = [&](Vec3 a, Vec3 b) -> Vec3 {
        Vec3 cur = a;
        put_wood(cur);
        const auto dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
        const int steps = int(std::max({std::abs(dx), std::abs(dy), std::abs(dz)}));
        for (int i = 1; i <= steps; ++i) {
            const double f = double(i) / double(steps);
            const Vec3 goal{
                std::clamp(a.x + std::int64_t(std::llround(double(dx) * f)), cell_min_x + 2, cell_max_x - 2),
                a.y + std::int64_t(std::llround(double(dy) * f)),
                std::clamp(a.z + std::int64_t(std::llround(double(dz) * f)), cell_min_z + 2, cell_max_z - 2)
            };
            while (cur.x != goal.x) { cur.x += (cur.x < goal.x ? 1 : -1); put_wood(cur); }
            while (cur.y != goal.y) { cur.y += (cur.y < goal.y ? 1 : -1); put_wood(cur); }
            while (cur.z != goal.z) { cur.z += (cur.z < goal.z ? 1 : -1); put_wood(cur); }
        }
        return cur;
    };
    auto leaf_tuft = [&](Vec3 c, int rxz, int ry) {
        if (plan.dead || plan.leaves == air) return;
        for (int dy = -ry; dy <= ry; ++dy) {
            for (int dz = -rxz; dz <= rxz; ++dz) {
                for (int dx = -rxz; dx <= rxz; ++dx) {
                    const double nx = double(dx) / double(std::max(1, rxz)) + 0.01;
                    const double ny = double(dy) / double(std::max(1, ry));
                    const double nz = double(dz) / double(std::max(1, rxz)) - 0.01;
                    if (nx * nx + ny * ny * 1.15 + nz * nz <= 1.12) {
                        put_leaf({c.x + dx, c.y + dy, c.z + dz});
                    }
                }
            }
        }
    };

    // Underground root anchor (3 voxels deep into soil) + root crown collar:
    for (int ry = -3; ry <= 1; ++ry) {
        put_wood({plan.x, std::int64_t(plan.ground_y) + ry, plan.z});
    }

    const double a0 = rnd() * tau;
    const Vec3 collar{plan.x, plan.base_y, plan.z};
    for (int st = 0; st < plan.stems; ++st) {
        const double ang = a0 + tau * (double(st) / double(plan.stems)) + (rnd() - 0.5) * 0.45;
        const double reach = double(plan.radius) * (0.55 + 0.35 * rnd());
        const int sh = std::max(4, int(std::llround(double(plan.height) * (0.65 + 0.35 * rnd()))));
        const Vec3 mid{
            plan.x + std::int64_t(std::llround(std::cos(ang) * reach * 0.55)),
            plan.base_y + std::max(2, sh / 2),
            plan.z + std::int64_t(std::llround(std::sin(ang) * reach * 0.55))
        };
        const Vec3 tip{
            plan.x + std::int64_t(std::llround(std::cos(ang) * reach)),
            plan.base_y + sh - (plan.dead ? 0 : 1),
            plan.z + std::int64_t(std::llround(std::sin(ang) * reach))
        };
        const Vec3 mcur = step_stem(collar, mid);
        const Vec3 tcur = step_stem(mcur, tip);
        leaf_tuft(mcur, 2, 2);
        leaf_tuft(tcur, std::clamp(plan.radius / 3 + 1, 2, 3), 2);

        // Forked lateral woody twigs (visible on thorny dead bushes and anchoring outer foliage on live shrubs!)
        const int forks = 1 + int(rnd() * 2.0);
        for (int fk = 0; fk < forks; ++fk) {
            const double fa = ang + (fk == 0 ? 0.75 : -0.75) + (rnd() - 0.5) * 0.25;
            const double flen = std::max(2.0, reach * 0.52);
            const Vec3 ftip = step_stem(mcur, {
                mcur.x + std::int64_t(std::llround(std::cos(fa) * flen)),
                mcur.y + 1 + int(rnd() * 2.0),
                mcur.z + std::int64_t(std::llround(std::sin(fa) * flen))
            });
            leaf_tuft(ftip, 2, 2);
            bush.branch_levels = 2;
        }
    }
    // Central crown dome bridging the multi-stem canopy smoothly:
    leaf_tuft({plan.x, plan.base_y + std::max(2, plan.height / 2), plan.z},
              std::clamp(plan.radius / 2, 2, 4), std::max(2, plan.height / 3));

    for (const auto& [p, v] : bush.blocks) {
        const auto a = address_of(p);
        bush.by_chunk[a.chunk].push_back({index(a.x, a.y, a.z), v});
    }
    bush.finalize_index();
    return bush;
}

std::shared_ptr<const OrganicTree> cached_world_bush(TerrainVersion version, std::int64_t bx, std::int64_t bz, std::uint64_t wseed) {
    if (version != TerrainVersion::realistic || !describe_world_bush(version, bx, bz, wseed).valid) return {};
    struct BushCacheEntry {
        std::int64_t bx = 0x7fffffffffffffffLL, bz = 0x7fffffffffffffffLL;
        std::uint64_t seed = 0;
        std::shared_ptr<const OrganicTree> bush;
    };
    thread_local std::array<BushCacheEntry, 16> tls_cache{};
    thread_local unsigned tls_hand = 0;
    for (const auto& e : tls_cache) {
        if (e.bush && e.bx == bx && e.bz == bz && e.seed == wseed) return e.bush;
    }
    struct Shard {
        std::mutex m;
        std::array<BushCacheEntry, 64> slots{};
        std::array<std::uint8_t, 16> hands{};
    };
    static std::array<Shard, 32> shards;
    const std::uint64_t h = mix(static_cast<std::uint64_t>(bx) ^ mix(static_cast<std::uint64_t>(bz) + 0x7F4A7C15ULL) ^ wseed);
    auto& shard = shards[h & 31u];
    const std::size_t set_idx = static_cast<std::size_t>((h >> 5) & 15u);
    const std::size_t base_slot = set_idx * 4u;
    {
        std::lock_guard lock(shard.m);
        for (std::size_t w = 0; w < 4u; ++w) {
            const auto& s = shard.slots[base_slot + w];
            if (s.bush && s.bx == bx && s.bz == bz && s.seed == wseed) {
                tls_cache[tls_hand++ & 15u] = s;
                return s.bush;
            }
        }
    }
    auto built = std::make_shared<const OrganicTree>(generate_world_bush(bx, bz, wseed, version));
    if (built->blocks.empty()) built.reset();
    if (built) {
        const BushCacheEntry entry{bx, bz, wseed, built};
        {
            std::lock_guard lock(shard.m);
            const std::size_t way = shard.hands[set_idx]++ & 3u;
            shard.slots[base_slot + way] = entry;
        }
        tls_cache[tls_hand++ & 15u] = entry;
    }
    return built;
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
std::optional<VoxelBond> make_voxel_bond(Vec3 a,Vec3 b) noexcept {
    if(!valid_voxel_position(a) || !valid_voxel_position(b))return std::nullopt;
    if(a.y==b.y && a.z==b.z && (a.x+1==b.x || b.x+1==a.x))
        return VoxelBond{a.x<b.x?a:b,0};
    if(a.x==b.x && a.z==b.z && (a.y+1==b.y || b.y+1==a.y))
        return VoxelBond{a.y<b.y?a:b,1};
    if(a.x==b.x && a.y==b.y && (a.z+1==b.z || b.z+1==a.z))
        return VoxelBond{a.z<b.z?a:b,2};
    return std::nullopt;
}
bool valid_voxel_bond(VoxelBond bond) noexcept {
    if(!valid_voxel_position(bond.first) || bond.axis>2)return false;
    if(bond.axis==0)return bond.first.x<coordinate_limit-1;
    if(bond.axis==1)return bond.first.y<vertical_coordinate_limit-1;
    return bond.first.z<coordinate_limit-1;
}
Vec3 voxel_bond_other(VoxelBond bond) noexcept {
    if(!valid_voxel_bond(bond))return bond.first;
    Vec3 other=bond.first;
    if(bond.axis==0)++other.x;
    else if(bond.axis==1)++other.y;
    else if(bond.axis==2)++other.z;
    return other;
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
    } else if(terrain_==TerrainVersion::flat) {
        if(base>flat_ground_y)return air;
        if(base+chunk_edge-1 < flat_ground_y-12)return stone;
    } else if(terrain_==TerrainVersion::islands) {
        if(base>islands_max_world_y+40)return air;
        if(base+chunk_edge-1 < islands_min_world_y)return air;
    } else if(terrain_==TerrainVersion::realistic) {
        if(base+chunk_edge-1 <= realistic_stone_floor)return stone;
        if(base > realistic_sky_top)return air;
        const int min_gy = realistic_chunk_min_ground_y(c.x, c.z, seed_);
        const int max_sy = realistic_chunk_max_surf_y(c.x, c.z, seed_);
        const int tree_pad = (min_gy >= 13500) ? 0 : 224;
        if(base > std::int64_t(max_sy) + tree_pad)return air;
    } else if(terrain_==TerrainVersion::biomes) {
        if(base>464)return air;
        if(base+chunk_edge-1 < -160)return stone;
        const auto cec = cached_chunk_earth_columns(c.x, c.z);
        if(base > std::int64_t(cec->max_surf_y) + 224)return air;
        if(base + chunk_edge - 1 < std::int64_t(cec->min_ground_y) - 52)return stone;
    } else {
        if(base>160)return air;
        if(base+chunk_edge-1 < -64)return stone;
    }
    return std::nullopt;
}
Chunk World::generate_chunk(Vec3 c) const {
    Chunk out{};
    if(terrain_==TerrainVersion::flat) { generate_flat_chunk(c,out); return out; }
    if(terrain_==TerrainVersion::islands) { generate_islands_chunk(c,out,seed_); return out; }
    if(terrain_==TerrainVersion::realistic) { generate_realistic_chunk(c,seed_,out); return out; }
    const auto base_y = c.y * chunk_edge;
    if(terrain_!=TerrainVersion::legacy) {
        const auto sky_top=(terrain_==TerrainVersion::biomes)?std::int64_t{464}:std::int64_t{160};
        const auto stone_floor=(terrain_==TerrainVersion::biomes)?std::int64_t{-160}:std::int64_t{-64};
        if(base_y>sky_top) { out.fill(air); return out; }
        if(base_y+chunk_edge-1 < stone_floor) { out.fill(stone); return out; }
        if(terrain_==TerrainVersion::biomes) {
            const auto cec = cached_chunk_earth_columns(c.x, c.z);
            if(base_y > std::int64_t(cec->max_surf_y) + 224) {
                out.fill(air);
                return out;
            }
            if(base_y + chunk_edge - 1 < std::int64_t(cec->min_ground_y) - 52) {
                out.fill(stone);
                return out;
            }
            if(base_y > std::int64_t(cec->max_surf_y)) {
                out.fill(air);
            } else {
                for(int z=0;z<chunk_edge;++z) for(int x=0;x<chunk_edge;++x) {
                    const auto wx=c.x*chunk_edge+x, wz=c.z*chunk_edge+z;
                    const auto& col=cec->cols[std::size_t(z*chunk_edge+x)];
                    for(int y=0;y<chunk_edge;++y) {
                        const auto wy=base_y+y;
                        out[index(x,y,z)]=sample_earth_voxel(col,wx,wy,wz,false);
                    }
                }
            }
            if(base_y <= std::int64_t(cec->max_surf_y) + 224 && base_y + chunk_edge - 1 >= std::int64_t(cec->min_ground_y) - 16) {
                for(const auto& tree:organic_near(c.x*chunk_edge+8,c.z*chunk_edge+8,true,false,true)) {
                    auto it=tree->by_chunk.find(c);if(it==tree->by_chunk.end())continue;
                    for(auto [i,v]:it->second) out[i]=overlay_tree(out[i],v);
                }
            }
            return out;
        }
        if(terrain_==TerrainVersion::organic || terrain_==TerrainVersion::expanded || terrain_==TerrainVersion::canopy) {
            for(int z=0;z<chunk_edge;++z) for(int x=0;x<chunk_edge;++x) {
                auto wx=c.x*chunk_edge+x,wz=c.z*chunk_edge+z;int h=natural_height(wx,wz,seed_);
                for(int y=0;y<chunk_edge;++y) {
                    auto wy=base_y+y;
                    out[index(x,y,z)]=ground(wy,h);
                }
            }
            for(const auto& tree:organic_near(c.x*chunk_edge+8,c.z*chunk_edge+8,terrain_!=TerrainVersion::organic,terrain_==TerrainVersion::canopy,false,seed_,terrain_)) {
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
    if(!valid_voxel_position(p) || current==air || current==water || is_grain(current) || is_water(current))return false;
    if(terrain_==TerrainVersion::flat) {
        return p.y<=flat_ground_y-4 && current==sample_flat_voxel(p.y);
    }
    if(terrain_==TerrainVersion::islands) {
        if(p.y>islands_max_world_y || p.y<islands_min_world_y)return false;
        const auto col=sample_island_column(p.x,p.z,seed_);
        if(sample_island_voxel(col,p.x,p.y,p.z,seed_)!=current)return false;
        return (col.lower.valid() && p.y>=col.lower.bot_y+2 && p.y<=col.lower.top_y-3) ||
               (col.upper.valid() && p.y>=col.upper.bot_y+2 && p.y<=col.upper.top_y-3);
    }
    if(terrain_==TerrainVersion::realistic) {
        if(p.y>realistic_sky_top)return false;
        const auto col=cached_realistic_column(p.x,p.z,seed_);
        if(p.y>std::int64_t(col.ground_y)-4)return false;
        return current==sample_realistic_voxel(col,p.x,p.y,p.z,false,seed_);
    }
    const auto sky_top=(terrain_==TerrainVersion::biomes)?std::int64_t{464}:std::int64_t{160};
    if(p.y>sky_top)return false;
    if(terrain_==TerrainVersion::biomes) {
        const auto col=cached_biomes_column(p.x,p.z);
        if(p.y>std::int64_t(col.ground_y)-4)return false;
        return current==sample_earth_voxel(col,p.x,p.y,p.z,false);
    }
    const auto h=terrain_==TerrainVersion::legacy?height(p.x,p.z):natural_height(p.x,p.z,seed_);
    if(p.y>std::int64_t(h)-4)return false;
    // Only the original ground material is a boundary condition: a block of a
    // different material placed in an excavated cave is not made immovable.
    Voxel generated=terrain_==TerrainVersion::legacy?generated_voxel(p):ground(p.y,h);
    return current==generated;
}
bool World::is_intact_ground_anchor(Vec3 p,Voxel current) const noexcept {
    if(!valid_voxel_position(p) || current==air || current==water || is_grain(current) || is_water(current))return false;
    const Voxel mv=material_of(current);
    if(is_foliage(mv) || is_wood_or_bark_material(mv)) {
        return false;
    }
    if(terrain_==TerrainVersion::flat) {
        return p.y<=flat_ground_y && current==sample_flat_voxel(p.y);
    }
    if(terrain_==TerrainVersion::islands) {
        if(p.y>islands_max_world_y || p.y<islands_min_world_y)return false;
        const auto col=sample_island_column(p.x,p.z,seed_);
        if(sample_island_voxel(col,p.x,p.y,p.z,seed_)!=current)return false;
        return (col.lower.valid() && p.y>=col.lower.bot_y && p.y<=col.lower.top_y) ||
               (col.upper.valid() && p.y>=col.upper.bot_y && p.y<=col.upper.top_y);
    }
    if(terrain_==TerrainVersion::realistic) {
        if(p.y>realistic_sky_top)return false;
        const auto col=cached_realistic_column(p.x,p.z,seed_);
        if(p.y>std::int64_t(col.ground_y))return false;
        return current==sample_realistic_voxel(col,p.x,p.y,p.z,p.y==std::int64_t(col.ground_y),seed_);
    }
    const auto sky_top=(terrain_==TerrainVersion::biomes)?std::int64_t{464}:std::int64_t{160};
    if(p.y>sky_top)return false;
    if(terrain_==TerrainVersion::biomes) {
        const auto col=cached_biomes_column(p.x,p.z);
        if(p.y>std::int64_t(col.ground_y))return false;
        return current==sample_earth_voxel(col,p.x,p.y,p.z,p.y==std::int64_t(col.ground_y));
    }
    const auto h=terrain_==TerrainVersion::legacy?height(p.x,p.z):natural_height(p.x,p.z,seed_);
    if(p.y>std::int64_t(h))return false;
    Voxel generated=terrain_==TerrainVersion::legacy?generated_voxel(p):ground(p.y,h);
    return current==generated;
}
Voxel World::get(Vec3 p) const {
    auto a = address_of(p);
    auto it = chunks_.find(a.chunk);
    if(it!=chunks_.end()) return it->second[index(a.x,a.y,a.z)];
    if(terrain_==TerrainVersion::legacy) return generated_voxel(p);
    if(terrain_==TerrainVersion::flat) return sample_flat_voxel(p.y);
    if(terrain_==TerrainVersion::islands) return sample_islands_world_voxel(p,seed_);
    if(terrain_==TerrainVersion::realistic) return sample_realistic_world_voxel(p,seed_);
    const auto sky_top=(terrain_==TerrainVersion::biomes)?std::int64_t{464}:std::int64_t{160};
    const auto stone_floor=(terrain_==TerrainVersion::biomes)?std::int64_t{-160}:std::int64_t{-64};
    if(p.y>sky_top) return air;
    if(p.y<stone_floor) return stone;
    if(terrain_==TerrainVersion::biomes) {
        const std::int64_t cx=floor_div(p.x,chunk_edge), cz=floor_div(p.z,chunk_edge);
        const auto cec=cached_chunk_earth_columns(cx,cz);
        const int lx=int(p.x-cx*chunk_edge), lz=int(p.z-cz*chunk_edge);
        const auto& col=cec->cols[std::size_t(lz*chunk_edge+lx)];
        Voxel v=sample_earth_voxel(col,p.x,p.y,p.z,false);
        if(p.y >= std::int64_t(cec->min_ground_y) - 16 && p.y <= std::int64_t(cec->max_surf_y) + 224) {
            for(const auto& tree:organic_near(p.x,p.z,true,false,true)) {
                auto tit=tree->blocks.find(p);
                if(tit!=tree->blocks.end()) v=overlay_tree(v,tit->second);
            }
        }
        return v;
    }
    if(terrain_==TerrainVersion::organic || terrain_==TerrainVersion::expanded || terrain_==TerrainVersion::canopy) {
        int h=natural_height(p.x,p.z,seed_);Voxel v=ground(p.y,h);
        for(const auto& tree:organic_near(p.x,p.z,terrain_!=TerrainVersion::organic,terrain_==TerrainVersion::canopy,false,seed_,terrain_)) {auto it=tree->blocks.find(p);if(it!=tree->blocks.end()) v=overlay_tree(v,it->second);}
        return v;
    }
    return natural_voxel(p,nearby_trees(p.x,p.z),natural_height(p.x,p.z),terrain_);
}
Voxel World::view_get(Vec3 p) const {
    auto it=overlay_.find(p);return it==overlay_.end()?material_of(get(p)):it->second;
}
Chunk World::view_chunk(Vec3 c) const {
    auto mod = chunks_.find(c);
    Chunk out = (mod != chunks_.end()) ? mod->second : chunk(c);
    if(mod != chunks_.end()) {
        for(auto& v : out) v = material_of(v);
    }
    auto it = overlay_chunks_.find(c);
    if(it != overlay_chunks_.end()) for(auto [n, v] : it->second) out[n] = v;
    return out;
}
std::optional<SkyOccluders> World::cached_sky_layers(std::int64_t x,std::int64_t z) const noexcept {
    if(!valid_chunk_position({x,0,z}))return std::nullopt;
    auto cached=sky_cache_.find(Vec3{x,0,z});
    if(cached==sky_cache_.end())return std::nullopt;
    return cached->second;
}
bool World::has_sky_column_overrides(std::int64_t x,std::int64_t z) const noexcept {
    const Vec3 key{x,0,z};
    return modified_columns_.contains(key) || overlay_columns_.contains(key);
}
void World::store_sky_layers(std::int64_t x,std::int64_t z,const SkyOccluders& sky) const {
    if(!valid_chunk_position({x,0,z}))return;
    const Vec3 key{x,0,z};
    if(sky_cache_.size()>=16384 && !sky_cache_.contains(key))sky_cache_.erase(sky_cache_.begin());
    sky_cache_[key]=sky;
}
SkyOccluders World::compute_procedural_sky_layers(std::int64_t x,std::int64_t z) const {
    SkyOccluders result;
    result.all.fill(-vertical_coordinate_limit - 1);
    result.solid.fill(-vertical_coordinate_limit - 1);

    // O(column) exact procedural sky-occluder evaluation for Realistic & Biomes:
    // avoids synthesizing dozens/hundreds of 4096-voxel 3D chunks on steep mountains & karst portals far from (0,0)!
    if(terrain_ == TerrainVersion::realistic) {
        const std::int64_t wx0 = x * chunk_edge;
        const std::int64_t wz0 = z * chunk_edge;
        const int min_gy = realistic_chunk_min_ground_y(x, z, seed_);
        const int max_sy = realistic_chunk_max_surf_y(x, z, seed_);
        if(min_gy < 13500) {
            const std::int64_t gx_lo = floor_div(wx0 - 78, 80);
            const std::int64_t gx_hi = floor_div(wx0 + 14, 80);
            const std::int64_t gz_lo = floor_div(wz0 - 78, 80);
            const std::int64_t gz_hi = floor_div(wz0 + 14, 80);
            for(std::int64_t tgz = gz_lo; tgz <= gz_hi; ++tgz) {
                for(std::int64_t tgx = gx_lo; tgx <= gx_hi; ++tgx) {
                    const auto desc = describe_world_tree(TerrainVersion::realistic, tgx, tgz, seed_);
                    if(!desc.valid) continue;
                    const double reach = desc.crown_radius + std::abs(desc.lean_x) + std::abs(desc.lean_z) + 32.0;
                    if(double(wx0 + 16) < double(desc.x) - reach || double(wx0) > double(desc.x) + reach ||
                       double(wz0 + 16) < double(desc.z) - reach || double(wz0) > double(desc.z) + reach) {
                        continue;
                    }
                    const auto tree = cached_world_tree(TerrainVersion::realistic, tgx, tgz, seed_);
                    if(!tree || !tree->contains_column_xz(x, z)) continue;
                    auto col_it = tree->by_column.find({x, 0, z});
                    if(col_it == tree->by_column.end()) continue;
                    for(const std::int64_t cy : col_it->second) {
                        const std::int64_t base_y = cy * chunk_edge;
                        if(base_y + chunk_edge - 1 < std::int64_t(min_gy) - 6 ||
                           base_y > std::int64_t(max_sy) + 224) continue;
                        auto ch_it = tree->by_chunk.find({x, cy, z});
                        if(ch_it == tree->by_chunk.end()) continue;
                        for(const auto& [idx, tv] : ch_it->second) {
                            const int lx = int(idx & 15u);
                            const int lz = int((idx >> 4) & 15u);
                            const int ly = int((idx >> 8) & 15u);
                            const std::int64_t wy = base_y + ly;
                            const auto n = std::size_t(lx + 16 * lz);
                            result.all[n] = std::max(result.all[n], wy);
                            if(!is_sky_translucent(tv)) result.solid[n] = std::max(result.solid[n], wy);
                        }
                    }
                }
            }
        }
        if(min_gy < 13800) {
            const std::int64_t bx_lo = floor_div(wx0 - (bush_grid_step - 2), bush_grid_step);
            const std::int64_t bx_hi = floor_div(wx0 + 14, bush_grid_step);
            const std::int64_t bz_lo = floor_div(wz0 - (bush_grid_step - 2), bush_grid_step);
            const std::int64_t bz_hi = floor_div(wz0 + 14, bush_grid_step);
            for(std::int64_t tbz = bz_lo; tbz <= bz_hi; ++tbz) {
                for(std::int64_t tbx = bx_lo; tbx <= bx_hi; ++tbx) {
                    const auto bdesc = describe_world_bush(TerrainVersion::realistic, tbx, tbz, seed_);
                    if(!bdesc.valid) continue;
                    const std::int64_t reach = bdesc.radius + 10;
                    if(wx0 + 16 < bdesc.x - reach || wx0 > bdesc.x + reach ||
                       wz0 + 16 < bdesc.z - reach || wz0 > bdesc.z + reach) {
                        continue;
                    }
                    const auto bush = cached_world_bush(TerrainVersion::realistic, tbx, tbz, seed_);
                    if(!bush || !bush->contains_column_xz(x, z)) continue;
                    auto col_it = bush->by_column.find({x, 0, z});
                    if(col_it == bush->by_column.end()) continue;
                    for(const std::int64_t cy : col_it->second) {
                        const std::int64_t base_y = cy * chunk_edge;
                        auto ch_it = bush->by_chunk.find({x, cy, z});
                        if(ch_it == bush->by_chunk.end()) continue;
                        for(const auto& [idx, bv] : ch_it->second) {
                            const int lx = int(idx & 15u);
                            const int lz = int((idx >> 4) & 15u);
                            const int ly = int((idx >> 8) & 15u);
                            const std::int64_t wy = base_y + ly;
                            const auto n = std::size_t(lx + 16 * lz);
                            result.all[n] = std::max(result.all[n], wy);
                            if(!is_sky_translucent(bv)) result.solid[n] = std::max(result.solid[n], wy);
                        }
                    }
                }
            }
        }
        resolve_realistic_chunk_sky_occluders(x, z, seed_, result.all, result.solid);
        return result;
    }

    if(terrain_ == TerrainVersion::biomes) {
        const auto cec = cached_chunk_earth_columns(x, z);
        for(int lz = 0; lz < chunk_edge; ++lz) {
            for(int lx = 0; lx < chunk_edge; ++lx) {
                const auto n = std::size_t(lx + 16 * lz);
                const auto& col = cec->cols[n];
                result.solid[n] = col.ground_y;
                result.all[n] = (col.water_y > col.ground_y)
                    ? std::int64_t(col.water_y)
                    : std::int64_t(col.ground_y);
            }
        }
        for(const auto& tree : organic_near(x * chunk_edge + 8, z * chunk_edge + 8, true, false, true)) {
            if(!tree->contains_column_xz(x, z)) continue;
            auto col_it = tree->by_column.find({x, 0, z});
            if(col_it == tree->by_column.end()) continue;
            for(const std::int64_t cy : col_it->second) {
                const std::int64_t base_y = cy * chunk_edge;
                if(base_y > std::int64_t(cec->max_surf_y) + 224 ||
                   base_y + chunk_edge - 1 < std::int64_t(cec->min_ground_y) - 16) continue;
                auto ch_it = tree->by_chunk.find({x, cy, z});
                if(ch_it == tree->by_chunk.end()) continue;
                for(const auto& [idx, tv] : ch_it->second) {
                    const int lx = int(idx & 15u);
                    const int lz = int((idx >> 4) & 15u);
                    const int ly = int((idx >> 8) & 15u);
                    const std::int64_t wy = base_y + ly;
                    const auto n = std::size_t(lx + 16 * lz);
                    const auto& col = cec->cols[n];
                    const std::int64_t surf_top = std::max<std::int64_t>(col.ground_y, col.water_y);
                    if(wy <= surf_top) continue;
                    result.all[n] = std::max(result.all[n], wy);
                    if(!is_sky_translucent(tv)) result.solid[n] = std::max(result.solid[n], wy);
                }
            }
        }
        return result;
    }

    std::int64_t bottom_cy =
        (terrain_ == TerrainVersion::flat)    ? -2 :
        (terrain_ == TerrainVersion::islands) ? floor_div(islands_min_world_y, chunk_edge) : -5;
    std::int64_t top_cy =
        (terrain_ == TerrainVersion::flat)    ? 0 :
        (terrain_ == TerrainVersion::islands) ? floor_div(islands_max_world_y + 40, chunk_edge) : 10;
    std::int64_t max_unmod_cy = top_cy;
    std::int64_t min_unmod_cy = -vertical_chunk_limit - 1;
    if(terrain_ == TerrainVersion::islands) {
        const auto cic = cached_chunk_island_columns(x, z, seed_);
        if(cic->any_valid) {
            min_unmod_cy = floor_div(cic->min_bot_y, chunk_edge);
            max_unmod_cy = floor_div(cic->max_top_y, chunk_edge);
        } else {
            min_unmod_cy = top_cy + 1;
            max_unmod_cy = bottom_cy - 1;
        }
        const std::int64_t gx0 = floor_div(x * chunk_edge + 8, 80);
        const std::int64_t gz0 = floor_div(z * chunk_edge + 8, 80);
        for(std::int64_t dz = -1; dz <= 1; ++dz) for(std::int64_t dx = -1; dx <= 1; ++dx) {
            const auto tree = cached_island_tree(gx0 + dx, gz0 + dz, seed_);
            if(!tree || tree->blocks.empty()) continue;
            for(const auto& [tc, vec] : tree->by_chunk) {
                if(tc.x == x && tc.z == z && !vec.empty()) {
                    min_unmod_cy = std::min(min_unmod_cy, tc.y);
                    max_unmod_cy = std::max(max_unmod_cy, tc.y);
                }
            }
        }
        top_cy = max_unmod_cy;
        bottom_cy = std::max(bottom_cy, min_unmod_cy);
    }
    std::size_t remaining = 256;
    auto scan_chunk_y = [&](std::int64_t cy) {
        auto cells = generate_procedural_chunk({x, cy, z});
        for(int lz = 0; lz < 16; ++lz) for(int lx = 0; lx < 16; ++lx) {
            auto n = std::size_t(lx + 16 * lz);
            if(result.solid[n] != -vertical_coordinate_limit - 1) continue;
            for(int ly = 15; ly >= 0; --ly) {
                auto v = cells[index(lx, ly, lz)];
                if(v == air) continue;
                if(result.all[n] == -vertical_coordinate_limit - 1) result.all[n] = cy * 16 + ly;
                if(!is_sky_translucent(v)) { result.solid[n] = cy * 16 + ly; --remaining; break; }
            }
        }
    };
    for(std::int64_t cy = top_cy; cy >= bottom_cy && remaining; --cy) {
        if(terrain_ == TerrainVersion::islands && (cy > max_unmod_cy || cy < min_unmod_cy)) {
            continue;
        }
        scan_chunk_y(cy);
    }
    return result;
}
std::optional<SkyOccluders> World::sky_layers(std::int64_t x,std::int64_t z) const {
    if(!valid_chunk_position({x,0,z}))return std::nullopt;
    const Vec3 key{x,0,z};auto cached=sky_cache_.find(key);if(cached!=sky_cache_.end())return cached->second;
    if(!has_sky_column_overrides(x,z)) {
        auto result=compute_procedural_sky_layers(x,z);
        store_sky_layers(x,z,result);
        return result;
    }
    std::int64_t bottom_cy =
        (terrain_ == TerrainVersion::flat)    ? -2 :
        (terrain_ == TerrainVersion::islands) ? floor_div(islands_min_world_y, chunk_edge) :
        (terrain_ == TerrainVersion::biomes)  ? -11 : -5;
    std::int64_t top_cy =
        (terrain_ == TerrainVersion::flat)    ? 0 :
        (terrain_ == TerrainVersion::islands) ? floor_div(islands_max_world_y + 40, chunk_edge) :
        (terrain_ == TerrainVersion::biomes)  ? 29 : 10;
    std::int64_t max_unmod_cy = top_cy;
    std::int64_t min_unmod_cy = -vertical_chunk_limit - 1;
    if(terrain_ == TerrainVersion::realistic) {
        const int min_gy = realistic_chunk_min_ground_y(x, z, seed_);
        const int max_sy = realistic_chunk_max_surf_y(x, z, seed_);
        bottom_cy = floor_div(min_gy, chunk_edge) - 2;
        max_unmod_cy = floor_div(max_sy, chunk_edge);
        if(min_gy < 13500) {
            const std::int64_t wx0 = x * chunk_edge;
            const std::int64_t wz0 = z * chunk_edge;
            const std::int64_t gx0 = floor_div(wx0 + 8, 80);
            const std::int64_t gz0 = floor_div(wz0 + 8, 80);
            for(std::int64_t dz = -1; dz <= 1; ++dz) {
                for(std::int64_t dx = -1; dx <= 1; ++dx) {
                    const auto desc = describe_world_tree(TerrainVersion::realistic, gx0 + dx, gz0 + dz, seed_);
                    if(!desc.valid) continue;
                    const double reach = desc.crown_radius + std::abs(desc.lean_x) + std::abs(desc.lean_z) + 32.0;
                    if(double(wx0 + 16) < double(desc.x) - reach || double(wx0) > double(desc.x) + reach ||
                       double(wz0 + 16) < double(desc.z) - reach || double(wz0) > double(desc.z) + reach) {
                        continue;
                    }
                    const auto tree = cached_world_tree(TerrainVersion::realistic, gx0 + dx, gz0 + dz, seed_);
                    if(!tree || !tree->contains_column_xz(x, z)) continue;
                    auto col_it = tree->by_column.find({x, 0, z});
                    if(col_it != tree->by_column.end()) {
                        for(const std::int64_t cy : col_it->second) max_unmod_cy = std::max(max_unmod_cy, cy);
                    }
                }
            }
        }
        top_cy = max_unmod_cy;
    } else if(terrain_ == TerrainVersion::biomes) {
        const auto cec = cached_chunk_earth_columns(x, z);
        bottom_cy = std::max<std::int64_t>(-11, floor_div(cec->min_ground_y, chunk_edge) - 2);
        max_unmod_cy = floor_div(cec->max_surf_y, chunk_edge);
        for(const auto& tree : organic_near(x * chunk_edge + 8, z * chunk_edge + 8, true, false, true)) {
            if(!tree->contains_column_xz(x, z)) continue;
            auto col_it = tree->by_column.find({x, 0, z});
            if(col_it != tree->by_column.end()) {
                for(const std::int64_t cy : col_it->second) max_unmod_cy = std::max(max_unmod_cy, cy);
            }
        }
        top_cy = max_unmod_cy;
    }
    std::vector<std::int64_t> heights;
    for(std::int64_t y=bottom_cy;y<=top_cy;++y)heights.push_back(y);
    auto add=[&](Vec3 c) {
        if(c.x!=x || c.z!=z)return;
        heights.push_back(c.y);
        if(c.y <= bottom_cy && c.y > -vertical_chunk_limit && terrain_ != TerrainVersion::islands)heights.push_back(c.y-1);
    };
    auto collect=[&](const auto& columns) {
        auto it=columns.find(key);
        if(it!=columns.end())for(auto y:it->second)add({x,y,z});
    };
    collect(modified_columns_);collect(overlay_columns_);
    std::sort(heights.begin(),heights.end(),std::greater<>());
    heights.erase(std::unique(heights.begin(),heights.end()),heights.end());
    SkyOccluders result;result.all.fill(-vertical_coordinate_limit-1);result.solid.fill(-vertical_coordinate_limit-1);
    if(terrain_ == TerrainVersion::islands) {
        const auto cic = cached_chunk_island_columns(x, z, seed_);
        if(cic->any_valid) {
            min_unmod_cy = floor_div(cic->min_bot_y, chunk_edge);
            max_unmod_cy = floor_div(cic->max_top_y, chunk_edge);
        } else {
            min_unmod_cy = top_cy + 1;
            max_unmod_cy = bottom_cy - 1;
        }
        const std::int64_t gx0 = floor_div(x * chunk_edge + 8, 80);
        const std::int64_t gz0 = floor_div(z * chunk_edge + 8, 80);
        for(std::int64_t dz = -1; dz <= 1; ++dz) for(std::int64_t dx = -1; dx <= 1; ++dx) {
            const auto tree = cached_island_tree(gx0 + dx, gz0 + dz, seed_);
            if(!tree || tree->blocks.empty()) continue;
            for(const auto& [tc, vec] : tree->by_chunk) {
                if(tc.x == x && tc.z == z && !vec.empty()) {
                    min_unmod_cy = std::min(min_unmod_cy, tc.y);
                    max_unmod_cy = std::max(max_unmod_cy, tc.y);
                }
            }
        }
    }
    std::size_t remaining=256;
    auto scan_chunk_y = [&](std::int64_t cy) {
        auto cells=view_chunk({x,cy,z});
        for(int lz=0;lz<16;++lz)for(int lx=0;lx<16;++lx) {
            auto n=std::size_t(lx+16*lz);if(result.solid[n]!=-vertical_coordinate_limit-1)continue;
            for(int ly=15;ly>=0;--ly) {
                auto v=cells[index(lx,ly,lz)];if(v==air)continue;
                if(result.all[n]==-vertical_coordinate_limit-1)result.all[n]=cy*16+ly;
                if(!is_sky_translucent(v)) {result.solid[n]=cy*16+ly;--remaining;break;}
            }
        }
    };
    for(auto cy:heights) {
        if((terrain_ == TerrainVersion::biomes || terrain_ == TerrainVersion::realistic || terrain_ == TerrainVersion::islands) &&
           (cy > max_unmod_cy || cy < min_unmod_cy) &&
           !chunks_.contains({x,cy,z}) && !overlay_chunks_.contains({x,cy,z})) {
            continue;
        }
        scan_chunk_y(cy);
        if(!remaining)break;
    }
    if(remaining && terrain_ == TerrainVersion::realistic) {
        // Open vertical karst sinkhole / cliff portal: continue downward until every column hits solid cavern floor!
        const std::int64_t floor_cy = floor_div(realistic_stone_floor, chunk_edge) - 1;
        std::int64_t cy = (heights.empty() ? bottom_cy : std::min(bottom_cy, heights.back())) - 1;
        for(; remaining && cy >= floor_cy; --cy) {
            scan_chunk_y(cy);
        }
    }
    // With the edited-chunk budget, unmodified deep stone necessarily exists.
    // The sentinel is retained if that assumption ever changes.
    if(sky_cache_.size()>=8192)sky_cache_.erase(sky_cache_.begin());
    sky_cache_.emplace(key,result);return result;
}
std::optional<std::array<std::int64_t,256>> World::sky_occluders(std::int64_t x,std::int64_t z) const {
    auto result=sky_layers(x,z);if(!result)return std::nullopt;return result->all;
}
void World::set_body_overlay(const std::unordered_map<Vec3,Voxel,Vec3Hash>& cells,const std::unordered_set<Vec3,Vec3Hash>& occupancy) {
    auto cells_copy=cells;
    auto occ_copy=occupancy;
    set_body_overlay(std::move(cells_copy),std::move(occ_copy));
}
void World::set_body_overlay(std::unordered_map<Vec3,Voxel,Vec3Hash>&& cells,std::unordered_set<Vec3,Vec3Hash>&& occupancy) {
    spatial_6d_.clear();
    if(overlay_.empty() && cells.empty()) {
        body_occupancy_=std::move(occupancy);
        return;
    }
    std::unordered_set<Vec3,Vec3Hash> dirty;
    for(auto [p,v]:overlay_) {auto it=cells.find(p);if(it==cells.end() || it->second!=v)dirty.insert(address_of(p).chunk);}
    for(auto [p,v]:cells) {auto it=overlay_.find(p);if(it==overlay_.end() || it->second!=v)dirty.insert(address_of(p).chunk);}
    overlay_=std::move(cells);body_occupancy_=std::move(occupancy);overlay_chunks_.clear();overlay_columns_.clear();
    for(auto [p,v]:overlay_) {auto a=address_of(p);overlay_chunks_[a.chunk].emplace_back(index(a.x,a.y,a.z),v);}
    for(const auto& [c,values]:overlay_chunks_) {(void)values;overlay_columns_[{c.x,0,c.z}].push_back(c.y);}
    for(auto c:dirty){++revisions_[c];record_change(c);}
}
void World::set_body_spatial_6d(std::vector<BodySpatial6D>&& volumes) {
    if(!overlay_.empty()) {
        std::unordered_set<Vec3,Vec3Hash> dirty;
        for(auto [p,v]:overlay_){(void)v;dirty.insert(address_of(p).chunk);}
        overlay_.clear();overlay_chunks_.clear();overlay_columns_.clear();
        for(auto c:dirty){++revisions_[c];record_change(c);}
    }
    body_occupancy_.clear();
    spatial_6d_=std::move(volumes);
    if(!spatial_6d_.empty()) {
        spatial_6d_min_=spatial_6d_[0].aabb_min;
        spatial_6d_max_=spatial_6d_[0].aabb_max;
        for(std::size_t i=1;i<spatial_6d_.size();++i) {
            spatial_6d_min_.x=std::min(spatial_6d_min_.x,spatial_6d_[i].aabb_min.x);
            spatial_6d_min_.y=std::min(spatial_6d_min_.y,spatial_6d_[i].aabb_min.y);
            spatial_6d_min_.z=std::min(spatial_6d_min_.z,spatial_6d_[i].aabb_min.z);
            spatial_6d_max_.x=std::max(spatial_6d_max_.x,spatial_6d_[i].aabb_max.x);
            spatial_6d_max_.y=std::max(spatial_6d_max_.y,spatial_6d_[i].aabb_max.y);
            spatial_6d_max_.z=std::max(spatial_6d_max_.z,spatial_6d_[i].aabb_max.z);
        }
    }
}
void World::clear_body_spatial_6d() noexcept {
    spatial_6d_.clear();
}
bool World::has_body_voxel(Vec3 p) const {
    if(!body_occupancy_.empty() && body_occupancy_.contains(p)) return true;
    if(spatial_6d_.empty()) return false;
    if(p.x<spatial_6d_min_.x || p.x>spatial_6d_max_.x ||
       p.y<spatial_6d_min_.y || p.y>spatial_6d_max_.y ||
       p.z<spatial_6d_min_.z || p.z>spatial_6d_max_.z) {
        return false;
    }
    const double wx=double(p.x)+0.5, wy=double(p.y)+0.5, wz=double(p.z)+0.5;
    auto probe_vol=[&](const BodySpatial6D& vol, double lx, double ly, double lz) noexcept -> bool {
        const std::int64_t ix=static_cast<std::int64_t>(std::floor(lx));
        const std::int64_t iy=static_cast<std::int64_t>(std::floor(ly));
        const std::int64_t iz=static_cast<std::int64_t>(std::floor(lz));
        if(vol.dense_grid) {
            const std::int64_t dx=ix-vol.grid_min.x, dy=iy-vol.grid_min.y, dz=iz-vol.grid_min.z;
            if(dx<0 || dy<0 || dz<0 || dx>=vol.grid_dims.x || dy>=vol.grid_dims.y || dz>=vol.grid_dims.z) return false;
            const std::size_t idx=(static_cast<std::size_t>(dy)*static_cast<std::size_t>(vol.grid_dims.z)+static_cast<std::size_t>(dz))*static_cast<std::size_t>(vol.grid_dims.x)+static_cast<std::size_t>(dx);
            return vol.dense_grid[idx]!=air;
        }
        if(vol.fallback_cells) return vol.fallback_cells->contains({ix,iy,iz});
        return false;
    };
    bool hit_any=false;
    for(const auto& vol:spatial_6d_) {
        if(p.x<vol.aabb_min.x || p.x>vol.aabb_max.x ||
           p.y<vol.aabb_min.y || p.y>vol.aabb_max.y ||
           p.z<vol.aabb_min.z || p.z>vol.aabb_max.z) {
            continue;
        }
        const double rx=wx-vol.com_x, ry=wy-vol.com_y, rz=wz-vol.com_z;
        const double lx=vol.lcom_x+vol.r_inv[0]*rx+vol.r_inv[1]*ry+vol.r_inv[2]*rz;
        const double ly=vol.lcom_y+vol.r_inv[3]*rx+vol.r_inv[4]*ry+vol.r_inv[5]*rz;
        const double lz=vol.lcom_z+vol.r_inv[6]*rx+vol.r_inv[7]*ry+vol.r_inv[8]*rz;
        if(probe_vol(vol,lx,ly,lz)) { hit_any=true; break; }
        const double fx=lx-std::floor(lx), fy=ly-std::floor(ly), fz=lz-std::floor(lz);
        if((fx<0.36 && probe_vol(vol,lx-0.36,ly,lz)) || (fx>0.64 && probe_vol(vol,lx+0.36,ly,lz)) ||
           (fy<0.36 && probe_vol(vol,lx,ly-0.36,lz)) || (fy>0.64 && probe_vol(vol,lx,ly+0.36,lz)) ||
           (fz<0.36 && probe_vol(vol,lx,ly,lz-0.36)) || (fz>0.64 && probe_vol(vol,lx,ly,lz+0.36))) {
            hit_any=true;
            break;
        }
    }
    if(!hit_any) return false;
    if(!valid_voxel_position(p)) return false;
    const Voxel tv=get(p);
    return tv==air || tv==water || is_water(tv) || is_grain(tv);
}
void World::drain_spawned_grains(std::unordered_set<Vec3,Vec3Hash>& dst) {
    if(spawned_grains_.empty()) return;
    dst.reserve(dst.size()+spawned_grains_.size());
    for(const Vec3 gp:spawned_grains_) dst.insert(gp);
    spawned_grains_.clear();
}
bool World::set(Vec3 p, Voxel value) {
    if (!valid_voxel_position(p) || (value != air && !is_solid_material(value))) return false;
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
    const std::int64_t bx=c.x*16, by=c.y*16, bz=c.z*16;
    auto pos=[bx,by,bz](std::size_t i) noexcept {
        return Vec3{bx+std::int64_t(i&15u),by+std::int64_t(i>>8),bz+std::int64_t((i>>4)&15u)};
    };
    auto sky_class=[](Voxel v) noexcept -> std::uint8_t {
        const Voxel m=material_of(v);
        if(m==air || m==water) return 0u;
        return is_sky_translucent(m)?1u:2u;
    };
    bool sky_dirty=true;
    if(old!=chunks_.end()) {
        sky_dirty=false;
        Chunk& dst=old->second;
        for(std::size_t i=0;i<chunk_volume;++i) {
            const Voxel ov=dst[i], nv=data[i];
            if(ov==nv)continue;
            if(sky_class(ov)!=sky_class(nv)) sky_dirty=true;
            const Vec3 p=pos(i);
            const bool was_gr=is_grain(ov), now_gr=is_grain(nv);
            if(was_gr && !now_gr)grains_.erase(p);
            else if(!was_gr && now_gr){grains_.insert(p);spawned_grains_.push_back(p);}
            if(is_water(ov)){waters_.erase(p);water_units_-=water_amount(ov);}
            if(is_water(nv)){waters_.insert(p);water_units_+=water_amount(nv);}
            dst[i]=nv;
        }
    } else {
        modified_columns_[{c.x,0,c.z}].push_back(c.y);
        chunks_.emplace(c,data);
        for(std::size_t i=0;i<chunk_volume;++i) {
            const Voxel nv=data[i];
            if(nv==air)continue;
            if(is_grain(nv)){const Vec3 p=pos(i);grains_.insert(p);spawned_grains_.push_back(p);}
            else if(is_water(nv)){waters_.insert(pos(i));water_units_+=water_amount(nv);}
        }
    }
    ++revisions_[c]; record_change(c,sky_dirty);record_terrain_change(c);
    return true;
}
void World::record_change(Vec3 c, bool invalidate_sky) {
    if(invalidate_sky) sky_cache_.erase({c.x,0,c.z});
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
Chunk World::generate_procedural_chunk(Vec3 c) const {
    return generate_chunk(c);
}
const Chunk& World::chunk_ref(Vec3 c) const {
    auto it = chunks_.find(c);
    if (it != chunks_.end()) return it->second;
    constexpr std::size_t gen_cache_mask = 2047u;
    if (gen_cache_.size() != gen_cache_mask + 1u) {
        gen_cache_.resize(gen_cache_mask + 1u);
    }
    auto& slot = gen_cache_[Vec3Hash{}(c) & gen_cache_mask];
    if (slot.valid && slot.coord == c) {
        return slot.blocks;
    }
    slot.blocks = generate_chunk(c);
    slot.coord = c;
    slot.valid = true;
    return slot.blocks;
}
Chunk World::chunk(Vec3 c) const {
    return chunk_ref(c);
}
}
