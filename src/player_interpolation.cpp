#include "voxgie/player_interpolation.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <sstream>
#include <string>
#include <unordered_set>
namespace voxgie {
bool valid_player_position(Point p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z) &&
        p.x >= -double(coordinate_limit) && p.x < double(coordinate_limit) &&
        p.z >= -double(coordinate_limit) && p.z < double(coordinate_limit) &&
        p.y >= -double(vertical_coordinate_limit) && p.y < double(vertical_coordinate_limit);
}
bool parse_player_join(std::string_view response,std::uint64_t& id,Point& position) {
    if(response.size()>65536)return false;
    std::istringstream in{std::string(response)};std::string tag,raw,extra;std::uint64_t parsed=0;Point point;
    if(!(in>>tag>>raw>>point.x>>point.y>>point.z) || tag!="OK" || (in>>extra) || !valid_player_position(point))return false;
    auto [end,error]=std::from_chars(raw.data(),raw.data()+raw.size(),parsed);
    if(error!=std::errc{} || end!=raw.data()+raw.size())return false;
    id=parsed;position=point;return true;
}
bool parse_player_state(std::string_view response,std::uint64_t self,std::vector<RemotePlayer>& out) {
    if(response.size()>65536)return false;
    auto is_ws=[](char c) noexcept {
        return c==' ' || static_cast<unsigned>(static_cast<unsigned char>(c)-'\t')<5u;
    };
    std::vector<std::string_view> tokens;
    tokens.reserve(32);
    std::size_t idx=0;
    while(idx<response.size()) {
        while(idx<response.size() && is_ws(response[idx]))++idx;
        if(idx>=response.size())break;
        std::size_t end_i=idx+1;
        while(end_i<response.size() && !is_ws(response[end_i]))++end_i;
        tokens.push_back(response.substr(idx,end_i-idx));
        if(tokens.size()>32u*10u+4u)return false;
        idx=end_i;
    }
    if(tokens.size()<2 || tokens[0]!="OK")return false;
    unsigned n=0;
    auto [end,ec]=std::from_chars(tokens[1].data(),tokens[1].data()+tokens[1].size(),n);
    if(ec!=std::errc{} || end!=tokens[1].data()+tokens[1].size() || n>32)return false;

    const std::size_t rem=tokens.size()-2u;
    if(n==0) {
        if(rem!=0)return false;
        out.clear();return true;
    }
    const bool extended=(rem==static_cast<std::size_t>(n)*10u);
    if(!extended && rem!=static_cast<std::size_t>(n)*4u)return false;
    const std::size_t stride=extended?10u:4u;

    auto parse_num=[](std::string_view s,double& v)->bool {
        if(!s.empty() && s.front()=='+') s.remove_prefix(1);
        if(s.empty()) return false;
        auto [ptr,pec]=std::from_chars(s.data(),s.data()+s.size(),v);
        return pec==std::errc{} && ptr==s.data()+s.size() && std::isfinite(v);
    };

    std::vector<RemotePlayer> result;result.reserve(n);
    std::unordered_set<std::uint64_t> ids;
    for(unsigned i=0;i<n;++i) {
        const std::size_t base=2u+static_cast<std::size_t>(i)*stride;
        RemotePlayer player{};
        const auto id_tok=tokens[base];
        auto [end_id,error]=std::from_chars(id_tok.data(),id_tok.data()+id_tok.size(),player.id);
        if(error!=std::errc{} || end_id!=id_tok.data()+id_tok.size() || player.id==self || !ids.insert(player.id).second)return false;
        if(!parse_num(tokens[base+1],player.position.x) ||
           !parse_num(tokens[base+2],player.position.y) ||
           !parse_num(tokens[base+3],player.position.z) ||
           !valid_player_position(player.position))return false;
        if(extended) {
            if(!parse_num(tokens[base+4],player.yaw) ||
               !parse_num(tokens[base+5],player.pitch) ||
               !parse_num(tokens[base+6],player.vx) ||
               !parse_num(tokens[base+7],player.vy) ||
               !parse_num(tokens[base+8],player.vz))return false;
            const auto f_tok=tokens[base+9];
            auto [end_f,err_f]=std::from_chars(f_tok.data(),f_tok.data()+f_tok.size(),player.anim_flags);
            if(err_f!=std::errc{} || end_f!=f_tok.data()+f_tok.size())return false;
            if(std::abs(player.yaw)>1000.0 || std::abs(player.pitch)>4.0 ||
               std::abs(player.vx)>2000.0 || std::abs(player.vy)>2000.0 || std::abs(player.vz)>2000.0)return false;
            player.has_pose=(player.anim_flags & avatar_flag_oriented)!=0u;
        }
        result.push_back(player);
    }
    out=std::move(result);return true;
}
std::vector<Point> PlayerInterpolation::sample(const std::vector<RemotePlayer>& players,double now) {
    std::vector<Point> out;out.reserve(players.size());
    if(!std::isfinite(now)) {for(const auto& p:players)out.push_back(p.position);return out;}
    constexpr double duration=.1, teleport=32.;std::unordered_set<std::uint64_t> live;
    for(const auto& player:players) {
        live.insert(player.id);const auto target=player.position;
        auto [it,inserted]=motions_.try_emplace(player.id,Motion{target,target,now});auto& m=it->second;
        auto current=[&] {auto a=std::clamp((now-m.started)/duration,0.,1.);return Point{m.from.x+(m.to.x-m.from.x)*a,m.from.y+(m.to.y-m.from.y)*a,m.from.z+(m.to.z-m.from.z)*a};};
        auto dx=target.x-m.to.x,dy=target.y-m.to.y,dz=target.z-m.to.z;
        if(!inserted && (now<m.started || dx*dx+dy*dy+dz*dz>teleport*teleport))m={target,target,now};
        else if(!inserted && (dx!=0 || dy!=0 || dz!=0))m={current(),target,now};
        out.push_back(current());
    }
    for(auto it=motions_.begin();it!=motions_.end();)if(!live.contains(it->first))it=motions_.erase(it);else ++it;
    return out;
}
std::vector<AvatarPose> PlayerInterpolation::sample_avatars(const std::vector<RemotePlayer>& players,double now) {
    std::vector<AvatarPose> out;
    out.reserve(players.size());
    if(!std::isfinite(now)) {
        for(const auto& p:players)out.push_back(AvatarPose::from_point(p.position,p.id));
        return out;
    }
    constexpr double teleport=32.0;
    std::unordered_set<std::uint64_t> live;
    for(const auto& player:players) {
        live.insert(player.id);
        AvatarTrack init{};
        init.from=player.position; init.to=player.position; init.net_target=player.position;
        init.from_vx=player.vx; init.from_vy=player.vy; init.from_vz=player.vz;
        init.from_yaw=player.yaw;  init.to_yaw=player.yaw;
        init.from_pitch=player.pitch; init.to_pitch=player.pitch;
        init.body_yaw=player.yaw;
        init.vx=player.vx; init.vy=player.vy; init.vz=player.vz;
        init.smooth_hspeed=std::hypot(player.vx,player.vz);
        init.smooth_swim=((player.anim_flags & avatar_flag_swimming)!=0u)?1.0:0.0;
        init.smoothed_gap=player.has_pose?0.025:0.10;
        init.anim_flags=player.anim_flags;
        init.started=now; init.last_eval=now;
        init.duration=player.has_pose?0.028:0.10;
        init.oriented=player.has_pose;

        auto [it,inserted]=avatar_tracks_.try_emplace(player.id,init);
        auto& tr=it->second;

        // C1-continuous Hermite spline on [0, duration] + smooth exponentially damped dead-reckoning for late packets:
        auto eval_axis=[](double p0, double p1, double v0, double v1, double T, double elapsed, bool has_vel, double& out_vel) noexcept -> double {
            if(T <= 1e-5) { out_vel = v1; return p1; }
            if(!has_vel) {
                const double a = std::clamp(elapsed / T, 0.0, 1.0);
                out_vel = (elapsed < T) ? ((p1 - p0) / T) : 0.0;
                return p0 + (p1 - p0) * a;
            }
            if(elapsed <= 0.0) { out_vel = v0; return p0; }
            if(elapsed < T) {
                const double t = elapsed / T;
                const double t2 = t * t, t3 = t2 * t;
                const double delta = p1 - p0;
                const double max_m = std::abs(delta) * 2.1;
                double m0 = std::clamp(v0 * T, -max_m, max_m);
                double m1 = std::clamp(v1 * T, -max_m, max_m);
                if(m0 * delta < 0.0) m0 = 0.0;
                if(m1 * delta < 0.0) m1 = 0.0;
                const double h00 = 2.0 * t3 - 3.0 * t2 + 1.0;
                const double h10 = t3 - 2.0 * t2 + t;
                const double h01 = -2.0 * t3 + 3.0 * t2;
                const double h11 = t3 - t2;
                const double dh00 = 6.0 * t2 - 6.0 * t;
                const double dh10 = 3.0 * t2 - 4.0 * t + 1.0;
                const double dh01 = -6.0 * t2 + 6.0 * t;
                const double dh11 = 3.0 * t2 - 2.0 * t;
                out_vel = (dh00 * p0 + dh10 * m0 + dh01 * p1 + dh11 * m1) / T;
                return h00 * p0 + h10 * m0 + h01 * p1 + h11 * m1;
            }
            constexpr double kDamp = 16.0;
            const double over = std::min(elapsed - T, 0.075);
            const double decay = std::exp(-kDamp * over);
            const double eff = (1.0 - decay) / kDamp;
            out_vel = v1 * decay;
            return p1 + v1 * eff;
        };

        auto eval_kinematics=[&](Point& out_p, double& ovx, double& ovy, double& ovz) {
            const double elapsed = now - tr.started;
            out_p.x = eval_axis(tr.from.x, tr.to.x, tr.from_vx, tr.vx, tr.duration, elapsed, tr.oriented, ovx);
            out_p.y = eval_axis(tr.from.y, tr.to.y, tr.from_vy, tr.vy, tr.duration, elapsed, tr.oriented, ovy);
            out_p.z = eval_axis(tr.from.z, tr.to.z, tr.from_vz, tr.vz, tr.duration, elapsed, tr.oriented, ovz);
        };
        auto cur_yaw=[&] {
            const double a=std::clamp((now-tr.started)/std::max(tr.duration,1e-4),0.0,1.0);
            const double s=a*a*(3.0-2.0*a);
            return wrap_angle_rad(tr.from_yaw+wrap_angle_rad(tr.to_yaw-tr.from_yaw)*s);
        };
        auto cur_pitch=[&] {
            const double a=std::clamp((now-tr.started)/std::max(tr.duration,1e-4),0.0,1.0);
            const double s=a*a*(3.0-2.0*a);
            return tr.from_pitch+(tr.to_pitch-tr.from_pitch)*s;
        };

        const double dx=player.position.x-tr.net_target.x;
        const double dy=player.position.y-tr.net_target.y;
        const double dz=player.position.z-tr.net_target.z;
        const bool vel_changed=(player.vx!=tr.vx || player.vy!=tr.vy || player.vz!=tr.vz);
        const bool target_changed=(dx!=0.0 || dy!=0.0 || dz!=0.0 ||
                                   vel_changed ||
                                   wrap_angle_rad(player.yaw-tr.to_yaw)!=0.0 ||
                                   player.pitch!=tr.to_pitch ||
                                   tr.oriented!=player.has_pose);
        if(!inserted && (now<tr.started || dx*dx+dy*dy+dz*dz>teleport*teleport)) {
            tr=init;
        } else if(!inserted && target_changed) {
            Point cp{}; double cvx=0.0, cvy=0.0, cvz=0.0;
            eval_kinematics(cp, cvx, cvy, cvz);
            const double cy=cur_yaw();
            const double cpitch=cur_pitch();
            const double gap=now-tr.started;
            if(gap>=0.008 && gap<=0.30) {
                tr.smoothed_gap=tr.smoothed_gap*0.65 + gap*0.35;
            }
            const double next_dur=player.has_pose ? std::clamp(tr.smoothed_gap*1.06, 0.022, 0.140) : 0.10;
            auto resolve_target=[next_dur](double cur, double tgt, double vel) noexcept -> double {
                if(std::abs(vel) > 0.1 && (tgt - cur) * vel < 0.0 && std::abs(tgt - cur) < 2.0) {
                    return cur + vel * next_dur * 0.25;
                }
                return tgt;
            };
            if((player.anim_flags & avatar_flag_grounded)!=0u && dy>0.25 && dy<1.45 && std::abs(player.vy)<4.0) {
                tr.step_smooth_y=std::clamp(tr.step_smooth_y-dy,-3.2,0.8);
            }
            tr.net_target=player.position;
            tr.from=cp;
            tr.to={resolve_target(cp.x, player.position.x, player.vx),
                   resolve_target(cp.y, player.position.y, player.vy),
                   resolve_target(cp.z, player.position.z, player.vz)};
            tr.from_vx=cvx; tr.from_vy=cvy; tr.from_vz=cvz;
            tr.from_yaw=cy; tr.to_yaw=player.yaw;
            tr.from_pitch=cpitch; tr.to_pitch=player.pitch;
            if(!tr.oriented && player.has_pose)tr.body_yaw=player.yaw;
            tr.oriented=player.has_pose;
            tr.started=now;
            tr.duration=next_dur;
        }
        tr.vx=player.vx; tr.vy=player.vy; tr.vz=player.vz;
        tr.anim_flags=player.anim_flags;

        const bool swing_flag=(player.anim_flags & avatar_flag_swing)!=0u;
        if(swing_flag && !tr.prev_swing_flag) {
            tr.swing_until=now+0.30;
        } else if(swing_flag && now>=tr.swing_until) {
            tr.swing_until=now+0.30;
        }
        tr.prev_swing_flag=swing_flag;

        const double dt=std::clamp(now-tr.last_eval,0.0,0.1);
        tr.last_eval=now;
        tr.step_smooth_y*=std::exp(-18.0*dt);
        if(std::abs(tr.step_smooth_y)<1e-4)tr.step_smooth_y=0.0;
        Point pos_now{}; double inst_vx=0.0, inst_vy=0.0, inst_vz=0.0;
        eval_kinematics(pos_now, inst_vx, inst_vy, inst_vz);
        pos_now.y+=tr.step_smooth_y;
        if(!tr.oriented) {
            out.push_back(AvatarPose::from_point(pos_now,player.id));
            continue;
        }

        const double raw_hspeed=std::max(std::hypot(tr.vx,tr.vz), std::hypot(inst_vx,inst_vz)*0.92);
        const double blend_k=1.0-std::exp(-24.0*std::max(dt,0.001));
        tr.smooth_hspeed += (raw_hspeed - tr.smooth_hspeed) * blend_k;
        const double hspeed=(raw_hspeed>0.8 && tr.smooth_hspeed<0.8) ? raw_hspeed : tr.smooth_hspeed;
        const bool swimming=(tr.anim_flags & avatar_flag_swimming)!=0u;
        const double swim_target=swimming?1.0:0.0;
        tr.smooth_swim += (swim_target - tr.smooth_swim) * (1.0 - std::exp(-8.5 * std::max(dt, 0.001)));
        if(std::abs(tr.smooth_swim - swim_target) < 1e-4) tr.smooth_swim = swim_target;
        if(hspeed>0.8 || swimming) {
            tr.walk_phase=std::fmod(tr.walk_phase+dt*avatar_walk_cadence(hspeed, swimming),6.283185307179586);
        } else {
            // Smoothly relax walk_phase toward nearest zero-crossing (0 or pi) when stopping!
            const double s=std::sin(tr.walk_phase);
            tr.walk_phase-=s*std::clamp(dt*9.0,0.0,0.8);
        }
        const double swing_prog=(tr.swing_until>now)?(1.0-(tr.swing_until-now)/0.30):0.0;
        const bool grounded=(tr.anim_flags & avatar_flag_grounded)!=0u;
        const bool crouching=(tr.anim_flags & avatar_flag_crouching)!=0u;
        out.push_back(evaluate_avatar_kinematics(
            player.id,pos_now,cur_yaw(),cur_pitch(),
            hspeed,tr.vy,grounded,tr.walk_phase,swing_prog,tr.body_yaw,dt,true,
            crouching,swimming,tr.smooth_swim
        ));
    }
    for(auto it=avatar_tracks_.begin();it!=avatar_tracks_.end();)
        if(!live.contains(it->first))it=avatar_tracks_.erase(it);else ++it;
    return out;
}
}
