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
    std::istringstream in{std::string(response)};
    std::vector<std::string> tokens;
    for(std::string tok;in>>tok;) {
        tokens.push_back(std::move(tok));
        if(tokens.size()>32u*10u+4u)return false;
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

    auto parse_num=[](const std::string& s,double& v)->bool {
        std::istringstream ss(s);
        std::string extra;
        return bool(ss>>v) && !(ss>>extra) && std::isfinite(v);
    };

    std::vector<RemotePlayer> result;result.reserve(n);
    std::unordered_set<std::uint64_t> ids;
    for(unsigned i=0;i<n;++i) {
        const std::size_t base=2u+static_cast<std::size_t>(i)*stride;
        RemotePlayer player{};
        const auto& id_tok=tokens[base];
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
            const auto& f_tok=tokens[base+9];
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
        const double dur=player.has_pose?0.042:0.10;
        AvatarTrack init{};
        init.from=player.position; init.to=player.position;
        init.from_yaw=player.yaw;  init.to_yaw=player.yaw;
        init.from_pitch=player.pitch; init.to_pitch=player.pitch;
        init.body_yaw=player.yaw;
        init.vx=player.vx; init.vy=player.vy; init.vz=player.vz;
        init.anim_flags=player.anim_flags;
        init.started=now; init.last_eval=now; init.duration=dur;
        init.oriented=player.has_pose;

        auto [it,inserted]=avatar_tracks_.try_emplace(player.id,init);
        auto& tr=it->second;
        auto cur_pos=[&] {
            const double a=std::clamp((now-tr.started)/tr.duration,0.0,1.0);
            return Point{tr.from.x+(tr.to.x-tr.from.x)*a,tr.from.y+(tr.to.y-tr.from.y)*a,tr.from.z+(tr.to.z-tr.from.z)*a};
        };
        auto cur_yaw=[&] {
            const double a=std::clamp((now-tr.started)/tr.duration,0.0,1.0);
            return wrap_angle_rad(tr.from_yaw+wrap_angle_rad(tr.to_yaw-tr.from_yaw)*a);
        };
        auto cur_pitch=[&] {
            const double a=std::clamp((now-tr.started)/tr.duration,0.0,1.0);
            return tr.from_pitch+(tr.to_pitch-tr.from_pitch)*a;
        };

        const double dx=player.position.x-tr.to.x;
        const double dy=player.position.y-tr.to.y;
        const double dz=player.position.z-tr.to.z;
        const bool target_changed=(dx!=0.0 || dy!=0.0 || dz!=0.0 ||
                                   wrap_angle_rad(player.yaw-tr.to_yaw)!=0.0 ||
                                   player.pitch!=tr.to_pitch ||
                                   tr.oriented!=player.has_pose);
        if(!inserted && (now<tr.started || dx*dx+dy*dy+dz*dz>teleport*teleport)) {
            tr=init;
        } else if(!inserted && target_changed) {
            const Point cp=cur_pos();
            const double cy=cur_yaw();
            const double cpitch=cur_pitch();
            tr.from=cp; tr.to=player.position;
            tr.from_yaw=cy; tr.to_yaw=player.yaw;
            tr.from_pitch=cpitch; tr.to_pitch=player.pitch;
            if(!tr.oriented && player.has_pose)tr.body_yaw=player.yaw;
            tr.oriented=player.has_pose;
            tr.started=now; tr.duration=dur;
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
        const Point pos_now=cur_pos();
        if(!tr.oriented) {
            out.push_back(AvatarPose::from_point(pos_now,player.id));
            continue;
        }

        // Blend reported velocity with interpolated translation speed so walk gait never freezes between packets
        const double interp_h=(tr.duration>1e-4 && now-tr.started<tr.duration*1.35)
            ? (std::hypot(tr.to.x-tr.from.x,tr.to.z-tr.from.z)/tr.duration)
            : 0.0;
        const double hspeed=std::max(std::hypot(tr.vx,tr.vz),interp_h*0.85);
        if(hspeed>0.8) {
            tr.walk_phase=std::fmod(tr.walk_phase+dt*std::clamp(hspeed*0.24,2.5,14.5),6.283185307179586);
        } else {
            // Smoothly relax walk_phase toward nearest zero-crossing (0 or pi) when stopping!
            const double s=std::sin(tr.walk_phase);
            tr.walk_phase-=s*std::clamp(dt*9.0,0.0,0.8);
        }
        const double swing_prog=(tr.swing_until>now)?(1.0-(tr.swing_until-now)/0.30):0.0;
        const bool grounded=(tr.anim_flags & avatar_flag_grounded)!=0u;
        const bool crouching=(tr.anim_flags & avatar_flag_crouching)!=0u;
        const bool swimming=(tr.anim_flags & avatar_flag_swimming)!=0u;
        out.push_back(evaluate_avatar_kinematics(
            player.id,pos_now,cur_yaw(),cur_pitch(),
            hspeed,tr.vy,grounded,tr.walk_phase,swing_prog,tr.body_yaw,dt,true,
            crouching,swimming
        ));
    }
    for(auto it=avatar_tracks_.begin();it!=avatar_tracks_.end();)
        if(!live.contains(it->first))it=avatar_tracks_.erase(it);else ++it;
    return out;
}
}
