#include "voxgie/player.hpp"
#include <cmath>
#include <cstdlib>
#include <iostream>
#define CHECK(x) do { if (!(x)) { std::cerr << "FAIL " << __LINE__ << " " << #x << '\n'; std::exit(1); } } while (0)
int main() {
    using namespace voxgie;
    auto floor=[](Vec3 p) { return p.y < 0; };
    CHECK(!player_collides({0,0,0},floor)); CHECK(player_collides({0,-0.1,0},floor));
    Player p; p.feet={0,10,0};
    for(int i=0;i<200;++i) move_player(p,0,0,0,0.016,floor);
    CHECK(p.feet.y>=0 && p.feet.y<0.4);
    double y=p.feet.y; p.flying=true;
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
    CHECK(p.feet.x>5 && p.feet.y>=1);
    auto ceiling=[](Vec3 v) { return v.y<0 || v.y>=20; };
    p.feet={0,0,0};p.flying=true;
    for(int i=0;i<60;++i) move_player(p,0,0,1,0.016,ceiling);
    CHECK(p.feet.y<=2.001);
    std::cout << "Player tests passed\n";
}
