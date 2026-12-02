#include "voxgie/scene.hpp"
#include "voxgie/water.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
namespace voxgie {
namespace {
constexpr std::array<Vec3,6> dirs={Vec3{1,0,0},Vec3{-1,0,0},Vec3{0,1,0},Vec3{0,-1,0},Vec3{0,0,1},Vec3{0,0,-1}};
constexpr std::size_t body_limit=64;
bool tree_material(Voxel v) {return v>=oak_bark && v<=maple_leaves;}
Vec3 world_pos(const VoxelBody& b,Vec3 p,bool display) {
    auto o=b.origin();return {o.x+p.x,o.y+p.y+(display && b.offset_y()>=0.5?1:0),o.z+p.z};
}
bool in_brush(Vec3 p,Vec3 c,int r) {
    auto x=p.x-c.x,y=p.y-c.y,z=p.z-c.z;
    return x>=-r && x<=r && y>=-r && y<=r && z>=-r && z<=r && x*x+y*y+z*z<=r*r;
}
}
Scene::Scene(World& world,Storage& storage):world_(world),storage_(storage),bodies_(storage.load_bodies()) {
    if(bodies_.size()>body_limit)throw std::runtime_error("Too many active bodies for this prototype");
    for(const auto& record:bodies_) {
        if(record.id==std::numeric_limits<std::uint64_t>::max())throw std::runtime_error("Body ID exhausted");
        next_id_=std::max(next_id_,record.id+1);
    }
    refresh_entities();refresh_view();
}
const Scene::EntityGeometry* Scene::entity_geometry(std::uint64_t id) const {
    auto it=entity_geometry_.find(id);return it==entity_geometry_.end()?nullptr:&it->second;
}
void Scene::refresh_entities() {
    std::unordered_map<std::uint64_t,EntityGeometry> next;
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
        if(equal)next.emplace(b.id,std::move(old->second));
        else {
            if(next_geometry_revision_==std::numeric_limits<std::uint64_t>::max())throw std::runtime_error("Entity geometry revision exhausted");
            next.emplace(b.id,EntityGeometry{next_geometry_revision_++,std::move(cells)});
        }
    }
    entity_geometry_=std::move(next);
}
void Scene::refresh_view() {
    std::unordered_map<Vec3,Voxel,Vec3Hash> overlay;
    std::unordered_map<Vec3,std::uint64_t,Vec3Hash> occupied;
    std::unordered_map<Vec3,Chunk,Vec3Hash> chunks;
    auto solid=[&](Vec3 p) {
        auto a=address_of(p);auto it=chunks.find(a.chunk);
        if(it==chunks.end())it=chunks.emplace(a.chunk,world_.chunk(a.chunk)).first;
        return it->second[index(a.x,a.y,a.z)]!=air;
    };
    for(const auto& b:bodies_)for(auto [p,v]:b.body.cells()) {
        auto q=world_pos(b.body,p,false);
        for(int i=0;i<(b.body.offset_y()>0?2:1);++i) {
            auto cell=q;cell.y+=i;
            if(!valid_voxel_position(cell) || solid(cell))throw std::runtime_error("Body overlaps terrain or leaves world");
            auto [it,inserted]=occupied.emplace(cell,b.id);
            if(!inserted && it->second!=b.id)throw std::runtime_error("Bodies overlap");
        }
        auto visible=world_pos(b.body,p,true);
        if(!valid_voxel_position(visible) || !overlay.emplace(visible,v).second)throw std::runtime_error("Body view overlaps or leaves world");
    }
    std::unordered_set<Vec3,Vec3Hash> occupancy;occupancy.reserve(occupied.size());for(auto [p,id]:occupied){(void)id;occupancy.insert(p);}
    world_.set_body_overlay(overlay,occupancy);
}
std::string Scene::break_blocks(Vec3 centre,int radius,bool include_bodies) {
    if(!valid_voxel_position(centre))return "ERR range\n";
    if(radius<0 || radius>5)return "ERR radius\n";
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
        if(valid_voxel_position(p) && read(p)!=air){write(p,air);removed_positions.push_back(p);++removed;}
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
            if(kind==FragmentDisposition::granular) {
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
    for(const auto& b:next)for(auto [p,v]:b.body.cells()) {
        (void)v;auto q=world_pos(b.body,p,false);body_cells.insert(q);
        if(b.body.offset_y()>0){++q.y;body_cells.insert(q);}
    }
    for(auto [p,v]:grain_cells) {
        if(!valid_voxel_position(p) || read(p)!=air || body_cells.contains(p))return "ERR occupied\n";
        write(p,v);
    }
    if(next.size()>body_limit)return "ERR capacity\n";
    std::unordered_set<Vec3,Vec3Hash> extracted;
    for(auto hole:removed_positions)for(auto d:dirs) {
        Vec3 seed{hole.x+d.x,hole.y+d.y,hole.z+d.z};
        if(!valid_voxel_position(seed) || extracted.contains(seed) || !tree_material(read(seed)))continue;
        auto component=find_structure(seed,[&](Vec3 p) {
            auto v=read(p);return v==air?StructureCell::empty:tree_material(v)?StructureCell::rigid:StructureCell::anchor;
        },VoxelBody::max_voxels);
        if(component.status!=StructureStatus::detached || component.cells.empty())continue;
        Vec3 origin=component.cells.front();std::vector<BodyCell> voxels;voxels.reserve(component.cells.size());
        for(auto p:component.cells)voxels.push_back({{p.x-origin.x,p.y-origin.y,p.z-origin.z},read(p)});
        auto body=VoxelBody::create(origin,voxels);if(!body)return "ERR body\n";
        auto disposition=classify_fragment(*body,FragmentPolicy{},default_voxel_mass_grams);
        if(disposition==FragmentDisposition::invalid)return "ERR body\n";
        if(disposition==FragmentDisposition::granular) {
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
    for(auto hole:removed_positions)for(auto d:dirs) {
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
    std::vector<StoredBody> next;next.reserve(bodies_.size()+parts->size());
    for(const auto& b:bodies_)if(b.id!=id)next.push_back(b);
    std::uint64_t next_id=next_id_;bool kept_parent_id=false;
    std::vector<std::pair<Vec3,Voxel>> grains;
    for(auto& part:*parts) {
        auto disposition=classify_fragment(part,FragmentPolicy{},default_voxel_mass_grams);
        if(disposition==FragmentDisposition::invalid)return "ERR body\n";
        if(disposition==FragmentDisposition::granular) {
            for(auto [p,v]:part.cells())grains.emplace_back(world_pos(part,p,true),make_grain(v));
        } else {
            if(next.size()>=body_limit || (kept_parent_id && next_id==std::numeric_limits<std::uint64_t>::max()))return "ERR capacity\n";
            next.push_back({kept_parent_id?next_id++:id,std::move(part)});kept_parent_id=true;
        }
    }
    std::unordered_set<Vec3,Vec3Hash> occupied;
    for(const auto& b:next)for(auto [p,v]:b.body.cells()) {
        (void)v;auto q=world_pos(b.body,p,false);occupied.insert(q);
        if(b.body.offset_y()>0){++q.y;occupied.insert(q);}
    }
    std::unordered_map<Vec3,Chunk,Vec3Hash> changed;
    for(auto [p,v]:grains) {
        if(!valid_voxel_position(p) || occupied.contains(p))return "ERR occupied\n";
        auto a=address_of(p);auto chunk=changed.find(a.chunk);
        if(chunk==changed.end())chunk=changed.emplace(a.chunk,world_.chunk(a.chunk)).first;
        auto& dest=chunk->second[index(a.x,a.y,a.z)];if(dest!=air)return "ERR occupied\n";dest=v;
    }
    std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());for(auto& entry:changed)updates.push_back(entry);
    std::string error;if(!storage_.set_scene(world_,updates,next,error))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
    bodies_=std::move(next);next_id_=next_id;dirty_=false;refresh_entities();refresh_view();next_topple_.clear();
    return "OK "+std::to_string(edits.size())+"\n";
}
bool Scene::tick(double dt,const std::function<bool(Vec3)>& external_blocked) {
    if(bodies_.empty() && world_.grains().empty() && world_.waters().empty())return false;
    std::unordered_map<Vec3,std::uint64_t,Vec3Hash> occupied;
    auto add_body=[&](const StoredBody& b) {for(auto [p,v]:b.body.cells()){(void)v;auto q=world_pos(b.body,p,false);occupied[q]=b.id;if(b.body.offset_y()>0){++q.y;occupied[q]=b.id;}}};
    for(const auto& b:bodies_)add_body(b);
    bool moved=false,geometry_changed=false;
    std::unordered_map<Vec3,Chunk,Vec3Hash> collision_chunks;
    auto terrain=[&](Vec3 p) {
        auto a=address_of(p);auto it=collision_chunks.find(a.chunk);
        if(it==collision_chunks.end())it=collision_chunks.emplace(a.chunk,world_.chunk(a.chunk)).first;
        return it->second[index(a.x,a.y,a.z)]!=air;
    };
    std::vector<bool> supported;supported.reserve(bodies_.size());
    for(auto& b:bodies_) {
        auto old_origin=b.body.origin();auto old_offset=b.body.offset_y(),old_speed=b.body.velocity_y();
        auto blocked=[&](Vec3 p){auto it=occupied.find(p);return terrain(p) || external_blocked(p) || (it!=occupied.end() && it->second!=b.id);};
        supported.push_back(b.body.fall(dt,blocked));
        if(!(old_origin==b.body.origin()) || old_offset!=b.body.offset_y() || old_speed!=b.body.velocity_y())moved=true;
        // Conservative broad phase retains old and new positions until next tick.
        add_body(b);
    }
    // One bounded sweep per tick, round-robin with backoff for failed attempts.
    for(std::size_t i=0;i<bodies_.size();++i) {
        const auto n=(rotation_cursor_+i)%bodies_.size();auto& b=bodies_[n];
        if(!supported[n] || (next_topple_.contains(b.id) && grain_tick_<next_topple_[b.id]))continue;
        rotation_cursor_=(n+1)%bodies_.size();next_topple_[b.id]=grain_tick_+20;
        auto blocked=[&](Vec3 p){auto it=occupied.find(p);return terrain(p) || external_blocked(p) || (it!=occupied.end() && it->second!=b.id);};
        if(b.body.topple(blocked,default_voxel_mass_grams,250000)){moved=true;geometry_changed=true;add_body(b);}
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
    auto free=[&](Vec3 p){return valid_voxel_position(p) && read(p)==air && !world_.has_body_voxel(p) && !external_blocked(p);};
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
