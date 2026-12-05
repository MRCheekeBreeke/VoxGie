#include "voxgie/scene.hpp"
#include "voxgie/water.hpp"
#include "voxgie/structural_load.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
namespace voxgie {
namespace {
constexpr std::array<Vec3,6> dirs={Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,1,0},Vec3{0,-1,0},Vec3{0,0,1},Vec3{0,0,-1}};
constexpr std::size_t body_limit=64;
// Sand/gravel and already active grains use the separate granular solver;
// water is a fluid, not a bonded rigid voxel.
bool structural_material(Voxel v) {return is_solid_material(v) && v!=sand && v!=gravel;}
Vec3 world_pos(const VoxelBody& b,Vec3 p,bool display) {
    auto o=b.origin();return {o.x+p.x,o.y+p.y+(display && b.offset_y()>=0.5?1:0),o.z+p.z};
}
std::vector<Vec3> occupied_cells(const StoredBody& b) {
    std::vector<Vec3> result;
    if(b.rotation) {
        auto angle=b.rotation->angle();
        if(b.body.sweep_rotation(b.rotation->pivot(),angle,angle,[](Vec3){return false;},250000,&result)!=RotationCheck::clear)
            throw std::runtime_error("Invalid rotated body occupancy");
    } else {
        result.reserve(b.body.cells().size()*(b.body.offset_y()>0?2:1));
        for(auto [p,v]:b.body.cells()) {(void)v;auto q=world_pos(b.body,p,false);result.push_back(q);if(b.body.offset_y()>0){++q.y;result.push_back(q);}}
    }
    return result;
}
bool in_brush(Vec3 p,Vec3 c,int r) {
    auto x=p.x-c.x,y=p.y-c.y,z=p.z-c.z;
    return x>=-r && x<=r && y>=-r && y<=r && z>=-r && z<=r && x*x+y*y+z*z<=r*r;
}
}
Scene::Scene(World& world,Storage& storage,bool physics_enabled):world_(world),storage_(storage),physics_enabled_(physics_enabled),bodies_(storage.load_bodies()) {
    if(bodies_.size()>body_limit)throw std::runtime_error("Too many active bodies for this prototype");
    for(const auto& record:bodies_) {
        if(record.id==std::numeric_limits<std::uint64_t>::max())throw std::runtime_error("Body ID exhausted");
        next_id_=std::max(next_id_,record.id+1);
    }
    refresh_entities();refresh_view();
}
bool Scene::has_rotation() const noexcept {
    return std::any_of(bodies_.begin(),bodies_.end(),[](const StoredBody& b){return bool(b.rotation);});
}
bool Scene::has_rotation_over(std::size_t limit) const noexcept {
    return std::any_of(bodies_.begin(),bodies_.end(),[&](const StoredBody& b){return b.rotation && b.body.cells().size()>limit;});
}
const std::vector<Vec3>& Scene::body_occupancy(const StoredBody& b) {
    const auto* geometry=entity_geometry(b.id);if(!geometry)throw std::runtime_error("Missing body geometry");
    int axis=-1,sign=0;Vec3 pivot{};double angle=0;
    if(b.rotation) {auto p=b.rotation->pivot();axis=p.axis;sign=p.sign;pivot=p.pivot;angle=b.rotation->angle();}
    auto it=occupancy_cache_.find(b.id);
    if(it!=occupancy_cache_.end()) {
        const auto& c=it->second;
        if(c.revision==geometry->revision && c.origin==b.body.origin() && c.offset==b.body.offset_y() && c.axis==axis && c.sign==sign && c.pivot==pivot && c.angle==angle)return c.cells;
    }
    OccupancyCache c{geometry->revision,b.body.origin(),pivot,b.body.offset_y(),angle,axis,sign,occupied_cells(b)};
    return occupancy_cache_.insert_or_assign(b.id,std::move(c)).first->second.cells;
}
const Scene::EntityGeometry* Scene::entity_geometry(std::uint64_t id) const {
    auto it=entity_geometry_.find(id);return it==entity_geometry_.end()?nullptr:&it->second;
}
void Scene::refresh_entities() {
    std::unordered_map<std::uint64_t,EntityGeometry> next;
    std::unordered_set<std::uint64_t> unchanged;
    for(const auto& b:bodies_) {
        std::vector<BodyCell> cells;cells.reserve(b.body.cells().size());
        for(auto [p,v]:b.body.cells())cells.push_back({p,v});
        std::sort(cells.begin(),cells.end(),[](const BodyCell& a,const BodyCell& b) {
            if(a.position.y!=b.position.y)return a.position.y<b.position.y;
            if(a.position.z!=b.position.z)return a.position.z<b.position.z;
            return a.position.x<b.position.x;
        });
        auto old=entity_geometry_.find(b.id);
        bool equal=old!=entity_geometry_.end() && old->second.cells.size()==cells.size() &&
            std::equal(cells.begin(),cells.end(),old->second.cells.begin(),[](const BodyCell& a,const BodyCell& b){return a.position==b.position && a.material==b.material;});
        if(equal){unchanged.insert(b.id);next.emplace(b.id,std::move(old->second));}
        else {
            if(next_geometry_revision_==std::numeric_limits<std::uint64_t>::max())throw std::runtime_error("Entity geometry revision exhausted");
            next.emplace(b.id,EntityGeometry{next_geometry_revision_++,std::move(cells)});
        }
    }
    for(auto it=pending_impacts_.begin();it!=pending_impacts_.end();)
        if(!unchanged.contains(it->first))it=pending_impacts_.erase(it);else ++it;
    entity_geometry_=std::move(next);
    // Geometry edits can change loads and old IDs must not accumulate.
    next_load_check_.clear();
    for(auto it=occupancy_cache_.begin();it!=occupancy_cache_.end();)if(!entity_geometry_.contains(it->first))it=occupancy_cache_.erase(it);else ++it;
}
void Scene::refresh_view() {
    std::unordered_map<Vec3,Voxel,Vec3Hash> overlay;
    std::unordered_map<Vec3,std::vector<std::uint64_t>,Vec3Hash> occupied;
    std::unordered_map<std::uint64_t,const StoredBody*> by_id;
    for(const auto& b:bodies_)by_id.emplace(b.id,&b);
    std::unordered_map<std::uint64_t,std::unordered_set<std::uint64_t>> compatible_pairs;
    auto compatible=[&](const StoredBody& a,const StoredBody& b) {
        if(compatible_pairs[a.id].contains(b.id))return true;
        if(!a.rotation || !b.rotation || !(a.body.origin()==b.body.origin()) || a.rotation->angle()!=b.rotation->angle())return false;
        auto x=a.rotation->pivot(),y=b.rotation->pivot();
        if(x.axis!=y.axis || x.sign!=y.sign || !(x.pivot==y.pivot))return false;
        // These are fragments of the same lattice transform. Disjoint local
        // voxels cannot geometrically overlap, even if their AABBs do.
        const auto* smaller=&a.body.cells();const auto* larger=&b.body.cells();
        if(smaller->size()>larger->size())std::swap(smaller,larger);
        for(const auto& [p,v]:*smaller){(void)v;if(larger->contains(p))return false;}
        compatible_pairs[a.id].insert(b.id);return true;
    };
    auto record_occupied=[&](Vec3 q,const StoredBody& b) {
        auto& ids=occupied[q];
        for(auto id:ids)if(id!=b.id && !compatible(*by_id.at(id),b))throw std::runtime_error("Bodies overlap");
        if(std::find(ids.begin(),ids.end(),b.id)==ids.end())ids.push_back(b.id);
    };
    std::unordered_map<Vec3,Chunk,Vec3Hash> chunks;
    auto solid=[&](Vec3 p) {
        auto a=address_of(p);auto it=chunks.find(a.chunk);
        if(it==chunks.end())it=chunks.emplace(a.chunk,world_.chunk(a.chunk)).first;
        auto v=it->second[index(a.x,a.y,a.z)];
        return v!=air && v!=water;
    };
    for(const auto& b:bodies_) {
        if(b.rotation) {
            auto pivot=b.rotation->pivot();double angle=b.rotation->angle();
            for(auto q:body_occupancy(b)) {
                if(solid(q))throw std::runtime_error("Rotated body overlaps terrain");
                record_occupied(q,b);
            }
            double c=std::cos(angle),s=std::sin(angle);auto origin=b.body.origin();
            for(auto [p,v]:b.body.cells()) {
                double h=double((pivot.axis==0?p.x:p.z)-(pivot.axis==0?pivot.pivot.x:pivot.pivot.z))+.5;
                double y=double(p.y-pivot.pivot.y)+.5;
                auto hcell=static_cast<std::int64_t>(std::floor(h*c-y*s));
                auto ycell=static_cast<std::int64_t>(std::floor(h*s+y*c));
                Vec3 q=pivot.axis==0?Vec3{origin.x+pivot.pivot.x+hcell,origin.y+pivot.pivot.y+ycell,origin.z+p.z}
                                       :Vec3{origin.x+p.x,origin.y+pivot.pivot.y+ycell,origin.z+pivot.pivot.z+hcell};
                // The legacy overlay is only an approximation; rotated worlds
                // cannot be accessed by legacy clients. Duplicate centres are
                // harmless because the authoritative geometry remains separate.
                if(valid_voxel_position(q) && !solid(q))overlay.emplace(q,v);
            }
            continue;
        }
        for(auto [p,v]:b.body.cells()) {
            auto q=world_pos(b.body,p,false);
            for(int i=0;i<(b.body.offset_y()>0?2:1);++i) {
                auto cell=q;cell.y+=i;
                if(!valid_voxel_position(cell) || solid(cell))throw std::runtime_error("Body overlaps terrain or leaves world");
                record_occupied(cell,b);
            }
            auto visible=world_pos(b.body,p,true);
            if(!valid_voxel_position(visible) || !overlay.emplace(visible,v).second)throw std::runtime_error("Body view overlaps or leaves world");
        }
    }
    std::unordered_set<Vec3,Vec3Hash> occupancy;occupancy.reserve(occupied.size());for(auto [p,id]:occupied){(void)id;occupancy.insert(p);}
    world_.set_body_overlay(overlay,occupancy);
}
std::string Scene::break_blocks(Vec3 centre,int radius,bool include_bodies) {
    if(!valid_voxel_position(centre))return "ERR range\n";
    if(radius<0 || radius>5)return "ERR radius\n";
    if(include_bodies && has_rotation())return "ERR moving\n";
    std::unordered_map<Vec3,Chunk,Vec3Hash> changed,read_cache;
    auto read=[&](Vec3 p)->Voxel {
        auto a=address_of(p);auto it=changed.find(a.chunk);if(it!=changed.end())return it->second[index(a.x,a.y,a.z)];
        auto old=read_cache.find(a.chunk);if(old==read_cache.end())old=read_cache.emplace(a.chunk,world_.chunk(a.chunk)).first;
        return old->second[index(a.x,a.y,a.z)];
    };
    auto write=[&](Vec3 p,Voxel v) {
        auto a=address_of(p);auto it=changed.find(a.chunk);
        if(it==changed.end())it=changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
        it->second[index(a.x,a.y,a.z)]=v;
    };
    int removed=0;std::vector<Vec3> removed_positions;
    for(int y=-radius;y<=radius;++y)for(int z=-radius;z<=radius;++z)for(int x=-radius;x<=radius;++x) {
        if(x*x+y*y+z*z>radius*radius)continue;
        Vec3 p{centre.x+x,centre.y+y,centre.z+z};
        if(valid_voxel_position(p)){auto cur=read(p);if(cur!=air && cur!=water){write(p,air);removed_positions.push_back(p);++removed;}}
    }
    std::vector<StoredBody> next;next.reserve(bodies_.size());bool changed_bodies=false;std::uint64_t next_id=next_id_;
    std::vector<std::pair<Vec3,Voxel>> grain_cells;
    for(const auto& b:bodies_) {
        if(!include_bodies){next.push_back(b);continue;}
        std::vector<BodyCell> edits;
        for(auto [p,v]:b.body.cells()) {(void)v;if(in_brush(world_pos(b.body,p,true),centre,radius))edits.push_back({p,air});}
        if(edits.empty()){next.push_back(b);continue;}
        auto parts=b.body.edited(edits);if(!parts)return "ERR body\n";
        removed+=static_cast<int>(edits.size());changed_bodies=true;
        bool kept_parent_id=false;
        for(auto& part:*parts) {
            auto kind=classify_fragment(part,FragmentPolicy{},default_voxel_mass_grams);
            if(kind==FragmentDisposition::invalid)return "ERR body\n";
            if(physics_enabled_ && kind==FragmentDisposition::granular) {
                // This grid-based approximation snaps to the visible cell and
                // starts a fresh granular gravity step; it does not preserve
                // the old body's sub-voxel momentum.
                for(auto [p,v]:part.cells())grain_cells.emplace_back(world_pos(part,p,true),make_grain(v));
            } else {
                if(next.size()>=body_limit || (kept_parent_id && next_id==std::numeric_limits<std::uint64_t>::max()))return "ERR capacity\n";
                next.push_back({kept_parent_id?next_id++:b.id,std::move(part)});kept_parent_id=true;
            }
        }
    }
    // Validate all placements against surviving bodies and terrain before
    // publishing either the chunk edits or the replacement body snapshot.
    std::unordered_set<Vec3,Vec3Hash> body_cells;
    for(const auto& b:next)for(auto q:occupied_cells(b))body_cells.insert(q);
    for(auto [p,v]:grain_cells) {
        if(!valid_voxel_position(p) || (read(p)!=air && read(p)!=water) || body_cells.contains(p))return "ERR occupied\n";
        write(p,v);
    }
    if(next.size()>body_limit)return "ERR capacity\n";
    std::unordered_set<Vec3,Vec3Hash> extracted,examined_supported;
    if(physics_enabled_)for(auto hole:removed_positions)for(auto d:dirs) {
        // A removed block cannot have been a compressive support for a
        // component strictly below it. Hanging/tensile structures need a
        // future bond-strength solver; do not wake the supporting floor.
        if(d.y<0)continue;
        Vec3 seed{hole.x+d.x,hole.y+d.y,hole.z+d.z};
        if(!valid_voxel_position(seed) || extracted.contains(seed) || examined_supported.contains(seed) || !structural_material(read(seed)))continue;
        std::unordered_set<Vec3,Vec3Hash> examined;
        auto component=find_structure(seed,[&](Vec3 p) {
            auto v=read(p);
            if(v==sand || v==gravel || is_grain(v))return StructureCell::anchor;
            if(!structural_material(v))return StructureCell::empty;
            if(world_.is_ground_anchor(p,v))return StructureCell::anchor;
            examined.insert(p);return StructureCell::rigid;
        },VoxelBody::max_voxels);
        if(component.status!=StructureStatus::detached || component.cells.empty()) {
            examined_supported.insert(examined.begin(),examined.end());continue;
        }
        Vec3 origin=component.cells.front();std::vector<BodyCell> voxels;voxels.reserve(component.cells.size());
        for(auto p:component.cells)voxels.push_back({{p.x-origin.x,p.y-origin.y,p.z-origin.z},read(p)});
        auto body=VoxelBody::create(origin,voxels);if(!body)return "ERR body\n";
        auto disposition=classify_fragment(*body,FragmentPolicy{},default_voxel_mass_grams);
        if(disposition==FragmentDisposition::invalid)return "ERR body\n";
        if(physics_enabled_ && disposition==FragmentDisposition::granular) {
            for(auto p:component.cells){write(p,make_grain(read(p)));extracted.insert(p);}
            continue;
        }
        if(next.size()>=body_limit || next_id==std::numeric_limits<std::uint64_t>::max())return "ERR capacity\n";
        for(auto p:component.cells){write(p,air);extracted.insert(p);}
        next.push_back({next_id++,std::move(*body)});changed_bodies=true;
    }
    // Disturbed sand and gravel become active chunk grains. Further cells are
    // activated when moving grains uncover them, without flooding the whole
    // naturally generated desert with per-voxel simulation state.
    if(physics_enabled_)for(auto hole:removed_positions)for(auto d:dirs) {
        Vec3 p{hole.x+d.x,hole.y+d.y,hole.z+d.z};
        if(!valid_voxel_position(p))continue;
        auto v=read(p);if(v==sand || v==gravel)write(p,make_grain(v));
    }
    std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());for(auto& entry:changed)updates.push_back(entry);
    std::string error;
    const bool snapshot=changed_bodies || (!bodies_.empty() && !updates.empty());
    if(snapshot ? !storage_.set_scene(world_,updates,next,error) : !storage_.set_chunks(world_,updates,error))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
    if(snapshot)dirty_=false;
    if(changed_bodies){bodies_=std::move(next);next_id_=next_id;refresh_entities();refresh_view();}
    if(!updates.empty() || changed_bodies)next_topple_.clear();
    return "OK "+std::to_string(removed)+"\n";
}
std::string Scene::break_entity(std::uint64_t id,std::uint64_t revision,Vec3 local,int radius) {
    if(radius<0 || radius>5)return "ERR radius\n";
    const auto* geometry=entity_geometry(id);if(!geometry)return "ERR entity\n";
    if(geometry->revision!=revision)return "ERR stale\n";
    auto it=std::find_if(bodies_.begin(),bodies_.end(),[&](const StoredBody& b){return b.id==id;});
    if(it==bodies_.end())return "ERR entity\n";
    auto origin=it->body.origin();
    if(local.x < -coordinate_limit-origin.x || local.x >= coordinate_limit-origin.x ||
       local.z < -coordinate_limit-origin.z || local.z >= coordinate_limit-origin.z ||
       local.y < -vertical_coordinate_limit-origin.y || local.y >= vertical_coordinate_limit-origin.y)return "ERR range\n";
    std::vector<BodyCell> edits;
    for(auto [p,v]:it->body.cells()) {(void)v;if(in_brush(p,local,radius))edits.push_back({p,air});}
    if(edits.empty())return "OK 0\n";
    auto parts=it->body.edited(edits);if(!parts)return "ERR body\n";
    if(it->rotation) {
        // Keep all fragments as independent oriented bodies. They stop at the
        // current angle rather than snapping or losing voxels to chunk grains.
        std::vector<StoredBody> next;next.reserve(bodies_.size()+parts->size());
        for(const auto& b:bodies_)if(b.id!=id)next.push_back(b);
        auto next_id=next_id_;bool first=true;
        for(auto& part:*parts) {
            if(next.size()>=body_limit || (!first && next_id==std::numeric_limits<std::uint64_t>::max()))return "ERR capacity\n";
            auto motion=RotationMotion::restore(part,it->rotation->pivot(),it->rotation->angle(),true,[](Vec3){return false;},250000);
            if(!motion)return "ERR body\n";
            next.push_back({first?id:next_id++,std::move(part),std::move(motion)});first=false;
        }
        std::string error;if(!storage_.set_scene(world_,{},next,error))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
        bodies_=std::move(next);next_id_=next_id;dirty_=false;refresh_entities();refresh_view();next_topple_.clear();
        return "OK "+std::to_string(edits.size())+"\n";
    }
    std::vector<StoredBody> next;next.reserve(bodies_.size()+parts->size());
    for(const auto& b:bodies_)if(b.id!=id)next.push_back(b);
    std::uint64_t next_id=next_id_;bool kept_parent_id=false;
    std::vector<std::pair<Vec3,Voxel>> grains;
    for(auto& part:*parts) {
        auto disposition=classify_fragment(part,FragmentPolicy{},default_voxel_mass_grams);
        if(disposition==FragmentDisposition::invalid)return "ERR body\n";
        if(physics_enabled_ && disposition==FragmentDisposition::granular) {
            for(auto [p,v]:part.cells())grains.emplace_back(world_pos(part,p,true),make_grain(v));
        } else {
            if(next.size()>=body_limit || (kept_parent_id && next_id==std::numeric_limits<std::uint64_t>::max()))return "ERR capacity\n";
            next.push_back({kept_parent_id?next_id++:id,std::move(part)});kept_parent_id=true;
        }
    }
    std::unordered_set<Vec3,Vec3Hash> occupied;
    for(const auto& b:next)for(auto q:occupied_cells(b))occupied.insert(q);
    std::unordered_map<Vec3,Chunk,Vec3Hash> changed;
    for(auto [p,v]:grains) {
        if(!valid_voxel_position(p) || occupied.contains(p))return "ERR occupied\n";
        auto a=address_of(p);auto chunk=changed.find(a.chunk);
        if(chunk==changed.end())chunk=changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
        auto& dest=chunk->second[index(a.x,a.y,a.z)];if(dest!=air && dest!=water)return "ERR occupied\n";dest=v;
    }
    std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());for(auto& entry:changed)updates.push_back(entry);
    std::string error;if(!storage_.set_scene(world_,updates,next,error))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
    bodies_=std::move(next);next_id_=next_id;dirty_=false;refresh_entities();refresh_view();next_topple_.clear();
    return "OK "+std::to_string(edits.size())+"\n";
}
bool Scene::tick(double dt,const std::function<bool(Vec3)>& external_blocked,bool angular_enabled,std::size_t max_angular_voxels) {
    if(!physics_enabled_)return false;
    if(bodies_.empty() && world_.grains().empty() && world_.waters().empty())return false;
    std::unordered_map<Vec3,std::vector<std::uint64_t>,Vec3Hash> occupied;
    auto record=[&](Vec3 q,std::uint64_t id) {auto& ids=occupied[q];if(std::find(ids.begin(),ids.end(),id)==ids.end())ids.push_back(id);};
    auto add_body=[&](const StoredBody& b) {for(auto q:body_occupancy(b))record(q,b.id);};
    for(const auto& b:bodies_)add_body(b);
    bool moved=false,geometry_changed=false;
    std::unordered_map<Vec3,Chunk,Vec3Hash> collision_chunks;
    auto terrain=[&](Vec3 p) {
        auto a=address_of(p);auto it=collision_chunks.find(a.chunk);
        if(it==collision_chunks.end())it=collision_chunks.emplace(a.chunk,world_.chunk(a.chunk)).first;
        auto v=it->second[index(a.x,a.y,a.z)];
        return v!=air && v!=water;
    };
    std::vector<bool> supported;supported.reserve(bodies_.size());
    for(auto& b:bodies_) {
        auto old_origin=b.body.origin();auto old_offset=b.body.offset_y(),old_speed=b.body.velocity_y();
        auto blocked=[&](Vec3 p){auto it=occupied.find(p);return terrain(p) || external_blocked(p) || (it!=occupied.end() && std::any_of(it->second.begin(),it->second.end(),[&](auto id){return id!=b.id;}));};
        double impact_speed=0;
        supported.push_back(b.rotation?false:b.body.fall(dt,blocked,&impact_speed));
        if(!supported.back() || !(old_origin==b.body.origin()) || old_offset!=b.body.offset_y())pending_impacts_.erase(b.id);
        if(supported.back() && b.body.cells().size()>1 && impact_speed>0) {
            const auto factor=impact_load_multiplier(impact_speed);
            if(factor>1000) {auto& pending=pending_impacts_[b.id];pending=std::max(pending,factor);next_load_check_.erase(b.id);}
        }
        if(!(old_origin==b.body.origin()) || old_offset!=b.body.offset_y() || old_speed!=b.body.velocity_y()) {
            moved=true;
            // Conservative broad phase retains old and new positions until next tick.
            add_body(b);
        }
    }
    // One bounded load plan per tick, round-robin across static and impact
    // work. Queued impacts do not rotate before their structural response. A
    // successful split is durable before publishing the new scene.
    for(std::size_t i=0;i<bodies_.size();++i) {
        const auto n=(load_cursor_+i)%bodies_.size();auto& b=bodies_[n];
        auto impact=pending_impacts_.find(b.id);const bool has_impact=impact!=pending_impacts_.end();
        if(!supported[n] || b.rotation || b.body.cells().size()<2 ||
           (next_load_check_.contains(b.id) && grain_tick_<next_load_check_[b.id]))continue;
        load_cursor_=(n+1)%bodies_.size();next_load_check_[b.id]=grain_tick_+20;
        auto blocked=[&](Vec3 p){auto it=occupied.find(p);return terrain(p) || external_blocked(p) ||
            (it!=occupied.end() && std::any_of(it->second.begin(),it->second.end(),[&](auto id){return id!=b.id;}));};
        const auto factor=has_impact?impact->second:1000u;
        auto effective_mass=[factor](Voxel v){return default_voxel_mass_grams(v)*factor/1000;};
        auto plan=plan_static_load(b.body,blocked,effective_mass,default_bond_strength);
        if(plan.status==LoadStatus::split && plan.components.size()<=body_limit-(bodies_.size()-1) &&
           plan.components.size()-1<=std::numeric_limits<std::uint64_t>::max()-next_id_) {
            std::vector<StoredBody> next;next.reserve(bodies_.size()-1+plan.components.size());
            for(const auto& other:bodies_)if(other.id!=b.id)next.push_back(other);
            auto new_id=next_id_;bool first=true;
            for(const auto& part:plan.components) {
                auto body=VoxelBody::restore(b.body.origin(),part,b.body.offset_y(),b.body.velocity_y());
                if(!body)throw std::runtime_error("Invalid load fragment");
                next.push_back({first?b.id:new_id++,std::move(*body)});first=false;
            }
            std::string error;if(!storage_.set_scene(world_,{},next,error))throw std::runtime_error("Load fracture transaction failed: "+error);
            bodies_=std::move(next);next_id_=new_id;dirty_=false;refresh_entities();refresh_view();
            next_topple_.clear();next_load_check_.clear();return true;
        }
        // If capacity is exhausted, keep the impact and retry later. Invalid,
        // over-budget or still-connected plans cannot currently be applied.
        if(plan.status!=LoadStatus::split)pending_impacts_.erase(b.id);
        break;
    }
    // One bounded rotation step per tick, round-robin with backoff.
    for(std::size_t i=0;i<bodies_.size();++i) {
        const auto n=(rotation_cursor_+i)%bodies_.size();auto& b=bodies_[n];
        if(pending_impacts_.contains(b.id))continue;
        if(angular_enabled && b.body.cells().size()>max_angular_voxels)continue;
        if(b.rotation && (!angular_enabled || b.rotation->stopped() || std::abs(b.rotation->angle())>=1.57079632679489661923))continue;
        if(!b.rotation && (!supported[n] || (next_topple_.contains(b.id) && grain_tick_<next_topple_[b.id])))continue;
        rotation_cursor_=(n+1)%bodies_.size();next_topple_[b.id]=grain_tick_+20;
        auto blocked=[&](Vec3 p){auto it=occupied.find(p);return terrain(p) || external_blocked(p) || (it!=occupied.end() && std::any_of(it->second.begin(),it->second.end(),[&](auto id){return id!=b.id;}));};
        if(angular_enabled) {
            if(!b.rotation) {
                auto pivot=b.body.tipping_pivot(blocked,default_voxel_mass_grams);
                if(pivot)b.rotation=RotationMotion::begin(b.body,*pivot,blocked,250000);
            }
            if(b.rotation) {
                auto old=b.rotation->angle();auto old_stopped=b.rotation->stopped();
                auto result=b.rotation->advance(std::min(dt,.05),1.0,blocked,250000);
                if(result==RotationMotion::Step::invalid)throw std::runtime_error("Invalid rotation step");
                if((result==RotationMotion::Step::stopped || result==RotationMotion::Step::limit) && b.rotation->angle()==0) b.rotation.reset();
                else if(b.rotation && (old!=b.rotation->angle() || old_stopped!=b.rotation->stopped())){moved=true;add_body(b);}
            }
        } else if(!b.rotation && b.body.topple(blocked,default_voxel_mass_grams,250000)) {moved=true;geometry_changed=true;occupancy_cache_.erase(b.id);add_body(b);}
        break;
    }
    if(geometry_changed)refresh_entities();
    if(moved){dirty_=true;refresh_view();}
    // Bound work per tick; rotate the sorted traversal so settled cells cannot
    // starve other grains. Changes are planned on a private chunk snapshot.
    std::vector<Vec3> grains(world_.grains().begin(),world_.grains().end());
    std::sort(grains.begin(),grains.end(),[](Vec3 a,Vec3 b){if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;});
    std::unordered_map<Vec3,Chunk,Vec3Hash> changed,cache;
    auto read=[&](Vec3 p) {
        auto a=address_of(p);auto it=changed.find(a.chunk);if(it!=changed.end())return it->second[index(a.x,a.y,a.z)];
        auto old=cache.find(a.chunk);if(old==cache.end())old=cache.emplace(a.chunk,world_.chunk(a.chunk)).first;
        return old->second[index(a.x,a.y,a.z)];
    };
    auto write=[&](Vec3 p,Voxel v) {
        auto a=address_of(p);auto it=changed.find(a.chunk);if(it==changed.end())it=changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
        it->second[index(a.x,a.y,a.z)]=v;
    };
    auto free=[&](Vec3 p){auto rv=valid_voxel_position(p)?read(p):Voxel(stone);return valid_voxel_position(p) && (rv==air || rv==water) && !world_.has_body_voxel(p) && !external_blocked(p);};
    constexpr std::array<Vec3,4> lateral={Vec3{1,0,0},Vec3{0,0,1},Vec3{-1,0,0},Vec3{0,0,-1}};
    const auto count=std::min<std::size_t>(grains.size(),256);
    if(!grains.empty())grain_cursor_%=grains.size();
    for(std::size_t i=0;i<count;++i) {
        auto p=grains[(grain_cursor_+i)%grains.size()];auto value=read(p);if(!is_grain(value))continue;
        Vec3 dest{p.x,p.y-1,p.z};
        if(!free(dest)) {
            // Two same-material side neighbours provide simple cohesion.
            unsigned bonds=0;
            for(auto d:lateral) {Vec3 q{p.x+d.x,p.y,p.z+d.z};if(valid_voxel_position(q) && read(q)==value)++bonds;}
            if(bonds>=2)continue;
            bool found=false;auto start=static_cast<unsigned>((Vec3Hash{}(p)+grain_tick_)&3u);
            for(unsigned j=0;j<4;++j) {auto d=lateral[(start+j)&3u];Vec3 side{p.x+d.x,p.y,p.z+d.z};Vec3 below{side.x,side.y-1,side.z};
                if(free(side) && free(below)){dest=below;found=true;break;}}
            if(!found)continue;
        }
        write(p,air);write(dest,value);
        Vec3 above{p.x,p.y+1,p.z};
        if(valid_voxel_position(above)) {auto v=read(above);if(v==sand || v==gravel)write(above,make_grain(v));}
    }
    if(!grains.empty())grain_cursor_=(grain_cursor_+count)%grains.size();
    ++grain_tick_;
    if(!changed.empty()) {
        std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());for(auto& e:changed)updates.push_back(e);
        std::string error;
        // The full body snapshot and granular moves share the durable journal.
        if(!storage_.set_scene(world_,updates,bodies_,error))throw std::runtime_error("Granular transaction failed: "+error);
        dirty_=false;moved=true;
    }
    // Finite-volume water. Every eighth is represented in chunk data; the
    // renderer currently shows any nonzero amount as a full opaque voxel.
    if(!world_.waters().empty() && grain_tick_%4==0) {
        WaterField water_field(grain_tick_/4);
        std::unordered_map<Vec3,Chunk,Vec3Hash> water_cache;
        auto read_water=[&](Vec3 p) {
            auto a=address_of(p);auto it=water_cache.find(a.chunk);
            if(it==water_cache.end())it=water_cache.emplace(a.chunk,world_.chunk(a.chunk)).first;
            return it->second[index(a.x,a.y,a.z)];
        };
        for(auto p:world_.waters())water_field.set(p,water_amount(read_water(p)));
        auto units=water_field.units();
        bool water_moved=water_field.tick([&](Vec3 p) {
            auto v=read_water(p);
            return (v!=air && !is_water(v)) || world_.has_body_voxel(p);
        });
        if(water_moved) {
            if(water_field.units()!=units)throw std::runtime_error("Water conservation failure");
            std::unordered_map<Vec3,Chunk,Vec3Hash> updates_by_chunk;
            auto write_water=[&](Vec3 p,Voxel v) {
                auto a=address_of(p);auto it=updates_by_chunk.find(a.chunk);
                if(it==updates_by_chunk.end())it=updates_by_chunk.emplace(a.chunk,world_.chunk(a.chunk)).first;
                it->second[index(a.x,a.y,a.z)]=v;
            };
            for(auto p:world_.waters()) if(water_field.get(p)!=water_amount(read_water(p)))write_water(p,air);
            for(auto [p,amount]:water_field.cells()) if(water_amount(read_water(p))!=amount)write_water(p,make_water(amount));
            std::size_t new_chunks=0;for(const auto& [c,chunk]:updates_by_chunk){(void)chunk;if(!world_.has_chunk(c))++new_chunks;}
            // Do not partially publish a flow that exceeds the world budget.
            if(new_chunks<=world_.remaining_chunks()) {
                std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(updates_by_chunk.size());for(auto& e:updates_by_chunk)updates.push_back(e);
                std::string error;if(!storage_.set_scene(world_,updates,bodies_,error))throw std::runtime_error("Water transaction failed: "+error);
                dirty_=false;moved=true;
            }
        }
    }
    return moved;
}
bool Scene::checkpoint(std::string& error) {
    if(!dirty_)return true;
    if(!storage_.set_scene(world_,{},bodies_,error))return false;
    dirty_=false;return true;
}
}
