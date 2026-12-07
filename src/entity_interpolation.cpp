#include "voxgie/entity_interpolation.hpp"
#include <algorithm>
#include <cmath>
#include <unordered_set>
namespace voxgie {
EntityInterpolation::Snapshot EntityInterpolation::sample(const Snapshot& authoritative,double now) {
    if(!std::isfinite(now))return authoritative;
    Snapshot result;result.reserve(authoritative.size());std::unordered_set<std::uint64_t> live;
    constexpr double duration=.1,default_duration_6d=.034,teleport_limit=32;
    for(const auto& entity:authoritative) {
        live.insert(entity->id());
        if(const auto& p6=entity->pose6d()) {
            motions_.erase(entity->id());
            angular_.erase(entity->id());
            const EntityPose6D& target=*p6;
            auto [it,inserted]=tracks6d_.try_emplace(
                entity->id(),
                Track6D{entity->revision(),target.com_pos,target.com_pos,target.orient,target.orient,
                        target.local_com,target.lin_vel,target.ang_vel,now,now,default_duration_6d}
            );
            auto& tr=it->second;
            auto eval_pos=[&]() -> Vec3d {
                const double elapsed=now-tr.started;
                if(elapsed<=0.0)return tr.from_pos;
                if(!(tr.from_pos==tr.to_pos)) {
                    if(elapsed<tr.duration) {
                        const double t=elapsed/tr.duration;
                        return tr.from_pos+(tr.to_pos-tr.from_pos)*t;
                    }
                    const double over=std::min(elapsed-tr.duration,0.055);
                    if(over<=1e-6 || tr.lin_vel.norm_sq()<=1e-4)return tr.to_pos;
                    const double eff=over*std::exp(-14.0*over);
                    return tr.to_pos+tr.lin_vel*eff;
                }
                const double over=std::min(elapsed,0.055);
                if(over<=1e-6 || tr.lin_vel.norm_sq()<=1e-4)return tr.to_pos;
                const double eff=over*std::exp(-14.0*over);
                return tr.to_pos+tr.lin_vel*eff;
            };
            auto eval_orient=[&]() -> Quatd {
                const double elapsed=now-tr.started;
                if(elapsed<=0.0)return tr.from_orient;
                if(!(tr.from_orient==tr.to_orient)) {
                    if(elapsed<tr.duration) {
                        const double t=elapsed/tr.duration;
                        return Quatd::slerp(tr.from_orient,tr.to_orient,t);
                    }
                    const double over=std::min(elapsed-tr.duration,0.055);
                    if(over<=1e-6 || tr.ang_vel.norm_sq()<=1e-5)return tr.to_orient;
                    const double eff=over*std::exp(-14.0*over);
                    return tr.to_orient.integrate(tr.ang_vel,eff);
                }
                const double over=std::min(elapsed,0.055);
                if(over<=1e-6 || tr.ang_vel.norm_sq()<=1e-5)return tr.to_orient;
                const double eff=over*std::exp(-14.0*over);
                return tr.to_orient.integrate(tr.ang_vel,eff);
            };
            if(!inserted) {
                auto adapt_duration=[&]() -> double {
                    const double gap=now-tr.last_packet;
                    if(gap>=0.008 && gap<=0.12) {
                        return std::clamp(tr.duration*0.60+(gap+0.005)*0.40,0.022,0.080);
                    }
                    return tr.duration;
                };
                if(now<tr.started) {
                    tr={entity->revision(),target.com_pos,target.com_pos,target.orient,target.orient,
                        target.local_com,target.lin_vel,target.ang_vel,now,now,default_duration_6d};
                } else if(tr.revision!=entity->revision()) {
                    const Quatd cur_q=eval_orient();
                    const Vec3d cur_p=eval_pos()+cur_q.rotate(target.local_com-tr.local_com);
                    const double next_dur=adapt_duration();
                    if((cur_p-target.com_pos).norm()<=teleport_limit) {
                        tr={entity->revision(),cur_p,target.com_pos,cur_q,target.orient,
                            target.local_com,target.lin_vel,target.ang_vel,now,now,next_dur};
                    } else {
                        tr={entity->revision(),target.com_pos,target.com_pos,target.orient,target.orient,
                            target.local_com,target.lin_vel,target.ang_vel,now,now,default_duration_6d};
                    }
                } else {
                    const bool pose_changed=!(tr.to_pos==target.com_pos) || !(tr.to_orient==target.orient) || !(tr.local_com==target.local_com);
                    if(pose_changed) {
                        const Vec3d cur_p=eval_pos();
                        const Quatd cur_q=eval_orient();
                        const double next_dur=adapt_duration();
                        if((cur_p-target.com_pos).norm()>teleport_limit) {
                            tr={entity->revision(),target.com_pos,target.com_pos,target.orient,target.orient,
                                target.local_com,target.lin_vel,target.ang_vel,now,now,default_duration_6d};
                        } else {
                            tr.from_pos=cur_p;
                            tr.from_orient=cur_q;
                            tr.to_pos=target.com_pos;
                            tr.to_orient=target.orient;
                            tr.local_com=target.local_com;
                            tr.lin_vel=target.lin_vel;
                            tr.ang_vel=target.ang_vel;
                            tr.started=now;
                            tr.last_packet=now;
                            tr.duration=next_dur;
                        }
                    } else {
                        tr.lin_vel=target.lin_vel;
                        tr.ang_vel=target.ang_vel;
                    }
                }
            }
            const Vec3d p_now=eval_pos();
            const Quatd q_now=eval_orient();
            if(p_now==target.com_pos && q_now==target.orient) {
                result.push_back(entity);
            } else {
                auto visual=std::make_shared<EntityReplica>(*entity);
                EntityPose6D vp=target;
                vp.com_pos=p_now;
                vp.orient=q_now;
                if(visual->set_pose6d(vp))result.push_back(std::move(visual));
                else result.push_back(entity);
            }
            continue;
        }
        tracks6d_.erase(entity->id());
        auto origin=entity->origin();double target=double(origin.y)+entity->offset_y();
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
        // A rotation starts only from an aligned pose. Do not retain the old
        // vertical smoothing when the authoritative body starts rotating.
        if(entity->rotation_pivot())m={entity->revision(),origin.x,origin.z,target,target,now,duration};
        double y=position();auto integer=static_cast<std::int64_t>(std::floor(y));double fraction=y-double(integer);
        auto visual=std::make_shared<EntityReplica>(*entity);
        if(!visual->set_pose({origin.x,integer,origin.z},fraction)) {result.push_back(entity);continue;}
        if(auto pivot=entity->rotation_pivot()) {
            double target_angle=entity->rotation_angle();
            auto [a,created]=angular_.try_emplace(entity->id(),Angular{entity->revision(),*pivot,target_angle,target_angle,now});
            auto& m=a->second;
            auto current=[&] {double t=std::clamp((now-m.started)/duration,0.0,1.0);return m.from+(m.to-m.from)*t;};
            if(!created && (m.revision!=entity->revision() || m.pivot.axis!=pivot->axis || m.pivot.sign!=pivot->sign || !(m.pivot.pivot==pivot->pivot) || now<m.started))
                m={entity->revision(),*pivot,target_angle,target_angle,now};
            else if(!created && m.to!=target_angle) {m.from=current();m.to=target_angle;m.started=now;}
            auto angle=current();
            if(angle!=target_angle && !visual->set_rotation(*pivot,angle)) {result.push_back(entity);continue;}
        } else angular_.erase(entity->id());
        result.push_back(std::move(visual));
    }
    for(auto it=motions_.begin();it!=motions_.end();)if(!live.contains(it->first))it=motions_.erase(it);else ++it;
    for(auto it=angular_.begin();it!=angular_.end();)if(!live.contains(it->first))it=angular_.erase(it);else ++it;
    for(auto it=tracks6d_.begin();it!=tracks6d_.end();)if(!live.contains(it->first))it=tracks6d_.erase(it);else ++it;
    return result;
}
}
