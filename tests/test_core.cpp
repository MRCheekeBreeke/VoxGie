#include "voxgie/world.hpp"
#include "voxgie/protocol.hpp"
#include "voxgie/chunk_order.hpp"
#include "voxgie/cache_prune.hpp"
#include "voxgie/storage.hpp"
#include "voxgie/mesh.hpp"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <unordered_set>
#include <deque>
#define CHECK(x) do { if (!(x)) { std::cerr << "FAIL " << __FILE__ << ':' << __LINE__ << " " << #x << '\n'; std::exit(1); } } while (0)
int main() {
    using namespace voxgie;
    for (std::int64_t n = -1000; n <= 1000; ++n) {
        auto a = address_of({n, n, n});
        CHECK(a.x >= 0 && a.x < chunk_edge);
        CHECK(a.chunk.x * chunk_edge + a.x == n);
        CHECK(a.chunk.y * chunk_edge + a.y == n);
        CHECK(a.chunk.z * chunk_edge + a.z == n);
    }
    auto a = address_of({-1,-16,-17});
    CHECK((a.chunk == Vec3{-1,-1,-2})); CHECK(a.x == 15 && a.y == 0 && a.z == 15);
    World w(1); Vec3 p{-17, 100, 32};
    CHECK(w.get(p) == air); CHECK(w.set(p, stone)); CHECK(w.get(p) == stone);
    auto c = w.chunk(address_of(p).chunk); a = address_of(p); CHECK(c[index(a.x,a.y,a.z)] == stone);
    CHECK(!w.set({100, 100, 100}, stone)); CHECK(!w.set(p, max_material+1));
    CHECK(!w.set({coordinate_limit + 1, 0, 0}, stone));
    CHECK(handle_request(w, "HELLO") == "OK VOXGIE 8\n");
    CHECK(handle_request(w, "GET -17 100 32") == "OK 3\n");
    CHECK(handle_request(w, "SET 0 0 0 -1") == "ERR material\n");
    CHECK(handle_request(w, "GET 1x 2 3") == "ERR arguments\n");
    CHECK(handle_request(w, "GET 1 2 3 extra") == "ERR arguments\n");
    CHECK(handle_request(w, "CHUNK 999999999999999999 0 0") == "ERR range\n");
    CHECK(handle_request(w, "CHUNK -2 6 2").size() == 3 + chunk_volume * 2 + 1);
    CHECK(w.revision({-2,6,2}) == 1); CHECK(handle_request(w, "REVISION") == "OK 1\n");
    CHECK(handle_request(w, "CHUNK_IF -2 6 2 1") == "SAME\n");
    auto changed = handle_request(w, "CHUNK_IF -2 6 2 -1");
    CHECK(changed.starts_with("OK 1 ") && changed.size() == 5 + chunk_volume * 2 + 1);
    CHECK(w.set(p, stone)); CHECK(w.revision({-2,6,2}) == 1);
    CHECK(w.set(p, air)); CHECK(w.revision({-2,6,2}) == 2); CHECK(handle_request(w, "REVISION") == "OK 2\n");
    CHECK(handle_request(w, "CHUNK_IF -2 6 2 1").starts_with("OK 2 "));
    CHECK(handle_request(w, "CHANGES 1") == "OK 2 1 -2 6 2\n");
    CHECK(handle_request(w, "CHANGES 3") == "ERR range\n");
    World journal;
    for(std::size_t i=0;i<change_history_limit+2;++i) CHECK(journal.set({0,100,0}, i%2 ? stone : dirt));
    CHECK(handle_request(journal, "CHANGES 0").starts_with("RESET "));
    CHECK(handle_request(journal, "CHANGES " + std::to_string(change_history_limit + 1)).starts_with("OK " + std::to_string(change_history_limit + 2) + " 1 "));
    CHECK(handle_request(w, "CHUNK_IF -2 6 2 -2") == "ERR arguments\n");
    CHECK(valid_voxel_position({-coordinate_limit,0,0})); CHECK(!valid_voxel_position({coordinate_limit,0,0}));
    CHECK(valid_chunk_position({-world_chunks/2,0,0})); CHECK(!valid_chunk_position({world_chunks/2,0,0}));
    World w2; CHECK(w2.get({123, 4, -99}) == generated_voxel({123, 4, -99}));
    for (std::int64_t cy = -5; cy <= 5; ++cy) for (std::int64_t cx : {-32, -2, 0, 1, 31}) {
        Vec3 pos{cx, cy, -2}; auto data = w2.chunk(pos);
        for (int y = 0; y < chunk_edge; ++y) for (int z = 0; z < chunk_edge; ++z) for (int x = 0; x < chunk_edge; ++x)
            CHECK(data[index(x,y,z)] == generated_voxel({pos.x * chunk_edge + x, pos.y * chunk_edge + y, pos.z * chunk_edge + z}));
    }
    for (int x=-8;x<=8;++x) for(int z=-8;z<=8;++z) {
        int h=16; while(h>=-16 && generated_voxel({x,h,z})==air) --h;
        CHECK(generated_voxel({x,h,z})==grass);
        for(int d=1;d<=15;++d) CHECK(generated_voxel({x,h-d,z})==dirt);
        CHECK(generated_voxel({x,h-16,z})==stone);
    }
    CHECK(handle_request(w2,"CHUNK_PACK 0 10 0 -1")=="OK 0 U 0\n");
    CHECK(handle_request(w2,"CHUNK_PACK 0 -10 0 -1")=="OK 0 U 3\n");
    CHECK(handle_request(w2,"CHUNK_PACK 0 -10 0 0")=="SAME\n");
    CHECK(handle_request(w2,"CHUNK_PACK 0 0 0 -1").size()==5+chunk_volume*2+1);
    auto order=chunk_order({31,31,31},1024);
    CHECK(order.size()==127u*127u*127u && (order.front()==Vec3{31,31,31}));
    CHECK((order.back()==Vec3{94,94,94}));
    auto edge_order=chunk_order({-world_chunks/2,0,world_chunks/2-1},3);
    CHECK(edge_order.size()==4u*7u*4u);
    auto small=chunk_order({0,0,0},3); CHECK(small.size()==343 && (small.front()==Vec3{0,0,0}));
    // Counting-sort cache must preserve the original exact distance and tie
    // ordering, including clipped regions and negative/large coordinates.
    for(Vec3 centre : {Vec3{0,0,0},Vec3{-world_chunks/2,0,world_chunks/2-1},Vec3{321,-5000,-123}}) for(int radius=0;radius<=6;++radius) {
        std::vector<Vec3> reference;
        for(int y=-radius;y<=radius;++y) for(int z=-radius;z<=radius;++z) for(int x=-radius;x<=radius;++x) {
            Vec3 p{centre.x+x,centre.y+y,centre.z+z}; if(valid_chunk_position(p))reference.push_back(p);
        }
        auto distance=[&](Vec3 p){auto x=p.x-centre.x,y=p.y-centre.y,z=p.z-centre.z;return x*x+y*y+z*z;};
        std::sort(reference.begin(),reference.end(),[&](Vec3 a,Vec3 b){auto da=distance(a),db=distance(b);if(da!=db)return da<db;if(a.y!=b.y)return a.y<b.y;if(a.z!=b.z)return a.z<b.z;return a.x<b.x;});
        CHECK(reference==chunk_order(centre,radius));
        ChunkOrderView view(centre,radius);CHECK(view.size()==reference.size());
        for(std::size_t i=0;i<reference.size();++i)CHECK(view[i]==reference[i]);
    }
    // Evict the same keys as a brute-force filter for single-axis and diagonal
    // slab movement, clipped boundaries, teleports and radius changes.
    for(Vec3 origin : {Vec3{0,0,0},Vec3{-world_chunks/2,0,world_chunks/2-1}}) for(Vec3 shift : {Vec3{1,0,0},Vec3{-1,1,-1},Vec3{30,0,0},Vec3{0,0,0}}) {
        constexpr int radius=8;std::unordered_map<Vec3,int,Vec3Hash> cache;
        for(int y=-radius-1;y<=radius+1;++y) for(int z=-radius-1;z<=radius+1;++z) for(int x=-radius-1;x<=radius+1;++x) {
            Vec3 p{origin.x+x,origin.y+y,origin.z+z};if(valid_chunk_position(p))cache[p]=1;
        }
        Vec3 centre{origin.x+shift.x,origin.y+shift.y,origin.z+shift.z};
        auto expected=cache;int new_radius=shift==Vec3{0,0,0} ? 3 : radius;
        std::size_t removed=0;
        for(auto it=expected.begin();it!=expected.end();) {auto p=it->first;if(std::abs(p.x-centre.x)>new_radius+1 || std::abs(p.y-centre.y)>new_radius+1 || std::abs(p.z-centre.z)>new_radius+1)it=expected.erase(it);else ++it;}
        auto before=cache.size();prune_cached_chunks(cache,origin,radius,centre,new_radius,[&](Vec3){++removed;});
        CHECK(cache==expected && removed==before-cache.size());
    }
    CHECK(valid_voxel_position({0,1000000,0})); CHECK(valid_voxel_position({0,-1000000,0}));
    CHECK(!valid_voxel_position({0,vertical_coordinate_limit,0}));
    CHECK(valid_chunk_position({0,1000000,0}) && valid_chunk_position({0,-1000000,0}));
    World tall;
    CHECK(tall.get({0,1000000,0})==air && tall.get({0,-1000000,0})==stone);
    CHECK(tall.set({0,1000000,0},oak_leaves)); CHECK(tall.set({0,-1000000,0},air));
    CHECK(tall.get({0,1000000,0})==oak_leaves && tall.get({0,-1000000,0})==air);
    {
        for(Vec3 centre : {Vec3{-world_chunks/2,0,0},Vec3{world_chunks/2-1,vertical_chunk_limit-1,world_chunks/2-1},Vec3{-world_chunks/2,-vertical_chunk_limit,-world_chunks/2},Vec3{5,3,7}}) {
            auto reference=chunk_order(centre,4);ChunkOrderView view(centre,4);
            CHECK(view.size()==reference.size());for(std::size_t i=0;i<reference.size();++i)CHECK(view[i]==reference[i]);
        }
    }
    auto high_order=chunk_order({0,1000000,0},3); CHECK(high_order.size()==343 && (high_order.front()==Vec3{0,1000000,0}));
    for(int id=1;id<=max_material;++id) {
        World palette; auto set="SET 1 100 1 "+std::to_string(id);
        CHECK(handle_request(palette,set)=="OK\n");
        CHECK(handle_request(palette,"GET 1 100 1")=="OK "+std::to_string(id)+"\n");
        auto packet=handle_request(palette,"CHUNK_PACK 0 6 0 -1");
        CHECK(packet.starts_with("OK 1 ") && packet.size()==5+chunk_volume*2+1);
    }
    World version_info; CHECK(handle_request(version_info,"WORLD_INFO")=="OK 1\n");
    version_info.set_terrain_version(TerrainVersion::biomes);CHECK(handle_request(version_info,"WORLD_INFO")=="OK 7\n");
    CHECK(handle_request(version_info,"WORLD_INFO extra")=="ERR arguments\n");
    // Fast uniform proof must agree with full generation for every terrain
    // generation, at boundaries and the largest valid coordinates.
    for(int version=1;version<=7;++version) {
        World proof;proof.set_terrain_version(static_cast<TerrainVersion>(version));
        for(auto cx:{std::int64_t(-world_chunks/2),std::int64_t(-13),std::int64_t(0),std::int64_t(world_chunks/2-1)})
          for(auto cy:{-vertical_chunk_limit,std::int64_t(-20),std::int64_t(-5),std::int64_t(-4),std::int64_t(1),std::int64_t(2),std::int64_t(10),std::int64_t(11),vertical_chunk_limit-1}) {
            Vec3 c{cx,cy,0};auto known=proof.known_uniform_chunk(c,false);
            if(known) {auto generated=proof.chunk(c);CHECK(std::all_of(generated.begin(),generated.end(),[&](Voxel v){return material_of(v)==*known;}));}
          }
        CHECK(proof.known_uniform_chunk({0,30,0},false)==air);
        CHECK(proof.known_uniform_chunk({0,-30,0},false)==stone);
        proof.set_body_overlay({{{0,480,0},oak_wood}},{{0,480,0}});
        CHECK(!proof.known_uniform_chunk({0,30,0},true));
        CHECK(proof.known_uniform_chunk({0,30,0},false)==air);
        CHECK(handle_request(proof,"CHUNK_PACK 0 30 0 -1",nullptr,true).size()>100);
        CHECK(handle_request(proof,"CHUNK_PACK 0 30 0 -1",nullptr,false)=="OK 0 U 0\n");
        proof.set_body_overlay({},{});
        CHECK(proof.set({0,480,0},stone));
        CHECK(!proof.known_uniform_chunk({0,30,0},false));
        CHECK(handle_request(proof,"CHUNK_PACK 0 30 0 -1",nullptr,false).size()>100);
    }
    World natural; natural.set_terrain_version(TerrainVersion::natural);
    std::array<std::size_t,max_material+1> generated_counts{};
    for(int cx=-30;cx<30;cx+=3) for(int cz=-30;cz<30;cz+=3) for(int cy=-1;cy<8;++cy) {
        Vec3 cp{cx,cy,cz}; auto chunk=natural.chunk(cp);
        for(auto v:chunk) ++generated_counts[v];
        for(int i=0;i<12;++i) {
            int x=(i*7)%16,y=(i*11)%16,z=(i*13)%16;
            CHECK(chunk[index(x,y,z)]==natural.get({cx*16+x,cy*16+y,cz*16+z}));
        }
    }
    for(int material=0;material<=oak_leaves;++material) CHECK(generated_counts[material]>0);
    CHECK(natural.chunk({-20,2,10})==natural.chunk({-20,2,10}));
    // Full vertical column visibility includes arbitrarily high edits,
    // removal, old body overlays and deep excavations without scanning Y.
    {
        World sky;auto original=sky.sky_occluders(-1,0);CHECK(original);
        auto k=std::size_t(15+16*2);auto base=(*original)[k];
        CHECK(sky.set({-1,1000000000,2},stone));
        auto high=sky.sky_occluders(-1,0);CHECK(high && (*high)[k]==1000000000);
        CHECK(sky.set({-1,1000000000,2},air));
        auto restored=sky.sky_occluders(-1,0);CHECK(restored && (*restored)[k]==base);
        sky.set_body_overlay({{{-1,500000000,2},oak_wood}},{{-1,500000000,2}});
        auto body=sky.sky_occluders(-1,0);CHECK(body && (*body)[k]==500000000);
        sky.set_body_overlay({},{});
        CHECK(sky.set({-1,1500,2},oak_leaves));
        CHECK(sky.set({-1,1000,2},oak_wood));
        auto layers=sky.sky_layers(-1,0);CHECK(layers && layers->all[k]==1500 && layers->solid[k]==1000);
        CHECK(sky.set({-1,1000,2},air));
        layers=sky.sky_layers(-1,0);CHECK(layers && layers->all[k]==1500 && layers->solid[k]==base);
        CHECK(sky.set({-1,1500,2},air));
        layers=sky.sky_layers(-1,0);CHECK(layers && layers->all[k]==base && layers->solid[k]==base);
        CHECK(!sky.sky_occluders(world_chunks/2,0));
        // Empty the first five solid chunks for one column. The next intact
        // generated layer, not the original baseline, supplies the occluder.
        World shaft;
        for(int cy=-5;cy<=1;++cy) {
            auto chunk=shaft.chunk({0,cy,0});for(int y=0;y<16;++y)chunk[index(2,y,2)]=air;
            CHECK(shaft.load_chunk({0,cy,0},chunk));
        }
        auto deep=shaft.sky_occluders(0,0);CHECK(deep && (*deep)[2+16*2]==-81);
    }
    World leafy;leafy.set_terrain_version(TerrainVersion::leafy);
    std::size_t old_leaves=0,new_leaves=0,adjacent_leaves=0;
    for(int cx=-30;cx<30;cx+=2) for(int cz=-30;cz<30;cz+=2) for(int cy=0;cy<8;++cy) {
        auto original=natural.chunk({cx,cy,cz}), changed=leafy.chunk({cx,cy,cz});
        for(int y=0;y<16;++y) for(int z=0;z<16;++z) for(int x=0;x<16;++x) {
            auto i=index(x,y,z);auto old=original[i],v=changed[i];
            if(old==oak_leaves) ++old_leaves;
            if(v==oak_leaves) {++new_leaves; if(x<15 && changed[index(x+1,y,z)]==oak_leaves) ++adjacent_leaves;}
            if(old!=oak_leaves) CHECK(v==old);
            else CHECK(v==air || v==oak_leaves);
        }
        for(int i=0;i<4;++i) {int x=(i*5)%16,y=(i*7)%16,z=(i*11)%16;CHECK(changed[index(x,y,z)]==leafy.get({cx*16+x,cy*16+y,cz*16+z}));}
    }
    CHECK(new_leaves>0 && adjacent_leaves>0 && old_leaves>new_leaves*5);
    // Every generated leaf voxel must reach actual bark or wood through face-connected
    // foliage; this also checks canopy connectivity across chunk boundaries.
    World organic;organic.set_terrain_version(TerrainVersion::organic);
    int trees=0,multi=0,hollows=0;std::size_t leaf_total=0;
    for(int gz=-7;gz<=6;++gz) for(int gx=-7;gx<=6;++gx) {
        auto tree=generate_organic_tree(gx,gz);if(tree.blocks.empty()) continue;
        ++trees;multi+=tree.trunks>1;hollows+=tree.hollows>0;CHECK(tree.branch_levels==3);
        std::unordered_set<Vec3,Vec3Hash> reached;std::deque<Vec3> pending;
        for(const auto& [p,v]:tree.blocks) if(v==oak_bark || v==oak_wood) {reached.insert(p);pending.push_back(p);}
        constexpr Vec3 dirs[]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
        while(!pending.empty()) {auto p=pending.front();pending.pop_front();for(auto d:dirs) {
            Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};auto it=tree.blocks.find(q);
            if(it!=tree.blocks.end() && it->second==oak_leaves && reached.insert(q).second)pending.push_back(q);
        }}
        for(const auto& [p,v]:tree.blocks) if(v==oak_leaves) {++leaf_total;CHECK(reached.contains(p));}
        // All branch skeletons and leaves form one face-connected structure.
        reached.clear();pending.clear();
        auto lowest=tree.blocks.begin()->first;
        for(const auto& [p,v]:tree.blocks) if((v==oak_bark || v==oak_wood) && p.y<lowest.y) lowest=p;
        reached.insert(lowest);pending.push_back(lowest);
        while(!pending.empty()) {auto p=pending.front();pending.pop_front();for(auto d:dirs) {
            Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};if(tree.blocks.contains(q) && reached.insert(q).second)pending.push_back(q);
        }}
        CHECK(reached.size()==tree.blocks.size());
        // Check overlay and get/chunk agreement at real canopy voxels, including
        // trees which extend beyond the chunk or grid cell containing the trunk.
        int tested=0;
        for(const auto& [cp,entries]:tree.by_chunk) {
            if(entries.empty()) continue;
            auto generated=organic.chunk(cp);
            for(std::size_t k=0;k<entries.size();k+=std::max<std::size_t>(1,entries.size()/4)) {
                auto i=entries[k].first;int xx=int(i%16), zz=int((i/16)%16), yy=int(i/256);
                Vec3 world{cp.x*16+xx,cp.y*16+yy,cp.z*16+zz};
                CHECK(generated[i]!=air); CHECK(generated[i]==organic.get(world));
            }
            if(++tested==8) break;
        }
    }
    CHECK(trees>30 && multi>0 && hollows>0 && leaf_total>1000);
    for(int cx=-25;cx<25;cx+=7) for(int cz=-25;cz<25;cz+=7) for(int cy=0;cy<8;++cy) {
        auto chunk=organic.chunk({cx,cy,cz});
        for(int i=0;i<12;++i) {int x=(i*5)%16,y=(i*7)%16,z=(i*11)%16;CHECK(chunk[index(x,y,z)]==organic.get({cx*16+x,cy*16+y,cz*16+z}));}
    }
    World expanded;expanded.set_terrain_version(TerrainVersion::expanded);
    int far_trees=0;
    for(int gx=20;gx<25;++gx) for(int gz=20;gz<25;++gz) {
        auto tree=generate_organic_tree(gx,gz,true);
        if(tree.blocks.empty())continue;
        ++far_trees;auto position=tree.blocks.begin()->first;auto addr=address_of(position);
        CHECK(expanded.get(position)==expanded.chunk(addr.chunk)[index(addr.x,addr.y,addr.z)]);
        CHECK(expanded.get(position)!=air);
        CHECK(generate_organic_tree(gx,gz,false).blocks.empty());
    }
    CHECK(far_trees>0);
    // New canopy trees must remain connected and denser than the pinned
    // expanded-5 trees; their foliage is still discrete voxel geometry.
    std::size_t old_count=0,full_count=0;int full_trees=0;
    World canopy;canopy.set_terrain_version(TerrainVersion::canopy);
    for(int gz=-5;gz<=5;++gz) for(int gx=-5;gx<=5;++gx) {
        auto old_tree=generate_organic_tree(gx,gz,true,false);
        auto tree=generate_organic_tree(gx,gz,true,true);if(tree.blocks.empty())continue;
        ++full_trees;for(auto& [p,v]:old_tree.blocks) if(v==oak_leaves) ++old_count;
        std::unordered_set<Vec3,Vec3Hash> reached;std::deque<Vec3> pending;
        for(auto& [p,v]:tree.blocks) if(v==oak_bark || v==oak_wood) {reached.insert(p);pending.push_back(p);}
        constexpr Vec3 dirs[]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
        while(!pending.empty()) {auto p=pending.front();pending.pop_front();for(auto d:dirs) {
            Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};auto it=tree.blocks.find(q);
            if(it!=tree.blocks.end() && it->second==oak_leaves && reached.insert(q).second)pending.push_back(q);
        }}
        CHECK(reached.size()==tree.blocks.size());
        reached.clear();pending.clear();
        Vec3 seed{};bool have_seed=false;std::size_t wood_count=0;
        for(auto& [p,v]:tree.blocks) if(v==oak_bark || v==oak_wood) {++wood_count;if(!have_seed) {seed=p;have_seed=true;}}
        CHECK(have_seed);reached.insert(seed);pending.push_back(seed);
        while(!pending.empty()) {auto p=pending.front();pending.pop_front();for(auto d:dirs) {
            Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};auto it=tree.blocks.find(q);
            if(it!=tree.blocks.end() && it->second!=oak_leaves && reached.insert(q).second)pending.push_back(q);
        }}
        CHECK(reached.size()==wood_count);
        for(auto& [p,v]:tree.blocks) {if(v==oak_leaves) ++full_count;if(full_trees<=10) CHECK(canopy.get(p)!=air);}
        int tested=0;
        for(auto& [cp,entries]:tree.by_chunk) {
            auto data=canopy.chunk(cp);
            for(std::size_t k=0;k<entries.size();k+=std::max<std::size_t>(1,entries.size()/4)) {
                auto i=entries[k].first;int x=int(i%16),z=int((i/16)%16),y=int(i/256);
                Vec3 p{cp.x*16+x,cp.y*16+y,cp.z*16+z};CHECK(data[i]!=air);CHECK(data[i]==canopy.get(p));
            }
            if(++tested==5)break;
        }
    }
    CHECK(full_trees>20 && full_count>old_count*2);
    // Canopies crossing the horizontal boundary are skipped instead of being
    // clipped into disconnected floating fragments.
    int edge_trees=0;
    for(int gz : {-104858,-104857,104856,104857}) for(int gx : {-104858,-104857,104856,104857}) {
        auto t=generate_organic_tree(gx,gz,true,true);if(t.blocks.empty())continue;++edge_trees;
        for(const auto& [p,v]:t.blocks) { (void)v; CHECK(p.x>-coordinate_limit+2 && p.x<coordinate_limit-3 && p.z>-coordinate_limit+2 && p.z<coordinate_limit-3); }
    }
    CHECK(edge_trees>0);
    World brush; CHECK(handle_request(brush, "BREAK 15 -100 15 2") == "OK 33\n");
    CHECK(brush.get({15,-100,15})==air); CHECK(brush.get({17,-100,15})==air);
    CHECK(brush.get({18,-100,15})==stone);
    CHECK(handle_request(brush, "BREAK 0 -200 0 10").starts_with("OK "));
    CHECK(brush.get({10,-200,0})==air && brush.get({11,-200,0})==stone);
    CHECK(handle_request(brush, "BREAK 0 0 0 11") == "ERR radius\n");
    World limited(1); CHECK(handle_request(limited, "BREAK 15 -100 15 2") == "ERR capacity\n");
    CHECK(limited.get({15,-100,15})==stone && limited.modified_chunks()==0);

    // 16-bit extended voxel IDs (>63 up to 4095): world, protocol W16/CHUNK_PACK, VGC02/VGJ03-04 storage, and terrain meshing!
    {
        struct RuntimeMaxGuard {
            Voxel prev = runtime_max_material();
            ~RuntimeMaxGuard() { set_runtime_max_material(prev); }
        } guard;
        set_runtime_max_material(512);
        CHECK(runtime_max_material() == 512);
        const auto tmp_dir = std::filesystem::temp_directory_path() / "voxgie_wide_voxel_core_test";
        std::error_code ec;
        std::filesystem::remove_all(tmp_dir, ec);
        {
            World wide(64);
            Storage store(tmp_dir);
            store.load(wide);
            std::string err;
            CHECK(store.set(wide, {2, 100, 3}, 300, err));
            CHECK(store.set(wide, {3, 100, 3}, 450, err));
            CHECK(!wide.set({4, 100, 3}, 513));
            CHECK(handle_request(wide, "GET 2 100 3") == "OK 300\n");
            CHECK(handle_request(wide, "GET 3 100 3") == "OK 450\n");
            const auto raw_chunk = handle_request(wide, "CHUNK 0 6 0");
            CHECK(raw_chunk.starts_with("OK W16 ") && raw_chunk.size() == 7 + chunk_volume * 4 + 1);
            const auto pack_chunk = handle_request(wide, "CHUNK_PACK 0 6 0 -1");
            CHECK(pack_chunk.starts_with("OK 2 W16 ") && pack_chunk.size() == 9 + chunk_volume * 4 + 1);

            const Chunk ck = wide.chunk({0, 6, 0});
            const auto quads = mesh_chunk_fast(ck, [](Vec3) { return air; }, true, [](Vec3) { return std::uint32_t{15}; });
            bool saw_300 = false, saw_450 = false;
            for (const auto& q : quads) {
                if (q.material == 300) saw_300 = true;
                if (q.material == 450) saw_450 = true;
            }
            CHECK(saw_300 && saw_450);
        }
        {
            World reloaded(64);
            Storage store2(tmp_dir);
            store2.load(reloaded);
            CHECK(reloaded.get({2, 100, 3}) == 300);
            CHECK(reloaded.get({3, 100, 3}) == 450);
        }
        std::filesystem::remove_all(tmp_dir, ec);
    }
    CHECK(runtime_max_material() == max_material);
    std::cout << "Core tests passed\n";
}
