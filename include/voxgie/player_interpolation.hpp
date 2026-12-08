#pragma once
#include "voxgie/player.hpp"
#include "voxgie/player_model.hpp"
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>
namespace voxgie {
struct RemotePlayer {
    std::uint64_t id=0;
    Point position{};
    double yaw=0.0, pitch=0.0;
    double vx=0.0, vy=0.0, vz=0.0;
    std::uint32_t anim_flags=0;
    bool has_pose=false;
};
bool valid_player_position(Point position);
bool parse_player_join(std::string_view response,std::uint64_t& id,Point& position);
// Validates the entire response before publishing any player positions.
bool parse_player_state(std::string_view response,std::uint64_t self,std::vector<RemotePlayer>& out);
// Presentation only: no extrapolation, physics, prediction or authority.
class PlayerInterpolation {
    struct Motion {Point from,to;double started;};
    struct AvatarTrack {
        Point from{}, to{}, net_target{};
        double from_vx=0.0, from_vy=0.0, from_vz=0.0;
        double from_yaw=0.0, to_yaw=0.0;
        double from_pitch=0.0, to_pitch=0.0;
        double body_yaw=0.0;
        double vx=0.0, vy=0.0, vz=0.0;
        double smooth_hspeed=0.0;
        double smooth_swim=0.0;
        double step_smooth_y=0.0;
        double smoothed_gap=0.025;
        std::uint32_t anim_flags=0;
        double walk_phase=0.0;
        double swing_until=-1.0;
        bool prev_swing_flag=false;
        double started=0.0;
        double last_eval=0.0;
        double duration=0.028;
        bool oriented=false;
    };
    std::unordered_map<std::uint64_t,Motion> motions_;
    std::unordered_map<std::uint64_t,AvatarTrack> avatar_tracks_;
public:
    std::vector<Point> sample(const std::vector<RemotePlayer>& players,double now);
    std::vector<AvatarPose> sample_avatars(const std::vector<RemotePlayer>& players,double now);
};
}
