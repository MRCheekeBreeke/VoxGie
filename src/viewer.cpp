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
            Vec base = hit.material == voxgie::grass ? Vec{110,158,111} : hit.material == voxgie::dirt ? Vec{145,118,91} : Vec{128,137,141};
            if (hit.material == voxgie::grass && hit.normal.y < 0.5) base={126,137,100};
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
