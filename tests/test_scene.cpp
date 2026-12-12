#include "voxgie/scene.hpp"
#include "voxgie/rotation_motion.hpp"
#include "voxgie/structural_load.hpp"
#include "voxgie/protocol.hpp"
#include <chrono>
#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <limits>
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
    // Two pillars support one tall top. Damage the cross-chunk face while it
    // is still connected through the second pillar, restart, then cut that
    // pillar. Only the previously damaged case may detach the top.
    for(bool damage:{false,true}) {
        auto path=dir/(damage?"cracked-pillar":"intact-pillar");fs::create_directories(path);
        {std::ofstream metadata(path/"generator.txt");metadata<<"flat-8\n";}
        auto bond=*make_voxel_bond({15,10,0},{16,10,0});
        {
            World w;Storage store(path);store.load(w);std::string error;
            for(int y=1;y<=10;++y)CHECK(store.set(w,{15,y,0},oak_wood,error));
            for(int y=1;y<=21;++y)CHECK(store.set(w,{16,y,0},oak_wood,error));
            if(damage)CHECK(store.set_chunks(w,{},error,{bond}));
        }
        {
            World w;Storage store(path);store.load(w);std::string error;
            CHECK(store.bond_broken(bond)==damage);
            Scene scene(w,store);CHECK(scene.break_blocks({16,9,0},0)=="OK 1\n");
            if(damage) {
                CHECK(scene.bodies().size()==1 && scene.bodies()[0].body.cells().size()==12);
                CHECK(w.get({16,10,0})==air && w.get({15,10,0})==oak_wood);
                CHECK(!store.bond_broken(bond)); // endpoint moved into a body
            } else {
                CHECK(scene.bodies().empty() && w.get({16,10,0})==oak_wood);
            }
        }
        {World w;Storage store(path);store.load(w);Scene scene(w,store);
         CHECK((scene.bodies().size()==1)==damage);}
    }
    // A crack inside a still-connected terrain loop follows it into a moving
    // body, survives restart and a later 6-DOF edit away from that face.
    auto carried=dir/"carried-body-damage";fs::create_directories(carried);
    {std::ofstream meta(carried/"generator.txt");meta<<"flat-8\n";}
    const auto terrain_crack=*make_voxel_bond({40,15,0},{41,15,0});
    {
        World w;Storage store(carried);store.load(w);std::string error;
        CHECK(store.set(w,{40,9,0},stone,error));
        for(int y=10;y<=20;++y)for(int x=40;x<=41;++x)CHECK(store.set(w,{x,y,0},oak_wood,error));
        CHECK(store.set_chunks(w,{},error,{terrain_crack}));
        Scene scene(w,store);CHECK(scene.break_blocks({40,10,0},0)=="OK 1\n");
        CHECK(scene.bodies().size()==1);
        const auto& body=scene.bodies()[0].body;auto origin=body.origin();
        const auto local=*make_body_bond({40-origin.x,15-origin.y,-origin.z},{41-origin.x,15-origin.y,-origin.z});
        CHECK(body.broken_bonds().contains(local) && !store.bond_broken(terrain_crack));
        CHECK(scene.checkpoint(error));
    }
    {
        World w;Storage store(carried);store.load(w);Scene scene(w,store);
        CHECK(scene.bodies().size()==1 && scene.bodies()[0].body.broken_bonds().size()==1);
        scene.set_rigid6d_mode(true);
        const auto id=scene.bodies()[0].id;const auto origin=scene.bodies()[0].body.origin();
        const auto local=*make_body_bond({40-origin.x,15-origin.y,-origin.z},{41-origin.x,15-origin.y,-origin.z});
        CHECK(scene.bodies()[0].body.broken_bonds().contains(local));
        const auto revision=scene.entity_geometry(id)->revision;
        CHECK(scene.break_entity(id,revision,{40-origin.x,12-origin.y,-origin.z},0)=="OK 1\n");
        CHECK(std::any_of(scene.bodies().begin(),scene.bodies().end(),[&](const StoredBody& b){return b.body.broken_bonds().contains(local);}));
        std::string error;CHECK(scene.checkpoint(error));
    }
    {World w;Storage store(carried);store.load(w);Scene scene(w,store);
     CHECK(std::any_of(scene.bodies().begin(),scene.bodies().end(),[](const StoredBody& b){return !b.body.broken_bonds().empty();}));}
    // Release scene: edits do not activate simulation, and old moving bodies,
    // active grains and partial water from earlier worlds stay in place.
    auto frozen=dir/"frozen";fs::create_directories(frozen);
    {
        World w;Storage s(frozen);s.load(w);std::string error;
        auto old=VoxelBody::restore({1000,250,0},{{{0,0,0},oak_wood},{{0,1,0},oak_wood},{{0,2,0},oak_wood}},.5,-20);CHECK(old);
        auto a=address_of({1010,250,0});auto chunk=w.chunk(a.chunk);chunk[index(a.x,a.y,a.z)]=make_grain(sand);chunk[index(a.x+1,a.y,a.z)]=make_water(3);
        CHECK(s.set_scene(w,{{a.chunk,chunk}},{{1,*old}},error));
        CHECK(s.set(w,{1020,250,0},oak_wood,error) && s.set(w,{1020,251,0},oak_wood,error));
        Scene scene(w,s,false);CHECK(scene.break_blocks({1020,250,0},0)=="OK 1\n");
        for(int i=0;i<50;++i)CHECK(!scene.tick(.05,[](Vec3){return false;},true));
        CHECK(scene.bodies().size()==1 && scene.bodies()[0].body.offset_y()==.5 && scene.bodies()[0].body.velocity_y()==-20);
        CHECK(w.get({1010,250,0})==make_grain(sand) && w.get({1011,250,0})==make_water(3));
        CHECK(w.get({1020,251,0})==oak_wood && scene.break_entity(1,scene.entity_geometry(1)->revision,{0,1,0},0)=="OK 1\n");
        CHECK(scene.bodies().size()==2 && w.grains().size()==1 && w.waters().size()==1);
    }
    {World w;Storage s(frozen);s.load(w);Scene scene(w,s,false);CHECK(scene.bodies().size()==2 && w.grains().size()==1 && w.waters().size()==1);}
    // Mixed, non-tree structural materials detach together after support is
    // removed. Their original material IDs stay in the entity across restart.
    auto structures=dir/"structures";fs::create_directories(structures);
    {
        World w;Storage s(structures);s.load(w);std::string error;
        CHECK(s.set(w,{160,199,0},stone,error));
        for(int y=200;y<=212;++y)CHECK(s.set(w,{160,y,0},y%3==0?Voxel(red_lamp):y%3==1?Voxel(stone):Voxel(dirt),error));
        Scene scene(w,s);CHECK(scene.break_blocks({160,200,0},0)=="OK 1\n");
        CHECK(scene.bodies().size()==1 && scene.bodies()[0].body.cells().size()==12);
        for(int y=201;y<=212;++y)CHECK(w.get({160,y,0})==air && w.view_get({160,y,0})==(y%3==0?Voxel(red_lamp):y%3==1?Voxel(stone):Voxel(dirt)));
        for(int i=0;i<30;++i)scene.tick(.05,[](Vec3){return false;},true);
        CHECK(scene.bodies()[0].body.origin().y==200 && !scene.has_rotation());
        CHECK(scene.checkpoint(error));
    }
    {World w;Storage s(structures);s.load(w);Scene scene(w,s);CHECK(scene.bodies().size()==1 && scene.bodies()[0].body.cells().size()==12);}
    // Supported bodies do not receive a material-specific, random torque.
    // An overhanging beam must rotate so its unsupported end goes down,
    // independent of horizontal direction and material.
    for(int axis:{0,2})for(int sign:{-1,1})for(Voxel material:{Voxel(oak_wood),Voxel(stone)}) {
        auto path=dir/("edge-"+std::to_string(axis)+"-"+std::to_string(sign)+"-"+std::to_string(material));fs::create_directories(path);
        World w;Storage s(path);s.load(w);std::string error;Vec3 origin{600,200,600};
        CHECK(s.set(w,{600,199,600},stone,error));std::vector<BodyCell> cells;
        for(int h=0;h<=10;++h)cells.push_back({axis==0?Vec3{sign*h,0,0}:Vec3{0,0,sign*h},material});
        auto body=VoxelBody::create(origin,cells);CHECK(body && s.set_scene(w,{},{{1,*body}},error));Scene scene(w,s);
        CHECK(scene.tick(.05,[](Vec3){return false;},true));CHECK(scene.has_rotation());
        auto& motion=*scene.bodies()[0].rotation;auto pivot=motion.pivot();CHECK(pivot.axis==axis && pivot.sign==sign);
        auto edge=axis==0?pivot.pivot.x:pivot.pivot.z;double h=sign*10+.5;
        double rotated_y=pivot.pivot.y+(h-edge)*std::sin(motion.angle())+(.5-pivot.pivot.y)*std::cos(motion.angle());
        CHECK(rotated_y<.5);
    }
    for(Voxel material:{Voxel(oak_wood),Voxel(stone)}) {
        auto path=dir/("balanced-"+std::to_string(material));fs::create_directories(path);
        World w;Storage s(path);s.load(w);std::string error;CHECK(s.set(w,{610,199,610},stone,error));
        std::vector<BodyCell> cells;for(int y=0;y<15;++y)cells.push_back({{0,y,0},material});
        auto body=VoxelBody::create({610,200,610},cells);CHECK(body && s.set_scene(w,{},{{1,*body}},error));Scene scene(w,s);
        for(int i=0;i<60;++i)scene.tick(.05,[](Vec3){return false;},true);
        CHECK(!scene.has_rotation() && scene.bodies()[0].body.origin().y==200);
    }
    // General load failure: a weak lamp bond carries a cantilevered stone
    // column. It splits without deleting or changing any voxel, revisions
    // invalidate stale edits, and the detached stone continues falling.
    auto loaded=dir/"loaded";fs::create_directories(loaded);
    {
        World w;Storage s(loaded);s.load(w);std::string error;
        CHECK(s.set(w,{700,199,0},stone,error));std::vector<BodyCell> cells={{{0,0,0},red_lamp}};
        for(int y=0;y<30;++y)cells.push_back({{1,y,0},stone});
        auto body=VoxelBody::create({700,200,0},cells);CHECK(body && s.set_scene(w,{},{{1,*body}},error));
        Scene scene(w,s);auto old_rev=scene.entity_geometry(1)->revision;
        CHECK(scene.tick(.05,[](Vec3){return false;},true));CHECK(scene.bodies().size()==2);
        CHECK(scene.break_entity(1,old_rev,{0,0,0},0)=="ERR stale\n");
        std::size_t stone_count=0,lamp_count=0;std::uint64_t falling_id=0;
        for(const auto& b:scene.bodies())for(auto [p,v]:b.body.cells()) {(void)p;stone_count+=v==stone;lamp_count+=v==red_lamp;if(v==stone)falling_id=b.id;}
        CHECK(stone_count==30 && lamp_count==1 && falling_id!=0);
        CHECK(w.get({701,200,0})==air && w.view_get({701,200,0})==stone);
        CHECK(scene.tick(.05,[](Vec3){return false;},true));
        for(const auto& b:scene.bodies())if(b.id==falling_id)CHECK(b.body.offset_y()>0 && b.body.offset_y()<1);
        CHECK(scene.checkpoint(error));
    }
    {World w;Storage s(loaded);s.load(w);Scene scene(w,s);CHECK(scene.bodies().size()==2);
        std::size_t count=0;for(const auto& b:scene.bodies())count+=b.body.cells().size();CHECK(count==31);}
    // Three simultaneous landings compete for one solver slot. Each impact
    // must survive the queue and split the brittle joint; a resting copy of
    // the same object remains intact under static load.
    auto impacts=dir/"impacts";fs::create_directories(impacts);
    {
        World w;Storage s(impacts);s.load(w);std::string error;
        std::vector<StoredBody> bodies;std::vector<BodyCell> cells={{{0,0,0},red_lamp},{{0,1,0},stone}};
        for(int i=0;i<4;++i) {
            CHECK(s.set(w,{900+3*i,199,0},stone,error));
            auto body=VoxelBody::create({900+3*i,i==3?200:250,0},cells);CHECK(body);
            bodies.push_back({std::uint64_t(i+1),*body});
        }
        CHECK(s.set_scene(w,{},bodies,error));Scene scene(w,s);
        auto resting_revision=scene.entity_geometry(4)->revision;
        for(int i=0;i<100;++i)scene.tick(.05,[](Vec3){return false;},true);
        CHECK(scene.bodies().size()==7 && scene.entity_geometry(4)->revision==resting_revision);
        std::size_t lamps=0,stones=0;
        for(const auto& b:scene.bodies())for(auto [p,v]:b.body.cells()){(void)p;lamps+=v==red_lamp;stones+=v==stone;}
        CHECK(lamps==4 && stones==4);CHECK(scene.checkpoint(error));
    }
    {World w;Storage s(impacts);s.load(w);Scene scene(w,s);CHECK(scene.bodies().size()==7);
        std::size_t cells=0;for(const auto& b:scene.bodies())cells+=b.body.cells().size();CHECK(cells==8);}
    // An aligned body may land on another body, not just terrain.
    auto body_impact=dir/"body-impact";fs::create_directories(body_impact);
    {
        World w;Storage s(body_impact);s.load(w);std::string error;CHECK(s.set(w,{930,199,0},stone,error));
        auto lower=VoxelBody::create({930,200,0},{{{0,0,0},stone}});
        auto upper=VoxelBody::create({930,251,0},{{{0,0,0},red_lamp},{{0,1,0},stone}});
        CHECK(lower && upper && s.set_scene(w,{},{{1,*lower},{2,*upper}},error));Scene scene(w,s);
        for(int i=0;i<100;++i)scene.tick(.05,[](Vec3){return false;},true);
        CHECK(scene.bodies().size()==3);std::size_t total=0;for(const auto& b:scene.bodies())total+=b.body.cells().size();CHECK(total==3);
    }
    // A load failure in one face of a loop is committed even though an
    // alternate path still holds the body together. On restart the load solver
    // sees the same crack rather than silently healing it.
    auto local_load=dir/"body-connected-damage";fs::create_directories(local_load);
    {
        World w;Storage s(local_load);s.load(w);std::string error;
        CHECK(s.set(w,{700,199,0},stone,error));
        std::vector<BodyCell> cells={{{0,0,0},stone},{{1,0,0},red_lamp},{{0,1,0},stone}};
        for(int y=1;y<=42;++y)cells.push_back({{1,y,0},stone});
        auto body=VoxelBody::create({700,200,0},cells);CHECK(body);
        auto floor=[](Vec3 p){return p==Vec3{700,199,0};};
        auto plan=plan_static_load(*body,floor,default_voxel_mass_grams,default_bond_strength);
        CHECK(plan.status==LoadStatus::connected_failure && !plan.failed_bonds.empty());
        CHECK(s.set_scene(w,{},{{1,*body}},error));
        Scene scene(w,s);scene.tick(.05,[](Vec3){return false;},true);
        CHECK(scene.bodies().size()==1 && !scene.bodies()[0].body.broken_bonds().empty());
        CHECK(scene.checkpoint(error));
    }
    {World w;Storage s(local_load);s.load(w);Scene scene(w,s);
     CHECK(scene.bodies().size()==1 && !scene.bodies()[0].body.broken_bonds().empty());}
    // A landing fracture uses the same atomic journal as static fracture.
    auto impact_recovery=dir/"impact-recovery";fs::create_directories(impact_recovery);
    {
        World w;Storage s(impact_recovery);s.load(w);std::string error;CHECK(s.set(w,{940,199,0},stone,error));
        auto body=VoxelBody::create({940,250,0},{{{0,0,0},red_lamp},{{0,1,0},stone}});
        CHECK(body && s.set_scene(w,{},{{1,*body}},error));Scene scene(w,s);
        fs::remove(impact_recovery/"bodies.vgo");fs::create_directory(impact_recovery/"bodies.vgo");
        bool failed=false;try{for(int i=0;i<100;++i)scene.tick(.05,[](Vec3){return false;},true);}catch(const std::exception&){failed=true;}
        CHECK(failed && s.poisoned() && fs::exists(impact_recovery/".transaction.vgj"));
    }
    fs::remove(impact_recovery/"bodies.vgo");
    {World w;Storage s(impact_recovery);s.load(w);Scene scene(w,s);CHECK(scene.bodies().size()==2);
        std::size_t total=0;for(const auto& b:scene.bodies())total+=b.body.cells().size();CHECK(total==2);}
    // Uncapped >64 piece fracture splits cleanly into all 71 components without dropping any material.
    auto load_capacity=dir/"load-capacity";fs::create_directories(load_capacity);
    {
        World w;Storage s(load_capacity);s.load(w);std::string error;std::vector<BodyCell> cells;
        for(int x=0;x<20;++x)for(int z=0;z<14;++z)cells.push_back({{x,0,z},red_lamp});
        for(int x=0;x<20;x+=2)for(int z=0;z<14;z+=2)for(int y=1;y<=50;++y)cells.push_back({{x,y,z},stone});
        auto body=VoxelBody::create({800,200,0},cells);CHECK(body && s.set_scene(w,{},{{1,*body}},error));Scene scene(w,s);
        auto floor=[](Vec3 p){return p.y==199 && p.x>=800 && p.x<820 && p.z>=0 && p.z<14;};
        auto overloaded=plan_static_load(*body,floor,default_voxel_mass_grams,default_bond_strength);
        CHECK(overloaded.status==LoadStatus::split && overloaded.components.size()==71);
        scene.tick(.05,floor,true);
        CHECK(scene.bodies().size()==71 && !s.poisoned());
        std::size_t split_cells=0;
        for(const auto& sb:scene.bodies())split_cells+=sb.body.cells().size();
        CHECK(split_cells==body->cells().size());
    }
    // A failed publication after the load fracture journal must recover the
    // complete split before serving, with no partial or lost geometry.
    auto load_recovery=dir/"load-recovery";fs::create_directories(load_recovery);
    {
        World w;Storage s(load_recovery);s.load(w);std::string error;CHECK(s.set(w,{720,199,0},stone,error));
        std::vector<BodyCell> cells={{{0,0,0},red_lamp}};for(int y=0;y<30;++y)cells.push_back({{1,y,0},stone});
        auto body=VoxelBody::create({720,200,0},cells);CHECK(body && s.set_scene(w,{},{{1,*body}},error));
        Scene scene(w,s);fs::remove(load_recovery/"bodies.vgo");fs::create_directory(load_recovery/"bodies.vgo");
        bool failed=false;try{scene.tick(.05,[](Vec3){return false;},true);}catch(const std::exception&){failed=true;}
        CHECK(failed && s.poisoned() && fs::exists(load_recovery/".transaction.vgj"));
    }
    fs::remove(load_recovery/"bodies.vgo");
    {World w;Storage s(load_recovery);s.load(w);Scene scene(w,s);CHECK(scene.bodies().size()==2);
        std::size_t count=0;for(const auto& b:scene.bodies())count+=b.body.cells().size();CHECK(count==31);
        CHECK(!fs::exists(load_recovery/".transaction.vgj"));}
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
        // A small, light cut becomes chunk state, not more rigid bodies.
        CHECK(scene.break_blocks({50,196,0},0)=="OK 1\n");
        CHECK(w.view_get({50,196,0})==air && scene.bodies().size()==1);
        CHECK(w.grains().size()==4 && is_grain(w.get({50,194,0})));
        CHECK(w.view_get({50,194,0})==oak_wood);
        CHECK(handle_request(w,"GET 50 194 0",&s)=="OK 7\n");
        CHECK(scene.checkpoint(error));
    }
    {World w;Storage s(collision);s.load(w);Scene scene(w,s);CHECK(scene.bodies().size()==1 && w.grains().size()==4);
        for(int i=0;i<8;++i)scene.tick(.05,[](Vec3){return false;});
        CHECK(w.grains().size()==4);for(auto p:w.grains())CHECK(material_of(w.get(p))==oak_wood);
        std::string error;CHECK(scene.checkpoint(error));
    }
    {World w;Storage s(collision);s.load(w);Scene scene(w,s);CHECK(scene.bodies().size()==1 && w.grains().size()==4);}
    // A small unsupported piece detached directly from the terrain follows the
    // same path and retains multiple original material IDs after restart.
    auto tiny=dir/"tiny";fs::create_directories(tiny);
    {
        World w;Storage s(tiny);s.load(w);std::string error;
        CHECK(s.set(w,{30,200,0},stone,error));
        CHECK(s.set(w,{30,201,0},oak_wood,error));CHECK(s.set(w,{30,202,0},oak_wood,error));
        CHECK(s.set(w,{30,203,0},oak_leaves,error));CHECK(s.set(w,{30,204,0},birch_leaves,error));
        Scene scene(w,s);CHECK(scene.break_blocks({30,201,0},0)=="OK 1\n");
        CHECK(!scene.has_bodies() && w.grains().size()==3);
        CHECK(w.get({30,202,0})==make_grain(oak_wood));
        CHECK(w.get({30,203,0})==make_grain(oak_leaves));
        CHECK(w.get({30,204,0})==make_grain(birch_leaves));
        auto view=w.view_chunk(address_of({30,202,0}).chunk);
        CHECK(std::none_of(view.begin(),view.end(),is_grain));
        CHECK(scene.tick(.05,[](Vec3){return false;}));
        CHECK(w.grains().size()==3);
    }
    {World w;Storage s(tiny);s.load(w);Scene scene(w,s);CHECK(w.grains().size()==3);
        int wood=0,leaves=0,birch=0;for(auto p:w.grains()) {auto v=material_of(w.get(p));wood+=v==oak_wood;leaves+=v==oak_leaves;birch+=v==birch_leaves;}
        CHECK(wood==1 && leaves==1 && birch==1);
    }
    // Removing support activates sand; when it moves it uncovers and
    // activates the next layer, without changing either material.
    auto sandworld=dir/"sand";fs::create_directories(sandworld);
    {
        World w;Storage s(sandworld);s.load(w);std::string error;
        CHECK(s.set(w,{60,199,0},stone,error));
        CHECK(s.set(w,{60,200,0},sand,error));CHECK(s.set(w,{60,201,0},gravel,error));
        CHECK(s.set(w,{60,202,0},sand,error));
        Scene scene(w,s);CHECK(scene.break_blocks({60,199,0},0)=="OK 1\n");
        CHECK(w.grains().size()==1 && is_grain(w.get({60,200,0})));
        CHECK(scene.tick(.05,[](Vec3){return false;}));CHECK(w.grains().size()==2);
        CHECK(scene.tick(.05,[](Vec3){return false;}));CHECK(w.grains().size()==3);
        int sands=0,gravels=0;for(auto p:w.grains()){auto v=material_of(w.get(p));sands+=v==sand;gravels+=v==gravel;}
        CHECK(sands==2 && gravels==1);
    }
    {World w;Storage s(sandworld);s.load(w);CHECK(w.grains().size()==3);}
    // Server water is finite, encoded as eighths in chunks, and does not
    // continuously regenerate at the placement cell.
    auto wet=dir/"water";fs::create_directories(wet);
    {
        World w;Storage s(wet);s.load(w);Scene scene(w,s);
        CHECK(handle_request(w,"PLACE 100 220 0 25",&s)=="OK\n");
        CHECK(handle_request(w,"GET 100 220 0",&s)=="OK 25\n");
        CHECK(handle_request(w,"WATER 100 220 0",&s)=="OK 8\n");
        CHECK(w.water_units()==8 && w.waters().size()==1);
        for(int i=0;i<20;++i)scene.tick(.05,[](Vec3){return false;});
        CHECK(w.water_units()==8 && water_amount(w.get({100,220,0}))==0);
        CHECK(!w.waters().empty());
        for(auto p:w.waters())CHECK(w.view_get(p)==water && water_amount(w.get(p))>=1);
    }
    {
        World w;Storage s(wet);s.load(w);Scene scene(w,s);CHECK(w.water_units()==8 && !w.waters().empty());
        for(int i=0;i<20;++i)scene.tick(.05,[](Vec3){return false;});
        CHECK(w.water_units()==8);
    }
    // A fully settled volume larger than 32768 eighths must stay finite and
    // retain exactly the same units through ticking and restart.
    auto large_wet=dir/"large-finite-water";fs::create_directories(large_wet);
    {std::ofstream metadata(large_wet/"generator.txt");metadata<<"flat-8\n";}
    {
        World w;Storage s(large_wet);s.load(w);std::string error;
        std::unordered_map<Vec3,Chunk,Vec3Hash> chunks;
        for(int x=-1;x<=17;++x)for(int y=199;y<=216;++y)for(int z=-1;z<=16;++z) {
            const Vec3 p{x,y,z};const auto a=address_of(p);
            auto it=chunks.find(a.chunk);if(it==chunks.end())it=chunks.emplace(a.chunk,w.chunk(a.chunk)).first;
            const bool interior=x>=0 && x<=16 && y>=200 && y<=215 && z>=0 && z<=15;
            it->second[index(a.x,a.y,a.z)]=interior?make_water(8):Voxel(stone);
        }
        std::vector<std::pair<Vec3,Chunk>> updates;for(auto& e:chunks)updates.push_back(e);
        CHECK(s.set_scene(w,updates,{},error));
        constexpr std::uint64_t expected=17*16*16*8;
        CHECK(w.water_units()==expected);
        Scene scene(w,s);for(int i=0;i<12;++i)scene.tick(.05,[](Vec3){return false;});
        CHECK(w.water_units()==expected && w.waters().size()==17*16*16);
        CHECK(scene.checkpoint(error));
    }
    {World w;Storage s(large_wet);s.load(w);CHECK(w.water_units()==17*16*16*8 && w.waters().size()==17*16*16);}
    // Global water budget is enforced before publishing a placement or batch.
    auto wet_limit=dir/"water-limit";fs::create_directories(wet_limit);
    {
        World w;Storage s(wet_limit);s.load(w);std::string error;
        constexpr std::int64_t full_chunk_units = static_cast<std::int64_t>(chunk_volume * 8u);
        constexpr std::int64_t fill_chunks = static_cast<std::int64_t>(max_water_units / static_cast<std::uint64_t>(full_chunk_units));
        Chunk full{};full.fill(make_water(8));
        std::vector<std::pair<Vec3,Chunk>> batch;batch.reserve(static_cast<std::size_t>(fill_chunks));
        for(std::int64_t i=0;i<fill_chunks;++i)batch.push_back({{10+i,20,0},full});
        CHECK(s.set_scene(w,batch,{},error));CHECK(w.water_units()==max_water_units);
        CHECK(handle_request(w,"PLACE 500 320 0 25",&s)=="ERR capacity\n");
        auto c=w.chunk({10+fill_chunks,20,0});c[0]=make_water(1);CHECK(!s.set_chunks(w,{{{10+fill_chunks,20,0},c}},error) && error=="capacity");
        CHECK(w.water_units()==max_water_units);
    }
    // A cut while moving uses the current visible grid position; no voxel is
    // duplicated or dropped, even though sub-voxel momentum is approximate.
    auto moving_cut=dir/"moving-cut";fs::create_directories(moving_cut);
    {
        World w;Storage s(moving_cut);s.load(w);std::string error;std::vector<BodyCell> cells;
        for(int x=0;x<9;++x)cells.push_back({{x,0,0},oak_wood});
        auto body=VoxelBody::create({80,220,0},cells);CHECK(body && s.set_scene(w,{},{{1,*body}},error));
        Scene scene(w,s);CHECK(scene.tick(.05,[](Vec3){return false;}));
        CHECK(scene.bodies()[0].body.offset_y()>0);
        CHECK(scene.break_blocks({84,220,0},0)=="OK 1\n");
        CHECK(!scene.has_bodies() && w.grains().size()==8);
        for(auto p:w.grains())CHECK(p.y==220 && material_of(w.get(p))==oak_wood);
    }
    {World w;Storage s(moving_cut);s.load(w);CHECK(w.grains().size()==8);}
    // A water transaction interrupted after publication recovers both cells
    // and the body snapshot, with exactly the original finite quantity.
    auto wet_recovery=dir/"water-recovery";fs::create_directories(wet_recovery);
    {
        World w;Storage s(wet_recovery);s.load(w);std::string error;
        auto a=w.chunk({0,12,0}),b=w.chunk({1,12,0});a[index(15,8,0)]=make_water(3);b[index(0,8,0)]=make_water(5);
        fs::create_directory(wet_recovery/"1_12_0.vgc");
        CHECK(!s.set_scene(w,{{{0,12,0},a},{{1,12,0},b}},{},error));
        CHECK(s.poisoned() && fs::exists(wet_recovery/".transaction.vgj"));
    }
    fs::remove(wet_recovery/"1_12_0.vgc");
    {World w;Storage s(wet_recovery);s.load(w);CHECK(w.water_units()==8 && water_amount(w.get({15,200,0}))==3 && water_amount(w.get({16,200,0}))==5);}
    {std::ofstream out(wet_recovery/"generator.txt",std::ios::trunc);out<<"biomes-7+objects-1+grains-1\n";}
    {bool failed=false;try{World w;Storage s(wet_recovery);s.load(w);}catch(const std::exception&){failed=true;}CHECK(failed);}
    // Fail a cross-chunk body-to-grain transaction after journal publication;
    // recovery must complete both chunk writes and the body replacement.
    auto recovery=dir/"grain-recovery";fs::create_directories(recovery);
    {
        World w;Storage s(recovery);s.load(w);std::string error;
        auto body=VoxelBody::create({15,200,0},{{{0,0,0},oak_wood},{{1,0,0},oak_wood},{{2,0,0},oak_wood},{{3,0,0},oak_leaves}});
        CHECK(body && s.set_scene(w,{},{{1,*body}},error));Scene scene(w,s);
        fs::create_directory(recovery/"1_12_0.vgc");
        CHECK(scene.break_blocks({16,200,0},0)=="ERR storage\n");
        CHECK(s.poisoned() && fs::exists(recovery/".transaction.vgj"));
    }
    fs::remove(recovery/"1_12_0.vgc");
    {
        World w;Storage s(recovery);s.load(w);Scene scene(w,s);
        CHECK(!s.poisoned() && !scene.has_bodies() && w.grains().size()==3);
        CHECK(material_of(w.get({15,200,0}))==oak_wood);
        CHECK(material_of(w.get({17,200,0}))==oak_wood);
        CHECK(material_of(w.get({18,200,0}))==oak_leaves);
    }
    // The marker is mandatory: a prior server must never silently interpret
    // the extended state as an ordinary chunk.
    {std::ofstream out(recovery/"generator.txt",std::ios::trunc);out<<"biomes-7+objects-1\n";}
    {bool failed=false;try {World w;Storage s(recovery);s.load(w);}catch(const std::exception&){failed=true;}CHECK(failed);}
    // Entity-local edits are id/revision guarded, affect only the addressed
    // object, and publish small pieces as chunk grains atomically.
    auto entities=dir/"entities";fs::create_directories(entities);
    {
        World w;Storage s(entities);s.load(w);std::string error;std::vector<BodyCell> line;
        for(int x=0;x<5;++x)line.push_back({{x,0,0},oak_wood});
        auto a=VoxelBody::create({70,220,0},line),b=VoxelBody::create({70,220,1},line);
        CHECK(a && b && s.set_scene(w,{},{{1,*a},{2,*b}},error));Scene scene(w,s);
        auto rev_a=scene.entity_geometry(1)->revision,rev_b=scene.entity_geometry(2)->revision;
        CHECK(scene.break_entity(1,rev_a+1,{2,0,0},0)=="ERR stale\n");
        CHECK(scene.break_entity(1,rev_a,{2,0,0},0)=="OK 1\n");
        CHECK(scene.entity_geometry(1)==nullptr && scene.entity_geometry(2)->revision==rev_b);
        CHECK(scene.bodies().size()==1 && scene.bodies()[0].id==2 && scene.bodies()[0].body.cells().size()==5);
        CHECK(w.grains().size()==4);
        for(auto p:w.grains())CHECK(material_of(w.get(p))==oak_wood && p.z==0);
        CHECK(w.get({72,220,1})==air && w.view_get({72,220,1})==oak_wood);
    }
    {World w;Storage s(entities);s.load(w);Scene scene(w,s);CHECK(scene.bodies().size()==1 && w.grains().size()==4);}
    // An off-centre body actually tips in the authoritative scene, remains
    // one editable object, and reloads with the rotated geometry.
    auto tipping=dir/"tipping";fs::create_directories(tipping);
    {
        World w;Storage s(tipping);s.load(w);std::string error;
        CHECK(s.set(w,{15,199,0},stone,error));CHECK(s.set(w,{16,189,0},stone,error));
        std::vector<BodyCell> voxels;for(int x=0;x<11;++x)voxels.push_back({{x,0,0},oak_wood});
        auto body=VoxelBody::create({15,200,0},voxels);CHECK(body && s.set_scene(w,{},{{1,*body}},error));
        Scene scene(w,s);auto revision=scene.entity_geometry(1)->revision;
        auto terrain_revision=w.terrain_sequence();
        // This obstacle intersects the swept arc but neither endpoint.
        scene.tick(.05,[](Vec3 p){return p==Vec3{19,198,0};});
        CHECK(scene.bodies()[0].body.cells().contains({10,0,0}));
        for(int i=0;i<25;++i)scene.tick(.05,[](Vec3){return false;});
        CHECK(scene.bodies().size()==1 && scene.bodies()[0].body.cells().size()==11);
        CHECK(scene.entity_geometry(1)->revision!=revision && w.terrain_sequence()==terrain_revision);
        CHECK(scene.break_entity(1,revision,{0,0,0},0)=="ERR stale\n");
        CHECK(w.view_get({16,190,0})==oak_wood && w.view_get({25,200,0})==air);
        CHECK(scene.checkpoint(error));
    }
    {
        World w;Storage s(tipping);s.load(w);Scene scene(w,s);
        CHECK(scene.bodies().size()==1 && scene.bodies()[0].body.cells().size()==11);
        CHECK(w.view_get({16,190,0})==oak_wood && w.view_get({25,200,0})==air);
    }
    // The per-tick sweep budget uses round-robin scheduling: more than twenty
    // resting bodies cannot permanently starve a later unstable body.
    auto fairness=dir/"rotation-fairness";fs::create_directories(fairness);
    {
        World w;Storage s(fairness);s.load(w);std::string error;std::vector<StoredBody> bodies;
        for(int i=0;i<24;++i) {
            const int x=100+i*10;CHECK(s.set(w,{x,219,0},stone,error));
            auto body=VoxelBody::create({x,220,0},{{{0,0,0},oak_wood},{{0,1,0},oak_wood}});
            CHECK(body);bodies.push_back({std::uint64_t(i+1),*body});
        }
        const int x=340;CHECK(s.set(w,{x,219,0},stone,error));CHECK(s.set(w,{x+1,214,0},stone,error));
        std::vector<BodyCell> beam;for(int i=0;i<6;++i)beam.push_back({{i,0,0},oak_wood});
        auto body=VoxelBody::create({x,220,0},beam);CHECK(body);bodies.push_back({25,*body});
        CHECK(s.set_scene(w,{},bodies,error));Scene scene(w,s);
        for(int i=0;i<30;++i)scene.tick(.05,[](Vec3){return false;});
        CHECK(w.view_get({x+1,215,0})==oak_wood && w.view_get({x+5,220,0})==air);
    }
    // Server-authoritative intermediate poses remain separate from terrain,
    // reserve their occupied cells, stop at an obstacle and survive restart.
    auto turning=dir/"turning";fs::create_directories(turning);
    double saved_angle=0;std::uint64_t saved_revision=0;
    {
        World w;Storage s(turning);s.load(w);std::string error;
        CHECK(s.set(w,{350,199,0},stone,error));CHECK(s.set(w,{353,197,0},stone,error));
        std::vector<BodyCell> cells;for(int x=0;x<12;++x)cells.push_back({{x,0,0},oak_wood});
        auto body=VoxelBody::create({350,200,0},cells);CHECK(body && s.set_scene(w,{},{{1,*body}},error));
        Scene scene(w,s);saved_revision=scene.entity_geometry(1)->revision;
        CHECK(scene.tick(.05,[](Vec3){return false;},true));
        CHECK(scene.has_rotation() && scene.bodies()[0].rotation && scene.bodies()[0].rotation->angle()<0);
        CHECK(scene.entity_geometry(1)->revision==saved_revision && scene.bodies()[0].body.cells()==body->cells());
        std::vector<Vec3> occupied;auto& rot=*scene.bodies()[0].rotation;
        CHECK(body->sweep_rotation(rot.pivot(),rot.angle(),rot.angle(),[](Vec3){return false;},250000,&occupied)==RotationCheck::clear);
        CHECK(!occupied.empty());for(auto p:occupied)CHECK(w.has_body_voxel(p) && w.get(p)==air);
        CHECK(handle_request(w,"SET "+std::to_string(occupied[0].x)+" "+std::to_string(occupied[0].y)+" "+std::to_string(occupied[0].z)+" 3",&s)=="ERR occupied\n");
        for(int i=0;i<40 && !scene.bodies()[0].rotation->stopped();++i)scene.tick(.05,[](Vec3){return false;},true);
        CHECK(scene.bodies()[0].rotation && scene.bodies()[0].rotation->stopped());
        saved_angle=scene.bodies()[0].rotation->angle();CHECK(saved_angle<-.05);
        CHECK(scene.checkpoint(error));
    }
    {
        World w;Storage s(turning);s.load(w);Scene scene(w,s);
        CHECK(scene.has_rotation() && scene.bodies()[0].rotation->stopped());
        CHECK(scene.bodies()[0].rotation->angle()==saved_angle && scene.bodies()[0].body.cells().size()==12);
        CHECK(!scene.tick(.05,[](Vec3){return false;},true));
        auto revision=scene.entity_geometry(1)->revision;
        CHECK(scene.break_entity(1,revision,{5,0,0},0)=="OK 1\n");
        CHECK(scene.bodies().size()==2 && scene.bodies()[0].rotation && scene.bodies()[1].rotation);
        CHECK(scene.bodies()[0].body.cells().size()+scene.bodies()[1].body.cells().size()==11);
        CHECK(scene.bodies()[0].rotation->angle()==saved_angle && scene.bodies()[1].rotation->angle()==saved_angle);
        CHECK(scene.break_entity(1,revision,{0,0,0},0)=="ERR stale\n");
    }
    {World w;Storage s(turning);s.load(w);Scene scene(w,s);CHECK(scene.bodies().size()==2 && scene.has_rotation());
        CHECK(scene.bodies()[0].body.cells().size()+scene.bodies()[1].body.cells().size()==11);}
    // Exercise an actual generated voxel tree, not only an artificial column.
    auto natural=dir/"natural";fs::create_directories(natural);
    {
        World w;Storage s(natural);s.load(w);Scene scene(w,s);
        auto tree=generate_biome_tree(-6,-6);CHECK(!tree.blocks.empty());
        const std::int64_t cut_y=tree.collar_y+2;
        std::int64_t sx=0,sz=0,count=0;
        for(const auto& [p,v]:tree.blocks)if(p.y==cut_y && v!=oak_leaves && v!=spruce_leaves && v!=pine_leaves && v!=birch_leaves && v!=maple_leaves) {
            sx+=p.x;sz+=p.z;++count;
        }
        CHECK(count>0);
        Vec3 base{sx/count,cut_y,sz/count};
        auto response=scene.break_blocks(base,5);
        for(const auto& [p,v]:tree.blocks)if(p.y==cut_y && v!=oak_leaves && v!=spruce_leaves && v!=pine_leaves && v!=birch_leaves && v!=maple_leaves && w.get(p)!=air && !scene.has_bodies()) {
            response=scene.break_blocks(p,5);
        }
        CHECK(response.starts_with("OK ") && scene.has_bodies());
        auto mass=scene.bodies()[0].body.cells().size();CHECK(mass>8);
        // Use the extracted natural geometry in a controlled flat-ground test;
        // procedural terrain and support can differ between platforms.
        auto fixture=scene.bodies()[0].body;auto original=fixture.cells();
        std::int64_t min_y=std::numeric_limits<std::int64_t>::max();
        for(const auto& [p,v]:fixture.cells()){(void)v;min_y=std::min(min_y,p.y);}
        std::int64_t edge=std::numeric_limits<std::int64_t>::min();
        for(const auto& [p,v]:fixture.cells()){(void)v;if(p.y==min_y)edge=std::max(edge,p.x+1);}
        RotationPivot pivot{0,1,{edge,min_y,0}};
        auto ground=[&](Vec3 p){return p.y<fixture.origin().y+min_y;};
        constexpr double pi=3.14159265358979323846;
        CHECK(fixture.sweep_rotation(pivot,0,-pi/2,ground,3000000)==RotationCheck::blocked);
        int clear_intervals=0;bool reached_obstacle=false;
        for(int i=0;i<24;++i) {
            double a=-pi*i/48,b=-pi*(i+1)/48;
            auto result=fixture.sweep_rotation(pivot,a,b,ground,250000);
            if(result==RotationCheck::blocked){reached_obstacle=true;break;}
            CHECK(result==RotationCheck::clear);++clear_intervals;
        }
        CHECK(clear_intervals>0 && reached_obstacle && fixture.cells()==original);
        auto falling=RotationMotion::begin(fixture,pivot,ground,250000);CHECK(falling);
        auto status=RotationMotion::Step::moved;int ticks=0;
        while(status==RotationMotion::Step::moved && ticks++<40)
            status=falling->advance(.05,1.0,ground,250000);
        CHECK(status==RotationMotion::Step::stopped && ticks>1 && falling->angle()<0);
        std::vector<Vec3> occupied;
        CHECK(falling->body().sweep_rotation(pivot,falling->angle(),falling->angle(),ground,250000,&occupied)==RotationCheck::clear);
        for(auto p:occupied)CHECK(!ground(p));
        CHECK(falling->body().cells()==original);
        for(int i=0;i<40;++i)scene.tick(.05,[](Vec3){return false;});
        CHECK(scene.bodies()[0].body.cells().size()==mass);
        std::string error;CHECK(scene.checkpoint(error));
    }
    {World w;Storage s(natural);s.load(w);Scene scene(w,s);CHECK(scene.has_bodies());}
    // Restart an actively rotating non-tree body using a controlled support,
    // not a natural tree whose contact geometry differs across platforms.
    auto active_turn=dir/"active-turn";fs::create_directories(active_turn);
    double active_angle=0;
    {
        World w;Storage s(active_turn);s.load(w);std::string error;
        CHECK(s.set(w,{350,199,0},stone,error));CHECK(s.set(w,{353,197,0},stone,error));
        std::vector<BodyCell> cells;for(int x=0;x<12;++x)cells.push_back({{x,0,0},stone});
        auto body=VoxelBody::create({350,200,0},cells);CHECK(body && s.set_scene(w,{},{{1,*body}},error));
        Scene scene(w,s);CHECK(scene.tick(.05,[](Vec3){return false;},true));
        CHECK(scene.has_rotation() && !scene.bodies()[0].rotation->stopped());
        active_angle=scene.bodies()[0].rotation->angle();CHECK(active_angle<0);
        CHECK(scene.checkpoint(error));
    }
    {
        World w;Storage s(active_turn);s.load(w);Scene scene(w,s);
        auto& b=scene.bodies()[0];CHECK(b.rotation && !b.rotation->stopped() && b.rotation->angle()==active_angle);
        scene.tick(.05,[](Vec3){return false;},true);
        CHECK(b.rotation && (b.rotation->angle()!=active_angle || b.rotation->stopped()));
    }
    // Real generator fixtures: broadleaf crowns exceed the previous 4096
    // voxel limit. Cut through the centre of the trunk, not one edge/root.
    // Every species must create a separate body. A balanced body need not
    // rotate without an external impulse; an unstable one can rotate.
    std::array<std::pair<int,int>,5> species_fixtures{};
    std::array<bool,5> found_species{};
    for(int gz=-32;gz<=32;++gz) {
        for(int gx=-32;gx<=32;++gx) {
            if(std::all_of(found_species.begin(),found_species.end(),[](bool b){return b;})) break;
            const auto summary=describe_world_tree(TerrainVersion::biomes,gx,gz);
            if(!summary.valid) continue;
            const std::size_t sp=static_cast<std::size_t>((summary.bark-oak_bark)/3);
            if(sp>=5 || found_species[sp]) continue;
            if(sp==0 && summary.height<96) continue;
            auto cand=generate_biome_tree(gx,gz);
            if(cand.blocks.empty()) continue;
            if(sp==0 && cand.blocks.size()<=4400) continue;
            species_fixtures[sp]={gx,gz};
            found_species[sp]=true;
        }
    }
    for(bool ok:found_species) CHECK(ok);
    for(std::size_t species=0;species<species_fixtures.size();++species) {
        auto [gx,gz]=species_fixtures[species];auto tree=generate_biome_tree(gx,gz);
        CHECK(!tree.blocks.empty());
        for(auto [p,v]:tree.blocks)if(v==oak_bark||v==oak_wood||v==spruce_bark||v==spruce_wood||v==pine_bark||v==pine_wood||v==birch_bark||v==birch_wood||v==maple_bark||v==maple_wood) {
            (void)p;
            CHECK((v-oak_bark)/3==species);
        }
        const std::int64_t cut_y=tree.collar_y+2;
        std::int64_t sx=0,sz=0,count=0;
        for(auto [p,v]:tree.blocks)if(p.y==cut_y && (v==oak_bark||v==oak_wood||v==spruce_bark||v==spruce_wood||v==pine_bark||v==pine_wood||v==birch_bark||v==birch_wood||v==maple_bark||v==maple_wood)){sx+=p.x;sz+=p.z;++count;}
        CHECK(count);Vec3 base{sx/count,cut_y,sz/count};
        auto path=dir/("species-"+std::to_string(species));fs::create_directories(path);
        {
            World w;Storage s(path);s.load(w);Scene scene(w,s);
            auto response=scene.break_blocks(base,5);
            for(auto [p,v]:tree.blocks)if(p.y==cut_y && (v==oak_bark||v==oak_wood||v==spruce_bark||v==spruce_wood||v==pine_bark||v==pine_wood||v==birch_bark||v==birch_wood||v==maple_bark||v==maple_wood) && w.get(p)!=air && !scene.has_bodies()) {
                response=scene.break_blocks(p,5);
            }
            CHECK(response.starts_with("OK ") && scene.has_bodies());
            if(species==0) {
                CHECK(scene.bodies()[0].body.cells().size()>4096);
                // Old v10 replicas cannot represent large rotated bodies.
                for(int i=0;i<60;++i)scene.tick(.05,[](Vec3){return false;},true,4096);
                CHECK(!scene.has_rotation());
            }
            for(int i=0;i<140 && !scene.has_rotation();++i)scene.tick(.05,[](Vec3){return false;},true);
            if(scene.has_rotation())for(auto& b:scene.bodies())if(b.rotation)CHECK(std::abs(b.rotation->angle())>.001);
            std::string error;CHECK(scene.checkpoint(error));
        }
        {World w;Storage s(path);s.load(w);Scene scene(w,s);CHECK(scene.has_bodies());}
    }

    // 1) Tree-on-tree knockdown: a heavy falling oak tree swings into a slender standing
    // birch tree, shears its trunk, and fells it as a second physical VoxelBody!
    {
        auto pdir=dir/"tree-knockdown";fs::create_directories(pdir);
        World w;Storage s(pdir);s.load(w);std::string error;
        std::unordered_map<Vec3,Chunk,Vec3Hash> cmap;
        auto put=[&](Vec3 p,Voxel v) {
            auto a=address_of(p);auto it=cmap.find(a.chunk);
            if(it==cmap.end())it=cmap.emplace(a.chunk,w.chunk(a.chunk)).first;
            it->second[index(a.x,a.y,a.z)]=v;
        };
        // Anchored floor at y=220 (sand sub-layer at y=219 acts as ground anchor in high air)
        for(int z=-6;z<=6;++z)for(int x=-4;x<=24;++x) {
            put({1600+x,219,z},sand);
            put({1600+x,220,z},stone);
        }
        // Standing slender birch tree B at x=1606, z=0: 17-high birch_wood trunk + leafy crown at top
        for(int y=221;y<=237;++y)put({1606,y,0},birch_wood);
        for(int y=234;y<=237;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)if(x!=0||z!=0)put({1606+x,y,z},birch_leaves);
        // Heavy falling oak tree A (radius ~10) resting on {1600,220,0..1} and striking tree B mid-trunk (~y=229)
        std::vector<BodyCell> tree_a_cells;
        for(int y=0;y<10;++y)for(int z=0;z<=1;++z)tree_a_cells.push_back({{0,y,z},oak_wood});
        for(int y=6;y<10;++y)for(int z=0;z<=1;++z)for(int x=1;x<=2;++x)tree_a_cells.push_back({{x,y,z},oak_wood});
        auto tree_a=VoxelBody::create({1600,221,0},tree_a_cells);
        CHECK(tree_a.has_value());
        std::vector<std::pair<Vec3,Chunk>> init;for(auto& e:cmap)init.push_back(e);
        CHECK(s.set_scene(w,init,{{1,*tree_a}},error));
        Scene scene(w,s);
        CHECK(scene.bodies().size()==1);
        for(int i=0;i<80;++i)scene.tick(.05,[](Vec3){return false;},true);
        // Standing tree B was knocked down and detached into a second rigid body!
        CHECK(scene.bodies().size()>=2);
    }

    // 2) Tree-on-sturdy-tree branch snapping & lodging: a smaller falling tree hits a thick
    // 3x3 reinforced trunk surrounded by fragile foliage/twigs — snaps off branches/leaves
    // into CA debris, then runs out of energy and lodges at an angle!
    {
        auto pdir=dir/"tree-lodge";fs::create_directories(pdir);
        World w;Storage s(pdir);s.load(w);std::string error;
        std::unordered_map<Vec3,Chunk,Vec3Hash> cmap;
        auto put=[&](Vec3 p,Voxel v) {
            auto a=address_of(p);auto it=cmap.find(a.chunk);
            if(it==cmap.end())it=cmap.emplace(a.chunk,w.chunk(a.chunk)).first;
            it->second[index(a.x,a.y,a.z)]=v;
        };
        for(int z=-5;z<=5;++z)for(int x=-3;x<=18;++x) {
            put({1700+x,219,z},sand);
            put({1700+x,220,z},stone);
        }
        // Thick 3x3 ancient trunk at x=1705..1707, z=-1..2 with fragile outer leaves & twigs at x=1703..1704
        for(int y=221;y<=234;++y)for(int z=-1;z<=2;++z)for(int x=5;x<=7;++x)put({1700+x,y,z},oak_wood);
        for(int y=224;y<=229;++y) {
            put({1704,y,0},oak_leaves);
            put({1704,y,1},oak_leaves);
            put({1703,y,0},oak_leaves);
        }
        // Modest 28-cell falling tree at {1700,221,0} tipping +X: shatters leaves, then wedges against the thick trunk!
        std::vector<BodyCell> small_tree_cells;
        for(int z=0;z<=1;++z)for(int y=0;y<8;++y)small_tree_cells.push_back({{0,y,z},oak_wood});
        for(int z=0;z<=1;++z)for(int x=1;x<=2;++x)for(int y=5;y<8;++y)small_tree_cells.push_back({{x,y,z},oak_wood});
        auto small_tree=VoxelBody::create({1700,221,0},small_tree_cells);
        CHECK(small_tree.has_value());
        std::vector<std::pair<Vec3,Chunk>> init;for(auto& e:cmap)init.push_back(e);
        CHECK(s.set_scene(w,init,{{1,*small_tree}},error));
        Scene scene2(w,s);
        CHECK(scene2.bodies().size()==1);
        for(int i=0;i<60;++i)scene2.tick(.05,[](Vec3){return false;},true);
        CHECK(scene2.bodies().size()==1);
        CHECK(scene2.bodies()[0].rotation.has_value());
        // Lodged mid-air against the thick trunk (stopped before reaching 90 deg)!
        CHECK(scene2.bodies()[0].rotation->stopped());
        CHECK(std::abs(scene2.bodies()[0].rotation->angle())>0.15);
        CHECK(std::abs(scene2.bodies()[0].rotation->angle())<1.45);
        // Fragile outer leaves at x=1703..1704 were shattered!
        int remaining_front_leaves=0;
        for(int y=224;y<=229;++y)if(w.get({1703,y,0})==oak_leaves)++remaining_front_leaves;
        CHECK(remaining_front_leaves<6);
    }

    // 3) Snow footprints: walking across snow stamps alternating boot prints without removing solid ground beneath.
    {
        auto pdir=dir/"snow-footprints";fs::create_directories(pdir);
        World w;Storage s(pdir);s.load(w);std::string error;
        std::unordered_map<Vec3,Chunk,Vec3Hash> cmap;
        for(int z=-6;z<=6;++z)for(int x=-6;x<=24;++x) {
            Vec3 g{1800+x,220,z}, sn{1800+x,221,z};
            auto ag=address_of(g);cmap.try_emplace(ag.chunk,w.chunk(ag.chunk)).first->second[index(ag.x,ag.y,ag.z)]=dirt;
            auto as=address_of(sn);cmap.try_emplace(as.chunk,w.chunk(as.chunk)).first->second[index(as.x,as.y,as.z)]=snow;
        }
        std::vector<std::pair<Vec3,Chunk>> init;for(auto& e:cmap)init.push_back(e);
        CHECK(s.set_chunks(w,init,error));
        Scene scene(w,s);
        bool right_foot=false;
        CHECK(scene.step_player_footprint(1800.0,222.0,0.0, 1806.0,222.0,0.0, right_foot));
        CHECK(right_foot==true);
        CHECK(scene.step_player_footprint(1806.0,222.0,0.0, 1812.0,222.0,0.0, right_foot));
        CHECK(right_foot==false);
        int compressed_snow=0;
        for(int z=-4;z<=4;++z)for(int x=-4;x<=12;++x) {
            if(w.get({1800+x,221,z})==air)++compressed_snow;
            CHECK(w.get({1800+x,220,z})==dirt); // dirt beneath snow untouched!
        }
        CHECK(compressed_snow>=4);
    }

    // 4) Static lake trench healing: placing dirt blocks inside a lake (`water` == 25) and breaking them
    // slumps & heals the lake smoothly without dry holes, vertical water walls, or 1/8 puddle inflation!
    {
        auto pdir=dir/"lake-trench-heal";fs::create_directories(pdir);
        World w;Storage s(pdir);s.load(w);std::string error;
        std::unordered_map<Vec3,Chunk,Vec3Hash> cmap;
        auto put=[&](Vec3 p,Voxel v) {
            auto a=address_of(p);auto it=cmap.find(a.chunk);
            if(it==cmap.end())it=cmap.emplace(a.chunk,w.chunk(a.chunk)).first;
            it->second[index(a.x,a.y,a.z)]=v;
        };
        // Enclosed 9x9 stone basin at y=216..220 filled with static `water` == 25 at y=217..219,
        // with a 3-voxel-deep dirt dam/plug in the middle at x=1900, z=-1..1, y=217..219!
        for(int z=-5;z<=5;++z)for(int x=-5;x<=5;++x) {
            put({1900+x,215,z},sand);
            put({1900+x,216,z},stone);
            for(int y=217;y<=219;++y) {
                if(std::abs(x)==5 || std::abs(z)==5)put({1900+x,y,z},stone);
                else if(x==0 && std::abs(z)<=1)put({1900+x,y,z},dirt);
                else put({1900+x,y,z},water);
            }
        }
        std::vector<std::pair<Vec3,Chunk>> init;for(auto& e:cmap)init.push_back(e);
        CHECK(s.set_chunks(w,init,error));
        Scene scene(w,s);
        CHECK(scene.break_blocks({1900,218,0},2).starts_with("OK "));
        for(int t=0;t<40 && scene.has_activity();++t)scene.tick(0.05,[](Vec3){return false;},true);
        // Zero dry holes at the bottom/middle of the breached trench and zero 1/8 make_water blocks!
        CHECK(w.waters().empty());
        for(int z=-1;z<=1;++z) {
            CHECK(w.get({1900,217,z})==water);
            CHECK(w.get({1900,218,z})==water);
        }
    }

    // 5) CoM rotational acceleration, automatic unstopping when obstacle clears, 90-deg turn commit,
    // tilted fragment gravity, and crown self-fracture on crashing onto solid rock!
    {
        auto pdir=dir/"rot-dynamics";fs::create_directories(pdir);
        World w;Storage s(pdir);s.load(w);std::string error;
        CHECK(s.set(w,{2000,199,0},stone,error));
        CHECK(s.set(w,{2004,197,0},stone,error)); // temporary obstacle
        std::vector<BodyCell> beam;
        for(int x=0;x<10;++x)beam.push_back({{x,0,0},oak_wood});
        auto b0=VoxelBody::create({2000,200,0},beam);
        CHECK(b0 && s.set_scene(w,{},{{1,*b0}},error));
        Scene scene(w,s);
        CHECK(scene.tick(0.05,[](Vec3){return false;},true));
        const double a1=std::abs(scene.bodies()[0].rotation->angle());
        CHECK(scene.tick(0.05,[](Vec3){return false;},true));
        const double a2=std::abs(scene.bodies()[0].rotation->angle());
        // Angular step accelerates under gravity torque (a2 - a1 > a1)!
        CHECK((a2-a1)>a1);
        for(int i=0;i<30 && scene.bodies()[0].rotation && !scene.bodies()[0].rotation->stopped();++i)
            scene.tick(0.05,[](Vec3){return false;},true);
        CHECK(scene.bodies()[0].rotation && scene.bodies()[0].rotation->stopped());

        // Break the blocking stone at {2004,197,0}: tilted beam automatically unstops and completes 90-deg turn!
        CHECK(scene.break_blocks({2004,197,0},0,false)=="OK 1\n");
        for(int i=0;i<40 && scene.bodies()[0].rotation.has_value();++i)
            scene.tick(0.05,[](Vec3){return false;},true);
        CHECK(!scene.bodies()[0].rotation.has_value());

        // Unsupported tilted fragment falls downward by integer origin.y steps with offset_y == 0:
        auto pdir2=dir/"tilted-fall";fs::create_directories(pdir2);
        World w2;Storage s2(pdir2);s2.load(w2);
        for(int x=-4;x<=16;++x)CHECK(s2.set(w2,{2100+x,185,0},stone,error));
        CHECK(s2.set(w2,{2100,199,0},stone,error));
        CHECK(s2.set(w2,{2103,197,0},stone,error));
        std::vector<BodyCell> long_beam;
        for(int x=0;x<12;++x)long_beam.push_back({{x,0,0},oak_wood});
        auto lb=VoxelBody::create({2100,200,0},long_beam);
        CHECK(lb && s2.set_scene(w2,{},{{1,*lb}},error));
        Scene sc2(w2,s2);
        for(int i=0;i<30 && (!sc2.bodies()[0].rotation || !sc2.bodies()[0].rotation->stopped());++i)
            sc2.tick(0.05,[](Vec3){return false;},true);
        const auto rev=sc2.entity_geometry(1)->revision;
        CHECK(sc2.break_entity(1,rev,{5,0,0},0)=="OK 1\n");
        CHECK(sc2.bodies().size()==2);
        const auto init_y0=sc2.bodies()[0].body.origin().y;
        const auto init_y1=sc2.bodies()[1].body.origin().y;
        for(int i=0;i<25;++i)sc2.tick(0.05,[](Vec3){return false;},true);
        // The severed overhanging tilted piece dropped downward while keeping offset_y == 0!
        bool one_dropped=false;
        for(const auto& sb:sc2.bodies()) {
            if(sb.rotation)CHECK(sb.body.offset_y()==0.0);
            if(sb.body.origin().y<std::min(init_y0,init_y1))one_dropped=true;
        }
        CHECK(one_dropped);

        // Large >=48-voxel tree crashing onto solid rock sheds crown foliage/twigs on impact!
        auto pdir3=dir/"crown-crash";fs::create_directories(pdir3);
        World w3;Storage s3(pdir3);s3.load(w3);
        std::unordered_map<Vec3,Chunk,Vec3Hash> cmap3;
        for(int z=-6;z<=6;++z)for(int x=-4;x<=20;++x) {
            Vec3 p0{2200+x,198,z}, p1{2200+x,199,z};
            cmap3.try_emplace(address_of(p0).chunk,w3.chunk(address_of(p0).chunk)).first->second[index(address_of(p0).x,address_of(p0).y,address_of(p0).z)]=sand;
            cmap3.try_emplace(address_of(p1).chunk,w3.chunk(address_of(p1).chunk)).first->second[index(address_of(p1).x,address_of(p1).y,address_of(p1).z)]=stone;
        }
        std::vector<BodyCell> big_tree;
        for(int y=0;y<11;++y)big_tree.push_back({{0,y,0},oak_wood});
        for(int y=7;y<=11;++y)for(int z=-1;z<=1;++z)for(int x=0;x<=3;++x) {
            if(x==0 && z==0 && y<11)continue;
            big_tree.push_back({{x,y,z},(x<=1 && z==0)?oak_wood:oak_leaves});
        }
        CHECK(big_tree.size()>=48);
        const auto initial_tree_cells=big_tree.size();
        auto bt=VoxelBody::create({2200,200,0},big_tree);
        std::vector<std::pair<Vec3,Chunk>> init3;for(auto& e:cmap3)init3.push_back(e);
        CHECK(bt && s3.set_scene(w3,init3,{{1,*bt}},error));
        Scene sc3(w3,s3);
        for(int i=0;i<60;++i)sc3.tick(0.05,[](Vec3){return false;},true);
        std::size_t remaining_body_cells=0;
        for(const auto& sb:sc3.bodies())remaining_body_cells+=sb.body.cells().size();
        CHECK(remaining_body_cells<initial_tree_cells);
    }

    fs::remove_all(dir);std::cout<<"Authoritative tree extraction, falling, splitting, view and restart verified\n";
}
