#include "voxgie/scene.hpp"
#include "voxgie/protocol.hpp"
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#define CHECK(x) do{if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);}}while(0)
using namespace voxgie;
namespace fs=std::filesystem;
int main() {
    auto dir=fs::temp_directory_path()/("voxgie-scene-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(dir);
    {
        World w;Storage s(dir);s.load(w);std::string error;
        CHECK(s.set(w,{15,190,0},stone,error));
        for(int y=191;y<=208;++y)CHECK(s.set(w,{15,y,0},oak_wood,error));
        Scene scene(w,s);CHECK(scene.break_blocks({15,191,0},0)=="OK 1\n");
        CHECK(scene.bodies().size()==1 && scene.bodies()[0].body.cells().size()==17);
        CHECK(w.get({15,192,0})==air && w.view_get({15,192,0})==oak_wood);
        CHECK(handle_request(w,"SET 15 192 0 3",&s)=="ERR occupied\n");
        auto seq=w.sequence();
        for(int i=0;i<100;++i)scene.tick(.05,[](Vec3){return false;});
        CHECK(scene.bodies()[0].body.origin().y==191 && scene.bodies()[0].body.velocity_y()==0);
        CHECK(w.view_get({15,191,0})==oak_wood && w.get({15,191,0})==air);
        CHECK(w.sequence()>seq);CHECK(scene.checkpoint(error));
        // The cut produces two multi-voxel bodies, without duplicating material.
        CHECK(scene.break_blocks({15,199,0},0)=="OK 1\n");CHECK(scene.bodies().size()==2);
        CHECK(scene.bodies()[0].body.cells().size()+scene.bodies()[1].body.cells().size()==16);
        CHECK(w.view_get({15,199,0})==air);
        for(int i=0;i<80;++i)scene.tick(.05,[](Vec3){return false;});
        CHECK(scene.checkpoint(error));
    }
    {
        World w;Storage s(dir);s.load(w);Scene scene(w,s);CHECK(scene.bodies().size()==2);
        std::size_t count=0;for(const auto& b:scene.bodies())count+=b.body.cells().size();CHECK(count==16);
        CHECK(w.get({15,191,0})==air && w.view_get({15,191,0})==oak_wood);
    }
    // Overlapping fall paths remain disjoint, and an external player-sized
    // obstacle stops bodies before their cells enter it.
    auto collision=dir/"collision";fs::create_directories(collision);
    {
        World w;Storage s(collision);s.load(w);std::string error;
        CHECK(s.set(w,{50,190,0},stone,error));
        auto lower=VoxelBody::create({50,196,0},{{{0,0,0},oak_wood},{{0,1,0},oak_wood},{{0,2,0},oak_wood},{{0,3,0},oak_wood},{{0,4,0},oak_wood}});
        auto upper=VoxelBody::create({50,215,0},{{{0,0,0},oak_wood},{{0,1,0},oak_wood},{{0,2,0},oak_wood},{{0,3,0},oak_wood},{{0,4,0},oak_wood}});
        CHECK(lower && upper);CHECK(s.set_scene(w,{},{{1,*lower},{2,*upper}},error));Scene scene(w,s);
        for(int i=0;i<150;++i)scene.tick(.05,[](Vec3 p){return p.x==50 && p.z==0 && p.y==193;});
        CHECK(scene.bodies()[0].body.origin().y==194);
        CHECK(scene.bodies()[1].body.origin().y>=199);
        CHECK(scene.bodies()[0].body.cells().size()+scene.bodies()[1].body.cells().size()==10);
        // An unsupported tiny split is rejected atomically rather than silently
        // losing material while the durable granular layer does not exist.
        auto before=w.sequence();CHECK(scene.break_blocks({50,196,0},0)=="ERR fragment_pending\n");
        CHECK(w.sequence()==before && w.view_get({50,196,0})==oak_wood);
        CHECK(scene.bodies().size()==2 && scene.bodies()[0].body.cells().size()==5);
        CHECK(scene.checkpoint(error));
    }
    {World w;Storage s(collision);s.load(w);Scene scene(w,s);CHECK(scene.bodies().size()==2);}
    // Exercise an actual generated voxel tree, not only an artificial column.
    auto natural=dir/"natural";fs::create_directories(natural);
    {
        World w;Storage s(natural);s.load(w);Scene scene(w,s);
        auto tree=generate_biome_tree(-6,-6);CHECK(!tree.blocks.empty());
        Vec3 base{};bool have=false;
        for(const auto& [p,v]:tree.blocks)if(v!=oak_leaves && v!=spruce_leaves && v!=pine_leaves && v!=birch_leaves && v!=maple_leaves)
            if(!have || p.y<base.y){base=p;have=true;}
        CHECK(have);base.y+=3;
        auto response=scene.break_blocks(base,5);CHECK(response.starts_with("OK ") && scene.has_bodies());
        auto mass=scene.bodies()[0].body.cells().size();CHECK(mass>8);
        for(int i=0;i<40;++i)scene.tick(.05,[](Vec3){return false;});
        CHECK(scene.bodies()[0].body.cells().size()==mass);std::string error;CHECK(scene.checkpoint(error));
    }
    {World w;Storage s(natural);s.load(w);Scene scene(w,s);CHECK(scene.has_bodies());}
    fs::remove_all(dir);std::cout<<"Authoritative tree extraction, falling, splitting, view and restart verified\n";
}
