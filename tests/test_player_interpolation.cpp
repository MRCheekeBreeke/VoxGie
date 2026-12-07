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
    {
        std::vector<RemotePlayer> ext;
        // Extended 10-token per-player wire format: id x y z yaw pitch vx vy vz anim_flags
        const std::uint32_t flags_walk = avatar_flag_oriented | avatar_flag_grounded;
        const std::string wire = "OK 2 1 -12.5 40.25 3.75 1.5 -0.25 18.0 0.0 -2.0 " + std::to_string(flags_walk)
                               + " 2 0 41 -5 -3.1 0.5 0 4.5 0 " + std::to_string(avatar_flag_oriented);
        require(parse_player_state(wire,99,ext) && ext.size()==2,"10-token articulated state");
        require(near(ext[0].position.x,-12.5) && near(ext[0].yaw,1.5) && near(ext[0].vx,18.0) && ext[0].has_pose,"avatar 0 fields");
        require(near(ext[1].yaw,-3.1) && near(ext[1].vy,4.5) && ext[1].has_pose,"avatar 1 fields");

        // C1 Hermite interpolation + damped dead-reckoning across network jitter at 120 Hz render rate
        PlayerInterpolation av_interp;
        const double render_dt=1.0/120.0;
        double t=0.0;
        double prev_x=0.0;
        bool saw_leg_stride=false;
        auto make_rp=[&](double x,double yaw,double vx) {
            RemotePlayer rp{};
            rp.id=7; rp.position={x,10.0,0.0}; rp.yaw=yaw; rp.pitch=0.1;
            rp.vx=vx; rp.vy=0.0; rp.vz=0.0;
            rp.anim_flags=flags_walk; rp.has_pose=true;
            return rp;
        };
        auto push_and_step=[&](double target_x,double yaw,double vx,double duration){
            const int steps=static_cast<int>(std::round(duration/render_dt));
            for(int s=0;s<steps;++s) {
                t+=render_dt;
                const auto avs=av_interp.sample_avatars({make_rp(target_x,yaw,vx)},t);
                require(avs.size()==1 && avs[0].id==7 && avs[0].oriented,"single oriented avatar sampled");
                require(std::abs(avs[0].position.x-prev_x)<0.65,"smooth frame delta under jitter");
                require(avs[0].position.x>=prev_x-1e-6,"monotonic forward motion");
                if(std::abs(avs[0].right_leg_pitch)>0.05) saw_leg_stride=true;
                prev_x=avs[0].position.x;
            }
        };
        (void)av_interp.sample_avatars({make_rp(0.0, 3.10, 20.0)},0.0);
        push_and_step(0.7, -3.10, 20.0, 0.035);  // jittery 35ms gap + yaw wrap across +-pi
        push_and_step(2.2, -3.05, 20.0, 0.075);  // jittery 75ms gap
        push_and_step(2.7, -3.00, 20.0, 0.025);  // short 25ms gap
        // Simulate 120 ms packet drought: damped dead-reckoning continues smoothly, then decelerates safely
        const double x_before_drought=prev_x;
        push_and_step(2.7, -3.00, 20.0, 0.120);
        require(prev_x>x_before_drought+0.05,"dead-reckoning bridges packet delay without freezing");
        require(prev_x<6.5,"dead-reckoning is bounded and damped");
        // Recovery packet arrives: seamless C1 retarget without backward snap
        push_and_step(4.8, -2.95, 20.0, 0.050);
        require(saw_leg_stride,"articulated leg gait stays active across jitter");
    }
    std::mt19937 rng(1901);for(int n=0;n<20000;++n) {std::string data(rng()%200,' ');for(auto& c:data)c=char(rng()%256);std::vector<RemotePlayer> v{{123,{1,2,3}}};if(!parse_player_state(data,99,v))require(v.size()==1 && v[0].id==123,"random malformed state");}
    std::cout<<"Player state validation and ID-based visual interpolation passed\n";
}
