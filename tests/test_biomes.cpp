#include "voxgie/world.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <unordered_set>
#define CHECK(x) do { if(!(x)){std::cerr<<"FAIL "<<__LINE__<<" "<<#x<<'\n';std::exit(1);} } while(0)
using namespace voxgie;
int species(Voxel v) {
    if(v==oak_leaves)return 0;if(v==birch_leaves)return 1;if(v==maple_leaves)return 2;
    if(v==spruce_leaves)return 3;if(v==pine_leaves)return 4;return -1;
}
int main() {
    std::array<int,5> biomes{},trees{};
    for(int z=-10000;z<=10000;z+=500) for(int x=-10000;x<=10000;x+=500) {
        auto b=biome_at(x,z);++biomes[static_cast<int>(b)];CHECK(b==biome_at(x,z));
    }
    for(auto n:biomes)CHECK(n>0);
    World world;world.set_terrain_version(TerrainVersion::biomes);
    constexpr Vec3 dirs[]={{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    for(int gz=-40;gz<=40;gz+=2) for(int gx=-40;gx<=40;gx+=2) {
        if(std::all_of(trees.begin(),trees.end(),[](int n){return n>=3;})) break;
        auto tree=generate_biome_tree(gx,gz);if(tree.blocks.empty())continue;
        int kind=-1;Vec3 base{};bool have_base=false;
        for(const auto& [p,v]:tree.blocks) if(species(v)>=0) {kind=species(v);break;}
        CHECK(kind>=0);if(trees[kind]>=3)continue;++trees[kind];
        // Foliage connects to wood and wood forms one connected skeleton.
        std::unordered_set<Vec3,Vec3Hash> seen;std::deque<Vec3> queue;std::size_t wood_count=0;
        for(const auto& [p,v]:tree.blocks) if(species(v)<0) {++wood_count;if(!have_base){base=p;have_base=true;}}
        CHECK(have_base);seen.insert(base);queue.push_back(base);
        while(!queue.empty()) {auto p=queue.front();queue.pop_front();for(auto d:dirs) {
            Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};auto it=tree.blocks.find(q);
            if(it!=tree.blocks.end() && species(it->second)<0 && seen.insert(q).second)queue.push_back(q);
        }}
        CHECK(seen.size()==wood_count);
        for(const auto& [p,v]:tree.blocks) if(species(v)<0)queue.push_back(p);
        while(!queue.empty()) {auto p=queue.front();queue.pop_front();for(auto d:dirs) {
            Vec3 q{p.x+d.x,p.y+d.y,p.z+d.z};auto it=tree.blocks.find(q);
            if(it!=tree.blocks.end() && species(it->second)>=0 && seen.insert(q).second)queue.push_back(q);
        }}
        CHECK(seen.size()==tree.blocks.size());
        CHECK(tree.blocks==generate_biome_tree(gx,gz).blocks);
        int checked=0;
        for(const auto& [c,entries]:tree.by_chunk) {
            auto data=world.chunk(c);
            for(std::size_t k=0;k<entries.size();k+=std::max<std::size_t>(1,entries.size()/8)) {
                auto i=entries[k].first;int x=int(i%16),z=int((i/16)%16),y=int(i/256);
                Vec3 pos{c.x*16+x,c.y*16+y,c.z*16+z};
                CHECK(data[i]!=air);CHECK(data[i]==world.get(pos));
            }
            if(++checked==10)break;
        }
    }
    for(auto n:trees)CHECK(n>=3);
    // Sample generated desert/tundra surfaces and check get and chunk match.
    int desert=0,tundra=0;
    for(int z=-9000;z<=9000;z+=1100) for(int x=-9000;x<=9000;x+=1100) {
        auto b=biome_at(x,z);if(b!=Biome::desert && b!=Biome::tundra)continue;
        for(int y=-40;y<=30;++y) {
            Vec3 p{x,y,z};auto v=world.get(p);auto a=address_of(p);
            CHECK(world.chunk(a.chunk)[index(a.x,a.y,a.z)]==v);
            if(b==Biome::desert && v==sand)++desert;
            if(b==Biome::tundra && v==snow)++tundra;
        }
        if(desert && tundra) break;
    }
    CHECK(desert && tundra);
    // Biome grass turf tint: legacy neutral, distinct across biomes, and C1-smooth across borders.
    {
        const auto leg=biome_grass_tint(TerrainVersion::legacy,0,0);
        CHECK(leg[0]==1.0f && leg[1]==1.0f && leg[2]==1.0f);
        std::array<bool,5> have_sample{};
        std::array<std::array<float,3>,5> sample_tint{};
        for(int z=-15000;z<=15000;z+=250) {
            for(int x=-15000;x<=15000;x+=250) {
                const auto b=biome_at(x,z);
                // Pick interior points where a +-160 neighborhood stays in the same biome.
                if(biome_at(x-160,z)==b && biome_at(x+160,z)==b &&
                   biome_at(x,z-160)==b && biome_at(x,z+160)==b) {
                    const int bi=static_cast<int>(b);
                    if(!have_sample[bi]) {
                        have_sample[bi]=true;
                        sample_tint[bi]=biome_grass_tint(TerrainVersion::biomes,x,z);
                    }
                }
            }
        }
        for(bool ok:have_sample)CHECK(ok);
        const auto& t_temp=sample_tint[static_cast<int>(Biome::temperate)];
        const auto& t_for =sample_tint[static_cast<int>(Biome::forest)];
        const auto& t_tai =sample_tint[static_cast<int>(Biome::taiga)];
        const auto& t_tun =sample_tint[static_cast<int>(Biome::tundra)];
        const auto& t_des =sample_tint[static_cast<int>(Biome::desert)];
        CHECK(t_for[1]/t_for[0] > t_temp[1]/t_temp[0] + 0.25f);
        CHECK(t_des[0]/t_des[2] > t_temp[0]/t_temp[2] + 0.50f);
        CHECK(t_tai[2]/t_tai[0] > t_for[2]/t_for[0] + 0.40f);
        CHECK(std::abs(t_tun[0]-t_tai[0]) > 0.15f);
        for(int i=0;i<500;++i) {
            const std::int64_t x=i*17-4200, z=i*11-2700;
            const auto a=biome_grass_tint(TerrainVersion::biomes,x,z);
            const auto b=biome_grass_tint(TerrainVersion::biomes,x+1,z);
            for(int c=0;c<3;++c) {
                CHECK(a[c]>0.4f && a[c]<1.8f);
                CHECK(std::abs(a[c]-b[c])<0.01f);
            }
        }
    }
    // Tree morphology diversity across all 5 species: human-scale saplings to towering giants,
    // 1..3 trunks, straight vs strongly curved trunks, and both surface & underground roots.
    {
        std::array<int,5> min_h; min_h.fill(1000);
        std::array<int,5> max_h{};
        std::array<int,4> trunk_hist{};
        int straight_trunks=0, strongly_curved_trunks=0;
        int underground_root_trees=0, surface_root_trees=0, sky_giant_voxels=0;

        for(int gz=-90;gz<=90;gz+=3) {
            for(int gx=-90;gx<=90;gx+=3) {
                const auto summary=describe_world_tree(TerrainVersion::biomes,gx,gz);
                if(!summary.valid)continue;
                const auto tree=generate_biome_tree(gx,gz);
                CHECK(!tree.blocks.empty());
                CHECK(tree.blocks.size()<30000);
                int sp=-1;
                for(const auto& [p,v]:tree.blocks) { (void)p; if(species(v)>=0) { sp=species(v); break; } }
                CHECK(sp>=0 && sp<5);
                min_h[sp]=std::min(min_h[sp],tree.height);
                max_h[sp]=std::max(max_h[sp],tree.height);
                CHECK(tree.trunks>=1 && tree.trunks<=3);
                ++trunk_hist[tree.trunks];
                CHECK(tree.roots>=3);

                const double lean_mag=std::hypot(summary.lean_x,summary.lean_z);
                if(lean_mag<0.5)++straight_trunks;
                if(lean_mag>=8.0)++strongly_curved_trunks;

                bool has_underground=false, has_surface_root=false;
                for(const auto& [p,v]:tree.blocks) {
                    if(species(v)>=0) {
                        if(p.y>162) {
                            const auto a=address_of(p);
                            CHECK(world.get(p)==v && world.chunk(a.chunk)[index(a.x,a.y,a.z)]==v);
                            ++sky_giant_voxels;
                        }
                        continue;
                    }
                    const auto rdx=std::abs(p.x-summary.x), rdz=std::abs(p.z-summary.z);
                    if(p.y<=tree.ground_y-2 && (rdx*rdx+rdz*rdz)<=16) {
                        has_underground=true;
                        // Underground root replaces soil in generated world chunks.
                        if(!underground_root_trees) {
                            const auto a=address_of(p);
                            CHECK(world.get(p)==v && world.chunk(a.chunk)[index(a.x,a.y,a.z)]==v);
                        }
                    }
                    if(p.y>=tree.ground_y+1 && p.y<=tree.ground_y+3 && (rdx*rdx+rdz*rdz)>=25 && (rdx*rdx+rdz*rdz)<=256) {
                        has_surface_root=true;
                    }
                }
                if(has_underground)++underground_root_trees;
                if(has_surface_root)++surface_root_trees;
            }
        }
        for(int sp=0;sp<5;++sp) {
            CHECK(min_h[sp]<=26);  // human-sized saplings (~1.6m..2.6m) for every species
            CHECK(max_h[sp]>=110); // colossal ancient trees for every species
        }
        CHECK(max_h[3]>=135);      // towering giant spruces
        CHECK(trunk_hist[1]>0 && trunk_hist[2]>0 && trunk_hist[3]>0);
        CHECK(straight_trunks>10 && strongly_curved_trunks>10);
        CHECK(underground_root_trees>50 && surface_root_trees>30);
        CHECK(sky_giant_voxels>0);
    }
    std::cout<<"Biomes, tree species, size/trunk/curve/root diversity and chunk consistency verified\n";
}
