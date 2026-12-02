#include "voxgie/entity_interpolation.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_set>
namespace voxgie {
EntityInterpolation::Snapshot EntityInterpolation::sample(const Snapshot& authoritative,double now) {
    if(!std::isfinite(now))return authoritative;
    Snapshot result;result.reserve(authoritative.size());std::unordered_set<std::uint64_t> live;
    constexpr double duration=.1,teleport_limit=32;
    for(const auto& entity:authoritative) {
        live.insert(entity->id());auto origin=entity->origin();double target=double(origin.y)+entity->offset_y();
        auto [it,inserted]=motions_.try_emplace(entity->id(),Motion{entity->revision(),origin.x,origin.z,target,target,now,duration});
        auto& m=it->second;
        if(inserted)if(auto first=entity->initial_pose()) {
            auto [p,offset]=*first;double start=double(p.y)+offset;
            if(p.x==origin.x && p.z==origin.z && std::abs(start-target)<=teleport_limit && start!=target) {m.from=start;m.duration=.25;}
        }
        auto position=[&] {auto alpha=std::clamp((now-m.started)/m.duration,0.0,1.0);return m.from+(m.to-m.from)*alpha;};
        if(!inserted && (m.revision!=entity->revision() || m.x!=origin.x || m.z!=origin.z || std::abs(m.to-target)>teleport_limit || now<m.started)) {
            m={entity->revision(),origin.x,origin.z,target,target,now,duration};
        } else if(!inserted && m.to!=target) {
            m.from=position();m.to=target;m.started=now;m.duration=duration;
        }
        double y=position();auto integer=static_cast<std::int64_t>(std::floor(y));double fraction=y-double(integer);
        auto visual=std::make_shared<EntityReplica>(*entity);
        if(!visual->set_pose({origin.x,integer,origin.z},fraction))result.push_back(entity);
        else result.push_back(std::move(visual));
    }
    for(auto it=motions_.begin();it!=motions_.end();)if(!live.contains(it->first))it=motions_.erase(it);else ++it;
    return result;
}
}
