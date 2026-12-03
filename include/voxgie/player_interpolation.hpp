#pragma once
#include "voxgie/player.hpp"
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>
namespace voxgie {
struct RemotePlayer {std::uint64_t id=0;Point position;};
bool valid_player_position(Point position);
bool parse_player_join(std::string_view response,std::uint64_t& id,Point& position);
// Validates the entire response before publishing any player positions.
bool parse_player_state(std::string_view response,std::uint64_t self,std::vector<RemotePlayer>& out);
// Presentation only: no extrapolation, physics, prediction or authority.
class PlayerInterpolation {
    struct Motion {Point from,to;double started;};
    std::unordered_map<std::uint64_t,Motion> motions_;
public:
    std::vector<Point> sample(const std::vector<RemotePlayer>& players,double now);
};
}
