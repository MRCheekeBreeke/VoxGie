#include "voxgie/rotation_motion.hpp"
#include <algorithm>
#include <cmath>
namespace voxgie {
std::optional<RotationMotion> RotationMotion::restore(const VoxelBody& body,RotationPivot pivot,double angle,bool stopped,
    const VoxelBody::Blocked& blocked,std::size_t max_checks) {
    constexpr double half_pi=1.57079632679489661923;
    if(!std::isfinite(angle) || std::abs(angle)>half_pi || angle*pivot.sign>0 || body.velocity_y()!=0 ||
       (pivot.axis==0 && pivot.pivot.z!=0) || (pivot.axis==2 && pivot.pivot.x!=0) ||
       body.sweep_rotation(pivot,angle,angle,blocked,max_checks)!=RotationCheck::clear)return std::nullopt;
    RotationMotion result;result.body_=body;result.pivot_=pivot;result.angle_=angle;result.stopped_=stopped;return result;
}
std::optional<RotationMotion> RotationMotion::begin(const VoxelBody& body,RotationPivot pivot,
    const VoxelBody::Blocked& blocked,std::size_t max_checks) {
    return restore(body,pivot,0,false,blocked,max_checks);
}
RotationMotion::Step RotationMotion::advance(double dt,double speed,
    const VoxelBody::Blocked& blocked,std::size_t max_checks) {
    constexpr double half_pi=1.57079632679489661923;
    if(!std::isfinite(dt) || dt<=0 || dt>.05 || !std::isfinite(speed) || speed<=0 || speed>10 || !max_checks)return Step::invalid;
    if(stopped_)return Step::stopped;
    if(std::abs(angle_)>=half_pi)return Step::complete;
    double target=-pivot_.sign*std::min(half_pi,std::abs(angle_)+dt*speed);
    auto result=body_.sweep_rotation(pivot_,angle_,target,blocked,max_checks);
    if(result==RotationCheck::invalid)return Step::invalid;
    if(result==RotationCheck::limit)return Step::limit;
    if(result==RotationCheck::clear) {
        angle_=target;return std::abs(angle_)>=half_pi?Step::complete:Step::moved;
    }
    // Search only within the already requested step. Never update the pose
    // until all searches have completed; an exhausted budget is not contact.
    double safe=angle_,unsafe=target;
    for(int i=0;i<8;++i) {
        double mid=(safe+unsafe)*.5;
        auto check=body_.sweep_rotation(pivot_,angle_,mid,blocked,max_checks);
        if(check==RotationCheck::invalid)return Step::invalid;
        if(check==RotationCheck::limit)return Step::limit;
        if(check==RotationCheck::clear)safe=mid;else unsafe=mid;
    }
    angle_=safe;stopped_=true;return Step::stopped;
}
}
