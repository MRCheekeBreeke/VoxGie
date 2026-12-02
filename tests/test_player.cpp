#include "voxgie/player.hpp"
#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <iostream>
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
    std::cout << "Player tests passed\n";
}
