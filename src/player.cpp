#include "voxgie/player.hpp"
#include <algorithm>
#include <cmath>
namespace voxgie {
namespace {
constexpr double radius = 3.0, height = 18.0, epsilon = 0.0001;
}
bool player_collides(Point p, const SolidQuery& solid) {
    auto minx = static_cast<std::int64_t>(std::floor(p.x - radius + epsilon));
    auto maxx = static_cast<std::int64_t>(std::floor(p.x + radius - epsilon));
    auto miny = static_cast<std::int64_t>(std::floor(p.y + epsilon));
    auto maxy = static_cast<std::int64_t>(std::floor(p.y + height - epsilon));
    auto minz = static_cast<std::int64_t>(std::floor(p.z - radius + epsilon));
    auto maxz = static_cast<std::int64_t>(std::floor(p.z + radius - epsilon));
    for (auto y=miny; y<=maxy; ++y) for (auto z=minz; z<=maxz; ++z) for (auto x=minx; x<=maxx; ++x)
        if (solid({x,y,z})) return true;
    return false;
}
bool player_jump(Player& p, const SolidQuery& solid) {
    if (p.flying || p.velocity_y > 0) return false;
    Point below=p.feet; below.y-=0.02;
    if (!player_collides(below,solid)) return false;
    p.velocity_y=40.0; // 4 m/s; approximately 0.8 m maximum height under gravity
    return true;
}
void move_player(Player& p, double dx, double dz, double vertical, double dt, const SolidQuery& solid) {
    dt = std::clamp(dt, 0.0, 0.05);
    auto horizontal = [&](double x, double z) {
        // Small steps prevent tunnelling and permit walking up one 10 cm voxel.
        int steps = std::max(1, static_cast<int>(std::ceil(std::max(std::abs(x),std::abs(z)) / 0.4)));
        for (int i=0; i<steps; ++i) {
            Point next=p.feet; next.x+=x/steps; next.z+=z/steps;
            if (!player_collides(next, solid)) { p.feet=next; continue; }
            Point below=p.feet; below.y-=0.08;
            if (!p.flying && player_collides(below,solid)) {
                // Ceiling and intermediate positions are checked, not just the endpoint.
                Point up=p.feet; bool clear=true;
                for (int j=0; j<4; ++j) { up.y+=0.26; if (player_collides(up,solid)) { clear=false; break; } }
                up.x=next.x; up.z=next.z;
                if (clear && !player_collides(up,solid)) { p.feet=up; continue; }
            }
        }
    };
    horizontal(dx,0); horizontal(0,dz);
    if (p.flying) p.velocity_y = vertical * 55.0;
    else p.velocity_y = std::max(p.velocity_y - 98.0*dt, -100.0);
    double dy=p.velocity_y*dt;
    int steps=std::max(1,static_cast<int>(std::ceil(std::abs(dy)/0.4)));
    for (int i=0; i<steps; ++i) {
        Point next=p.feet; next.y+=dy/steps;
        if (player_collides(next,solid)) {
            // Resolve to the contact surface, rather than leaving up to 0.4 voxels of air.
            double low=0, high=1;
            for (int j=0;j<16;++j) {
                double mid=(low+high)*0.5; Point probe=p.feet; probe.y+=dy/steps*mid;
                if (player_collides(probe,solid)) high=mid; else low=mid;
            }
            p.feet.y+=dy/steps*low; p.velocity_y=0; break;
        }
        p.feet=next;
    }
}
}
