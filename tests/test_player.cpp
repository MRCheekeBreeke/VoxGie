#include "voxgie/player.hpp"
#include "voxgie/player_model.hpp"
#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#define CHECK(x) do { if (!(x)) { std::cerr << "FAIL " << __LINE__ << " " << #x << '\n'; std::exit(1); } } while (0)
int main() {
    using namespace voxgie;
    auto floor=[](Vec3 p) { return p.y < 0; };
    CHECK(!player_collides({0,0,0},floor)); CHECK(player_collides({0,-0.1,0},floor));
    Player p; p.feet={0,10,0};
    for(int i=0;i<200;++i) move_player(p,0,0,0,0.016,floor);
    CHECK(p.feet.y>=-0.001 && p.feet.y<0.001);
    CHECK(player_jump(p,floor));
    double base=p.feet.y, peak=base;
    CHECK(!player_jump(p,floor)); // no double jump
    for(int i=0;i<150;++i) { move_player(p,0,0,0,0.016,floor); peak=std::max(peak,p.feet.y); }
    CHECK(peak>base+6 && peak<base+9); CHECK(p.feet.y<0.001);
    CHECK(player_jump(p,floor));
    p.feet={0,10,0};p.velocity_y=-5; CHECK(!player_jump(p,floor));
    p.feet={0,0,0};p.velocity_y=0;
    auto low_ceiling=[](Vec3 v) { return v.y<0 || v.y>=20; };
    CHECK(player_jump(p,low_ceiling));
    for(int i=0;i<100;++i) move_player(p,0,0,0,0.016,low_ceiling);
    CHECK(p.feet.y<0.001); CHECK(p.velocity_y==0);
    double y=p.feet.y; p.flying=true; CHECK(!player_jump(p,floor));
    for(int i=0;i<30;++i) move_player(p,0,0,1,0.016,floor);
    CHECK(p.feet.y>y+20); y=p.feet.y;
    for(int i=0;i<30;++i) move_player(p,0,0,-1,0.016,floor);
    CHECK(p.feet.y<y-20);
    auto wall=[](Vec3 v) { return v.y<0 || v.x>=5; };
    p.feet={0,0,0}; p.flying=false; p.velocity_y=0;
    for(int i=0;i<30;++i) move_player(p,1,0,0,0.016,wall);
    CHECK(p.feet.x<=2.001); // body has radius 3 voxels
    auto step=[](Vec3 v) { return v.y<0 || (v.x>=5 && v.y==0); };
    p.feet={0,0,0};p.velocity_y=0;
    for(int i=0;i<40;++i) move_player(p,0.5,0,0,0.016,step);
    CHECK(p.feet.x>5 && p.feet.y>=0.999);
    auto ceiling=[](Vec3 v) { return v.y<0 || v.y>=20; };
    p.feet={0,0,0};p.flying=true;
    for(int i=0;i<60;++i) move_player(p,0,0,1,0.016,ceiling);
    CHECK(p.feet.y<=2.001);

    // 64-bit world coordinate limit (±2^42 voxels) and invisible world-edge barrier:
    CHECK(world_chunks == (std::int64_t{1} << 39));
    CHECK(coordinate_limit == (std::int64_t{1} << 42));
    auto empty_world = [](Vec3) { return false; };
    const double barrier = static_cast<double>(player_coordinate_barrier);
    p.feet = {barrier - 8.0, 100.0, 0.0};
    p.flying = true;
    p.velocity_y = 0.0;
    for (int i = 0; i < 60; ++i) move_player(p, 1.0, 0.0, 0.0, 0.05, empty_world);
    CHECK(std::isfinite(p.feet.x) && p.feet.x <= barrier + 1e-6);
    CHECK(p.feet.x >= barrier - 4.0);
    // Moving back inward from the barrier works smoothly:
    for (int i = 0; i < 20; ++i) move_player(p, -1.0, 0.0, 0.0, 0.05, empty_world);
    CHECK(p.feet.x < barrier - 10.0);

    // Negative X/Z barrier + NaN/Inf sanitization:
    p.feet = {-barrier + 8.0, 100.0, -barrier + 8.0};
    for (int i = 0; i < 60; ++i) move_player(p, -1.0, -1.0, 0.0, 0.05, empty_world);
    CHECK(p.feet.x >= -barrier - 1e-6 && p.feet.z >= -barrier - 1e-6);
    p.feet = {std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN(), -1e30};
    move_player(p, 0.0, 0.0, 0.0, 0.016, empty_world);
    CHECK(std::isfinite(p.feet.x) && std::isfinite(p.feet.y) && std::isfinite(p.feet.z));
    CHECK(std::abs(p.feet.x) <= barrier && std::abs(p.feet.z) <= barrier);

    // Anatomical 2.5cm micro-voxel human model & custom PNG skin loading:
    const auto def_skin = PlayerSkin::default_human();
    const auto model = PlayerVoxelModel::from_skin(def_skin);
    CHECK(!model.quads.empty() && model.quads.size() < 2000);

    // Ray into chest hits vibrant crimson-red T-shirt (R > 180, G < 90, B < 90):
    double dist = 0.0, nx = 0.0, ny = 0.0, nz = 0.0;
    std::uint32_t rgba = 0u;
    CHECK(model.trace_ray(0.0, 11.0, -12.0, 0.0, 0.0, 1.0, {0.0, 0.0, 0.0}, 50.0, dist, nx, ny, nz, rgba));
    CHECK((rgba & 0xFFu) > 180u && ((rgba >> 8) & 0xFFu) < 90u && ((rgba >> 16) & 0xFFu) < 90u);

    // Ray into jeans hits charcoal-black denim (R,G,B < 65):
    CHECK(model.trace_ray(-0.9, 5.0, -12.0, 0.0, 0.0, 1.0, {0.0, 0.0, 0.0}, 50.0, dist, nx, ny, nz, rgba));
    CHECK((rgba & 0xFFu) < 65u && ((rgba >> 8) & 0xFFu) < 65u && ((rgba >> 16) & 0xFFu) < 75u);

    // Ray between separated lower legs or outside narrowed waist misses (non-blocky human silhouette!):
    CHECK(!model.trace_ray(0.0, 3.0, -12.0, 0.0, 0.0, 1.0, {0.0, 0.0, 0.0}, 50.0, dist, nx, ny, nz, rgba));
    CHECK(!model.trace_ray(2.85, 16.0, -12.0, 0.0, 0.0, 1.0, {0.0, 0.0, 0.0}, 50.0, dist, nx, ny, nz, rgba));

    // Load a real PNG into PlayerSkin (e.g. from assets/materials/water.png) to verify PNG skin pipeline:
    const auto paths = AssetPaths::discover();
    if (!paths.assets_dir.empty() && std::filesystem::exists(paths.assets_dir / "materials" / "water.png")) {
        PlayerSkin custom = PlayerSkin::default_human();
        const auto old_rev = custom.revision;
        CHECK(custom.load_png(paths.assets_dir / "materials" / "water.png"));
        CHECK(custom.revision == old_rev + 1);
        const auto custom_model = PlayerVoxelModel::from_skin(custom);
        CHECK(!custom_model.quads.empty());
    }

    std::cout << "Player tests passed\n";
}
