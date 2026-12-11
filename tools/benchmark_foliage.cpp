// Synthetic microbenchmark, not an FPS or end-to-end tree-felling test.
// The historical scan has different (less accurate) support semantics.
#include "../src/foliage_support.hpp"
#include <chrono>
#include <iostream>
#include <unordered_set>
using namespace voxgie;
int main(){
    std::unordered_map<Vec3,Voxel,Vec3Hash> world;
    std::vector<Vec3> seeds;
    for(int x=-5;x<=5;++x) for(int y=195;y<=203;++y) for(int z=-5;z<=5;++z){
        Vec3 p{x,y,z}; world[p]=(x==0 && z==0)?oak_wood:oak_leaves;
        if(x==5 && (y%2)==1)seeds.push_back(p);
    }
    constexpr std::array<Vec3,6> dirs={{{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}}};
    auto run=[&](bool revised,int seedcount){
        size_t reads=0, checksum=0;
        auto read=[&](Vec3 p)->Voxel{++reads;auto it=world.find(p);return it==world.end()?Voxel(air):it->second;};
        auto t=std::chrono::steady_clock::now();
        for(int pass=0;pass<100;++pass){
            std::unordered_set<Vec3,Vec3Hash> verified;
            for(int n=0;n<seedcount;++n){
                auto seed=seeds[n]; if(verified.contains(seed))continue;
                if(revised){
                    auto plan=plan_foliage_support(seed,read,[](Vec3){return false;});
                    checksum+=plan.loose.size();verified.insert(plan.supported.begin(),plan.supported.end());
                }else{
                    std::vector<std::pair<Vec3,int>> q{{seed,0}};
                    std::unordered_set<Vec3,Vec3Hash> vis{seed}; bool supported=false;
                    for(std::size_t i=0;i<q.size() && vis.size()<8192;++i){
                        auto [p,dep]=q[i];
                        for(auto d:dirs){Vec3 nb{p.x+d.x,p.y+d.y,p.z+d.z};if(!valid_voxel_position(nb)||vis.contains(nb))continue;
                            Voxel v=read(nb);if(v==air || v==water || is_water(v) || is_grain(v))continue;
                            auto m=material_of(v);if(is_wood_or_bark_material(m) || (!is_foliage(m) && is_solid_material(v) && v!=sand && v!=red_sand && v!=gravel)){supported=true;break;}
                            if(is_foliage(m)&&dep<24){vis.insert(nb);q.push_back({nb,dep+1});}
                        }
                        if(supported)break;
                    }
                    if(supported)verified.insert(vis.begin(),vis.end());else checksum+=vis.size();
                }
            }
        }
        auto ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();
        std::cout<<(revised?"new ":"old ")<<seedcount<<" seeds: "<<ms<<" ms/100 passes, reads="<<reads<<" checksum="<<checksum<<"\n";
    };
    for(int n: {1,20,55}){run(false,n);run(true,n);}
}
