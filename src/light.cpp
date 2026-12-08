#include "voxgie/light.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>
namespace voxgie {
LightCells propagate_rgb(const std::vector<LightSource>& sources,const std::function<bool(Vec3)>& opaque) {
    LightCells result;
    if(sources.empty())return result;

    // Fast zero-node-allocation flat 3D grid solver when all sources fit inside a 64^3 window
    // (100% of Cache::light_chunk calls fit inside 46^3!):
    Vec3 smin{0x7fffffffffffffffLL, 0x7fffffffffffffffLL, 0x7fffffffffffffffLL};
    Vec3 smax{-0x7fffffffffffffffLL, -0x7fffffffffffffffLL, -0x7fffffffffffffffLL};
    bool any_valid_src = false;
    for(const auto& s : sources) {
        if(!valid_voxel_position(s.position)) continue;
        any_valid_src = true;
        smin.x = std::min(smin.x, s.position.x); smax.x = std::max(smax.x, s.position.x);
        smin.y = std::min(smin.y, s.position.y); smax.y = std::max(smax.y, s.position.y);
        smin.z = std::min(smin.z, s.position.z); smax.z = std::max(smax.z, s.position.z);
    }
    if(!any_valid_src) return result;

    const Vec3 gmin{std::max(-coordinate_limit, smin.x - 14),
                    std::max(-vertical_coordinate_limit, smin.y - 14),
                    std::max(-coordinate_limit, smin.z - 14)};
    const Vec3 gmax{std::min(coordinate_limit - 1, smax.x + 14),
                    std::min(vertical_coordinate_limit - 1, smax.y + 14),
                    std::min(coordinate_limit - 1, smax.z + 14)};
    const std::int64_t gw = gmax.x - gmin.x + 1;
    const std::int64_t gh = gmax.y - gmin.y + 1;
    const std::int64_t gd = gmax.z - gmin.z + 1;
    if(gw > 0 && gh > 0 && gd > 0 && gw <= 64 && gh <= 64 && gd <= 64) {
        const int W = int(gw), H = int(gh), D = int(gd);
        const std::size_t total = std::size_t(W) * std::size_t(H) * std::size_t(D);
        struct QItem { std::uint32_t idx; std::uint8_t x, y, z; };
        struct TlsRgb {
            std::vector<RgbLight> grid;
            std::vector<std::uint8_t> opq; // 0=unknown, 1=clear, 2=opaque
            std::vector<std::uint32_t> touched;
            std::vector<QItem> q;
        };
        thread_local TlsRgb tls;
        if(tls.grid.size() < total) {
            tls.grid.resize(total);
            tls.opq.resize(total, 0);
        }
        tls.touched.clear();
        tls.q.clear();
        const int stride_z = W, stride_y = W * D;

        auto push_cell = [&](int x, int y, int z, std::uint32_t idx, RgbLight next) {
            RgbLight& cur = tls.grid[idx];
            if(!cur.r && !cur.g && !cur.b) tls.touched.push_back(idx);
            const RgbLight comb{std::max(cur.r, next.r), std::max(cur.g, next.g), std::max(cur.b, next.b)};
            if(comb == cur) return;
            cur = comb;
            if(comb.r > 1 || comb.g > 1 || comb.b > 1) {
                tls.q.push_back({idx, static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y), static_cast<std::uint8_t>(z)});
            }
        };

        for(auto src : sources) {
            if(!valid_voxel_position(src.position)) continue;
            src.intensity.r = std::min<std::uint8_t>(src.intensity.r, 15);
            src.intensity.g = std::min<std::uint8_t>(src.intensity.g, 15);
            src.intensity.b = std::min<std::uint8_t>(src.intensity.b, 15);
            if(!src.intensity.r && !src.intensity.g && !src.intensity.b) continue;
            const int sx = int(src.position.x - gmin.x);
            const int sy = int(src.position.y - gmin.y);
            const int sz = int(src.position.z - gmin.z);
            const auto idx = static_cast<std::uint32_t>(sx + stride_z * sz + stride_y * sy);
            push_cell(sx, sy, sz, idx, src.intensity);
        }

        auto is_clear = [&](int nx, int ny, int nz, std::uint32_t nidx) -> bool {
            std::uint8_t& st = tls.opq[nidx];
            if(st == 0) {
                if(!tls.grid[nidx].r && !tls.grid[nidx].g && !tls.grid[nidx].b) tls.touched.push_back(nidx);
                st = opaque(Vec3{gmin.x + nx, gmin.y + ny, gmin.z + nz}) ? 2u : 1u;
            }
            return st == 1u;
        };

        std::size_t head = 0;
        while(head < tls.q.size()) {
            const auto it = tls.q[head++];
            const RgbLight val = tls.grid[it.idx];
            const RgbLight next{
                static_cast<std::uint8_t>(val.r ? val.r - 1 : 0),
                static_cast<std::uint8_t>(val.g ? val.g - 1 : 0),
                static_cast<std::uint8_t>(val.b ? val.b - 1 : 0)
            };
            if(!next.r && !next.g && !next.b) continue;
            if(it.x + 1 < W && is_clear(it.x + 1, it.y, it.z, it.idx + 1))        push_cell(it.x + 1, it.y, it.z, it.idx + 1, next);
            if(it.x > 0     && is_clear(it.x - 1, it.y, it.z, it.idx - 1))        push_cell(it.x - 1, it.y, it.z, it.idx - 1, next);
            if(it.y + 1 < H && is_clear(it.x, it.y + 1, it.z, it.idx + stride_y)) push_cell(it.x, it.y + 1, it.z, it.idx + stride_y, next);
            if(it.y > 0     && is_clear(it.x, it.y - 1, it.z, it.idx - stride_y)) push_cell(it.x, it.y - 1, it.z, it.idx - stride_y, next);
            if(it.z + 1 < D && is_clear(it.x, it.y, it.z + 1, it.idx + stride_z)) push_cell(it.x, it.y, it.z + 1, it.idx + stride_z, next);
            if(it.z > 0     && is_clear(it.x, it.y, it.z - 1, it.idx - stride_z)) push_cell(it.x, it.y, it.z - 1, it.idx - stride_z, next);
        }

        result.reserve(tls.touched.size());
        for(const std::uint32_t idx : tls.touched) {
            const RgbLight c = tls.grid[idx];
            if(c.r || c.g || c.b) {
                const int y = int(idx) / stride_y;
                const int rem = int(idx) - y * stride_y;
                const int z = rem / stride_z;
                const int x = rem - z * stride_z;
                result.emplace(Vec3{gmin.x + x, gmin.y + y, gmin.z + z}, c);
            }
            tls.grid[idx] = {};
            tls.opq[idx] = 0;
        }
        return result;
    }

    std::vector<Vec3> pending;
    pending.reserve(sources.size()*64);
    std::size_t head=0;
    auto blend=[&](Vec3 p,RgbLight next) {
        auto it=result.find(p);RgbLight old=it==result.end()?RgbLight{}:it->second;
        RgbLight combined{std::max(old.r,next.r),std::max(old.g,next.g),std::max(old.b,next.b)};
        if(combined==old)return;
        result[p]=combined;pending.push_back(p);
    };
    for(auto source:sources) {
        if(!valid_voxel_position(source.position))continue;
        source.intensity.r=std::min<std::uint8_t>(source.intensity.r,15);
        source.intensity.g=std::min<std::uint8_t>(source.intensity.g,15);
        source.intensity.b=std::min<std::uint8_t>(source.intensity.b,15);
        blend(source.position,source.intensity);
    }
    constexpr std::array<Vec3,6> directions={Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,1,0},Vec3{0,-1,0},Vec3{0,0,1},Vec3{0,0,-1}};
    auto decay=[](std::uint8_t v){return static_cast<std::uint8_t>(v? v-1:0);};
    while(head<pending.size()) {
        auto p=pending[head++];auto value=result.at(p);
        RgbLight next{decay(value.r),decay(value.g),decay(value.b)};
        if(!next.r && !next.g && !next.b)continue;
        for(auto d:directions) {
            Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};
            if(valid_voxel_position(q) && !opaque(q))blend(q,next);
        }
    }
    return result;
}
std::uint8_t SkyField::at(Vec3 p) const noexcept {
    if(width<=0 || height<=0 || depth<=0 || p.x<origin.x || p.y<origin.y || p.z<origin.z)return 0;
    // Unsigned subtraction avoids overflow for arbitrary queried coordinates.
    auto x=std::uint64_t(p.x)-std::uint64_t(origin.x),y=std::uint64_t(p.y)-std::uint64_t(origin.y),z=std::uint64_t(p.z)-std::uint64_t(origin.z);
    if(x>=std::uint64_t(width) || y>=std::uint64_t(height) || z>=std::uint64_t(depth))return 0;
    auto i=x+std::uint64_t(width)*(z+std::uint64_t(depth)*y);
    return i<levels.size()?levels[std::size_t(i)]:0;
}
std::optional<SkyField> propagate_sky_levels(Vec3 origin,int width,int height,int depth,
    const std::function<bool(Vec3)>& opaque,const std::function<std::uint8_t(Vec3)>& direct_level) {
    if(!opaque || !direct_level)return std::nullopt;
    return propagate_sky_levels_fast(origin,width,height,depth,opaque,direct_level);
}

std::optional<SkyField> propagate_sky(Vec3 origin,int width,int height,int depth,
    const std::function<bool(Vec3)>& opaque,const std::function<bool(Vec3)>& sky_exposed) {
    if(!sky_exposed)return std::nullopt;
    return propagate_sky_levels(origin,width,height,depth,opaque,[&](Vec3 p){return std::uint8_t(sky_exposed(p)?15:0);});
}

}
