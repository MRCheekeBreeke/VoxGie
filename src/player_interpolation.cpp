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
    std::istringstream in{std::string(response)};std::string tag,count,extra;
    unsigned n=0;
    if(!(in>>tag>>count) || tag!="OK")return false;
    auto [end,ec]=std::from_chars(count.data(),count.data()+count.size(),n);
    if(ec!=std::errc{} || end!=count.data()+count.size() || n>32)return false;
    std::vector<RemotePlayer> result;result.reserve(n);std::unordered_set<std::uint64_t> ids;
    for(unsigned i=0;i<n;++i) {
        std::string id;RemotePlayer player;auto& p=player.position;
        if(!(in>>id>>p.x>>p.y>>p.z))return false;
        auto [end_id,error]=std::from_chars(id.data(),id.data()+id.size(),player.id);
        if(error!=std::errc{} || end_id!=id.data()+id.size() || player.id==self || !ids.insert(player.id).second ||
           !valid_player_position(p))return false;
        result.push_back(player);
    }
    if(in>>extra)return false;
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
}
