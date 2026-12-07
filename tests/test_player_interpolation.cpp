#include "voxgie/player_interpolation.hpp"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>
void require(bool condition,const char* message){if(!condition){std::cerr<<message<<'\n';std::exit(1);}}
bool near(double a,double b){return std::abs(a-b)<1e-6;}
int main(){
    using namespace voxgie;
    std::uint64_t id=44;Point spawn{1,2,3};
    require(parse_player_join("OK 7 8 40 8",id,spawn) && id==7 && spawn.y==40,"valid join");
    for(auto bad:{"OK -1 0 0 0","OK 1 inf 0 0","OK 1 0 0 4398046511104","OK 1 0 0 0 extra","OK 1 0 0"})
        require(!parse_player_join(bad,id,spawn) && id==7 && spawn.y==40,"bad join rejected atomically");
    std::vector<RemotePlayer> p{{42,{5,6,7}}};
    require(parse_player_state("OK 2 1 0 40 3 2 -1 41 -5",99,p) && p.size()==2 && p[1].position.z==-5,"valid state");
    for(auto bad:{"OK 1 99 0 0 0","OK 2 1 0 0 0 1 1 0 0","OK 1 -1 0 0 0","OK 1 3 nan 0 0","OK 1 3 4398046511104 0 0","OK 1 3 0 4398046511104 0","OK 1 3 0 0 0 trailing","OK 33","OK 1 3 1 2"}) {
        auto before=p;require(!parse_player_state(bad,99,p) && p.size()==before.size() && p[0].id==before[0].id,"bad state rejected atomically");
    }
    PlayerInterpolation interp;
    auto first=interp.sample({{1,{0,0,0}},{2,{1,0,0}}},0);require(near(first[0].x,0) && near(first[1].x,1),"initial");
    auto step=interp.sample({{2,{1,0,0}},{1,{10,4,0}}},.1);require(near(step[1].x,0),"new target starts continuously by id");
    auto mid=interp.sample({{1,{10,4,0}},{2,{1,0,0}}},.15);require(near(mid[0].x,5) && near(mid[0].y,2),"halfway");
    auto next=interp.sample({{1,{20,4,0}},{2,{1,0,0}}},.15);require(near(next[0].x,5),"retarget continuous");
    auto end=interp.sample({{1,{20,4,0}}},.3);require(near(end[0].x,20),"no extrapolation");
    auto tele=interp.sample({{1,{100,4,0}}},.31);require(near(tele[0].x,100),"teleport snaps");
    interp.sample({},.32);auto reconnect=interp.sample({{1,{3,0,0}}},.33);require(near(reconnect[0].x,3),"removed state not reused");
    auto backward=interp.sample({{1,{4,0,0}}},.2);require(near(backward[0].x,4),"backward clock snaps");
    auto invalid=interp.sample({{1,{8,0,0}}},std::numeric_limits<double>::quiet_NaN());require(near(invalid[0].x,8),"invalid clock leaves authoritative data");
    std::mt19937 rng(1901);for(int n=0;n<20000;++n) {std::string data(rng()%200,' ');for(auto& c:data)c=char(rng()%256);std::vector<RemotePlayer> v{{123,{1,2,3}}};if(!parse_player_state(data,99,v))require(v.size()==1 && v[0].id==123,"random malformed state");}
    std::cout<<"Player state validation and ID-based visual interpolation passed\n";
}
