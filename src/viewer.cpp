#include "voxgie/world.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>

namespace {
struct Vec { double x, y, z; };
Vec operator+(Vec a, Vec b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Vec operator-(Vec a, Vec b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Vec operator*(Vec a, double b) { return {a.x*b,a.y*b,a.z*b}; }
double dot(Vec a, Vec b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Vec cross(Vec a, Vec b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
Vec unit(Vec a) { return a * (1.0 / std::sqrt(dot(a,a))); }
struct Hit { voxgie::Voxel material = 0; double distance = 0; Vec normal{}; };
Hit trace(Vec origin, Vec dir, std::uint64_t& samples) {
    using namespace voxgie;
    std::int64_t x = static_cast<std::int64_t>(std::floor(origin.x));
    std::int64_t y = static_cast<std::int64_t>(std::floor(origin.y));
    std::int64_t z = static_cast<std::int64_t>(std::floor(origin.z));
    auto init = [](double p, double d, std::int64_t cell) {
        if (d == 0) return std::numeric_limits<double>::infinity();
        return ((d > 0 ? static_cast<double>(cell + 1) : static_cast<double>(cell)) - p) / d;
    };
    int sx = dir.x > 0 ? 1 : -1, sy = dir.y > 0 ? 1 : -1, sz = dir.z > 0 ? 1 : -1;
    auto delta = [](double d) { return d == 0 ? std::numeric_limits<double>::infinity() : std::abs(1.0 / d); };
    double tx=init(origin.x,dir.x,x), ty=init(origin.y,dir.y,y), tz=init(origin.z,dir.z,z);
    double dx=delta(dir.x), dy=delta(dir.y), dz=delta(dir.z), distance=0;
    Vec normal{0,1,0};
    while (distance < 350) {
        ++samples;
        auto m = generated_voxel({x,y,z});
        if (m != air) return {m,distance,normal};
        if (tx < ty && tx < tz) { distance=tx; tx+=dx; x+=sx; normal={double(-sx),0,0}; }
        else if (ty < tz) { distance=ty; ty+=dy; y+=sy; normal={0,double(-sy),0}; }
        else { distance=tz; tz+=dz; z+=sz; normal={0,0,double(-sz)}; }
    }
    return {};
}
Vec viewer_material_color(voxgie::Voxel m, Vec normal) {
    using namespace voxgie;
    switch (m) {
        case grass:          return normal.y >= 0.5 ? Vec{108,162,98} : Vec{126,137,100};
        case dirt:           return {142,112,84};
        case stone:          return {128,135,140};
        case sand:           return {218,200,152};
        case gravel:         return {140,138,134};
        case oak_bark:       return {104,80,56};
        case oak_wood:       return {178,144,98};
        case oak_leaves:     return {82,142,68};
        case birch_bark:     return {222,218,210};
        case birch_wood:     return {212,194,148};
        case birch_leaves:   return {114,166,78};
        case maple_bark:     return {94,74,60};
        case maple_wood:     return {184,142,102};
        case maple_leaves:   return {204,96,48};
        case spruce_bark:    return {76,56,42};
        case spruce_wood:    return {154,118,80};
        case spruce_leaves:  return {52,98,64};
        case pine_bark:      return {116,76,52};
        case pine_wood:      return {188,152,104};
        case pine_leaves:    return {66,118,70};
        case snow:           return {240,245,250};
        case red_lamp:       return {248,88,78};
        case green_lamp:     return {88,242,112};
        case blue_lamp:      return {86,156,252};
        case water:          return {58,124,188};
        case clay:           return {158,152,162};
        case granite:        return {166,126,116};
        case basalt:         return {68,70,76};
        case slate:          return {88,96,106};
        case limestone:      return {206,198,176};
        case sandstone:      return {212,184,132};
        case ice:            return {170,214,244};
        case tuff:           return {124,122,110};
        case moss:           return {88,142,64};
        case silt:           return {132,122,106};
        case peat:           return {82,66,52};
        case terracotta:     return {186,104,74};
        case willow_bark:    return {96,92,68};
        case willow_wood:    return {176,166,118};
        case willow_leaves:  return {118,162,82};
        case acacia_bark:    return {112,106,98};
        case acacia_wood:    return {188,108,66};
        case acacia_leaves:  return {124,148,64};
        case redwood_bark:   return {124,64,46};
        case redwood_wood:   return {168,88,62};
        case redwood_leaves: return {58,112,62};
        case cherry_bark:    return {78,52,58};
        case cherry_wood:    return {206,158,156};
        case cherry_leaves:  return {238,164,188};
        case jungle_bark:    return {92,78,52};
        case jungle_wood:    return {172,132,94};
        case jungle_leaves:  return {64,154,58};
        case larch_leaves:   return {218,174,62};
        case dead_bark:             return {108,102,94};
        case dead_wood:             return {144,136,124};
        case bush_leaves:           return {76,138,62};
        case flowering_bush_leaves: return {182,116,164};
        case berry_bush_leaves:     return {112,128,68};
        case podzol:                return {118,86,56};
        case dry_grass:             return {172,158,88};
        case red_sand:              return {196,112,68};
        case loam:                  return {102,82,64};
        case obsidian:              return {38,34,48};
        default:                    return {128,137,141};
    }
}
}
int main(int argc, char** argv) {
    if (argc != 3) { std::cerr << "Usage: voxgie_viewer output.ppm metrics.json\n"; return 1; }
    constexpr int width=960, height=540;
    const Vec origin{-90,65,-95}, target{0,-2,0};
    const Vec forward=unit(target-origin), right=unit(cross(forward,{0,1,0})), up=cross(right,forward);
    const Vec sun=unit({-0.5,0.85,-0.35});
    std::ofstream image(argv[1], std::ios::binary);
    if (!image) { std::cerr << "Cannot open image\n"; return 1; }
    image << "P6\n" << width << ' ' << height << "\n255\n";
    auto start=std::chrono::steady_clock::now();
    std::uint64_t samples=0, hits=0;
    for (int y=0; y<height; ++y) for (int x=0; x<width; ++x) {
        double px=(2.0*(x+0.5)/width-1.0)*(double(width)/height)*0.6;
        double py=(1.0-2.0*(y+0.5)/height)*0.6;
        Vec dir=unit(forward+right*px+up*py);
        double sky=std::clamp(dir.y*0.7+0.5,0.0,1.0);
        Vec background{170-55*sky, 203-46*sky, 219-27*sky};
        auto hit=trace(origin,dir,samples);
        Vec color=background;
        if (hit.material) {
            ++hits;
            Vec base = viewer_material_color(hit.material, hit.normal);
            double light=0.52+0.48*std::max(0.0,dot(hit.normal,sun));
            double fog=std::clamp((hit.distance-70.0)/300.0,0.0,0.76);
            color=base*(light*(1-fog))+background*fog;
        }
        unsigned char rgb[3] = {static_cast<unsigned char>(std::clamp(color.x,0.0,255.0)),static_cast<unsigned char>(std::clamp(color.y,0.0,255.0)),static_cast<unsigned char>(std::clamp(color.z,0.0,255.0))};
        image.write(reinterpret_cast<char*>(rgb),3);
    }
    image.close();
    if (!image) { std::cerr << "Failed writing image\n"; return 1; }
    double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    std::ofstream metrics(argv[2]);
    if (!metrics) { std::cerr << "Cannot open metrics\n"; return 1; }
    metrics << "{\n  \"width\": " << width << ",\n  \"height\": " << height << ",\n  \"samples\": " << samples << ",\n  \"hits\": " << hits << ",\n  \"render_ms\": " << ms << "\n}\n";
    if (!metrics) { std::cerr << "Failed writing metrics\n"; return 1; }
    std::cout << "Wrote " << argv[1] << "; " << samples << " voxel samples, " << ms << " ms\n";
}
