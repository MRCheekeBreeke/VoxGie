#include "voxgie/scene.hpp"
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
    refresh_view();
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
std::string Scene::break_blocks(Vec3 centre,int radius) {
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
    for(const auto& b:bodies_) {
        std::vector<BodyCell> edits;
        for(auto [p,v]:b.body.cells()) {(void)v;if(in_brush(world_pos(b.body,p,true),centre,radius))edits.push_back({p,air});}
        if(edits.empty()){next.push_back(b);continue;}
        auto parts=b.body.edited(edits);if(!parts)return "ERR body\n";
        // Small fragments need a durable chunk granular layer, which is not yet
        // integrated. Defer this edit rather than lose material or create dust bodies.
        for(const auto& part:*parts) if(classify_fragment(part,FragmentPolicy{},default_voxel_mass_grams)==FragmentDisposition::granular)return "ERR fragment_pending\n";
        if(next.size()+parts->size()>body_limit || parts->size()>std::numeric_limits<std::uint64_t>::max()-next_id)return "ERR capacity\n";
        removed+=static_cast<int>(edits.size());changed_bodies=true;
        for(std::size_t n=0;n<parts->size();++n)next.push_back({n==0?b.id:next_id++,std::move((*parts)[n])});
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
        if(classify_fragment(*body,FragmentPolicy{},default_voxel_mass_grams)==FragmentDisposition::granular)continue;
        if(next.size()>=body_limit || next_id==std::numeric_limits<std::uint64_t>::max())return "ERR capacity\n";
        for(auto p:component.cells){write(p,air);extracted.insert(p);}
        next.push_back({next_id++,std::move(*body)});changed_bodies=true;
    }
    std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());for(auto& entry:changed)updates.push_back(entry);
    std::string error;
    if(changed_bodies ? !storage_.set_scene(world_,updates,next,error) : !storage_.set_chunks(world_,updates,error))return "ERR "+(error.empty()?std::string("storage"):error)+"\n";
    if(changed_bodies){bodies_=std::move(next);next_id_=next_id;dirty_=false;refresh_view();}
    return "OK "+std::to_string(removed)+"\n";
}
bool Scene::tick(double dt,const std::function<bool(Vec3)>& external_blocked) {
    if(bodies_.empty())return false;
    std::unordered_map<Vec3,std::uint64_t,Vec3Hash> occupied;
    auto add_body=[&](const StoredBody& b) {for(auto [p,v]:b.body.cells()){(void)v;auto q=world_pos(b.body,p,false);occupied[q]=b.id;if(b.body.offset_y()>0){++q.y;occupied[q]=b.id;}}};
    for(const auto& b:bodies_)add_body(b);
    bool moved=false;
    for(auto& b:bodies_) {
        auto old_origin=b.body.origin();auto old_offset=b.body.offset_y(),old_speed=b.body.velocity_y();
        b.body.fall(dt,[&](Vec3 p){auto it=occupied.find(p);return world_.get(p)!=air || external_blocked(p) || (it!=occupied.end() && it->second!=b.id);});
        if(!(old_origin==b.body.origin()) || old_offset!=b.body.offset_y() || old_speed!=b.body.velocity_y())moved=true;
        // This conservative broad phase uses the old positions until next tick;
        // it may delay another body but must not let it pass through this one.
        add_body(b);
    }
    if(moved){dirty_=true;refresh_view();}return moved;
}
bool Scene::checkpoint(std::string& error) {
    if(!dirty_)return true;
    if(!storage_.set_scene(world_,{},bodies_,error))return false;
    dirty_=false;return true;
}
}
