#include "voxgie/mesh.hpp"
#include "voxgie/ambient.hpp"
#include <array>
namespace voxgie {
std::vector<MeshQuad> mesh_chunk(const Chunk& chunk, const NeighborQuery& outside, bool merge,const std::function<std::uint32_t(Vec3)>& face_level) {
    std::vector<MeshQuad> result;
    for(int axis=0;axis<3;++axis) for(int dir : {-1,1}) {
        const int u=(axis+1)%3, v=(axis+2)%3;
        for(int slice=0;slice<chunk_edge;++slice) {
            std::array<Voxel,chunk_edge*chunk_edge> mask{};
            std::array<std::uint32_t,chunk_edge*chunk_edge> light{};
            std::array<std::array<unsigned char,4>,chunk_edge*chunk_edge> shades{};
            auto query=[&](Vec3 p)->Voxel {
                return p.x>=0 && p.x<16 && p.y>=0 && p.y<16 && p.z>=0 && p.z<16
                    ? chunk[index(int(p.x),int(p.y),int(p.z))] : outside(p);
            };
            for(int b=0;b<chunk_edge;++b) for(int a=0;a<chunk_edge;++a) {
                int p[3]{}; p[axis]=slice; p[u]=a; p[v]=b;
                auto material=chunk[index(p[0],p[1],p[2])];
                if(material==air) continue;
                int n[3]={p[0],p[1],p[2]}; n[axis]+=dir;
                Voxel adjacent=n[axis]>=0 && n[axis]<chunk_edge ? chunk[index(n[0],n[1],n[2])] : outside({n[0],n[1],n[2]});
                if(adjacent==air) {
                    mask[a+chunk_edge*b]=material;
                    light[a+chunk_edge*b]=face_level?face_level({n[0],n[1],n[2]}):15;
                    shades[a+chunk_edge*b]=ambient_corners(Vec3{p[0],p[1],p[2]},axis,dir,query);
                }
            }
            for(int b=0;b<chunk_edge;++b) for(int a=0;a<chunk_edge;++a) {
                auto material=mask[a+chunk_edge*b]; if(material==air) continue;
                auto shade=shades[a+chunk_edge*b];
                bool flat=merge && shade[0]==shade[1] && shade[0]==shade[2] && shade[0]==shade[3];
                auto matches_cell=[&](int i) {return flat && mask[i]==material && shades[i]==shade && light[i]==light[a+chunk_edge*b];};
                int width=1,height=1;
                while(a+width<chunk_edge && matches_cell(a+width+chunk_edge*b)) ++width;
                for(;b+height<chunk_edge;++height) {
                    bool matches=true;
                    for(int i=0;i<width;++i) if(!matches_cell(a+i+chunk_edge*(b+height))) { matches=false;break; }
                    if(!matches) break;
                }
                for(int j=0;j<height;++j) for(int i=0;i<width;++i) mask[a+i+chunk_edge*(b+j)]=air;
                auto point=[&](int du,int dv) {
                    int p[3]{}; p[axis]=slice+(dir>0?1:0); p[u]=a+du; p[v]=b+dv;
                    return MeshPoint{p[0],p[1],p[2]};
                };
                MeshQuad quad{}; quad.material=material; quad.light_key=light[a+chunk_edge*b];quad.axis=axis; quad.direction=dir;
                if(dir>0) {quad.corners={point(0,0),point(width,0),point(width,height),point(0,height)};quad.ambient=shade;}
                else {quad.corners={point(0,0),point(0,height),point(width,height),point(width,0)};quad.ambient={shade[0],shade[3],shade[2],shade[1]};}
                result.push_back(quad);
            }
        }
    }
    return result;
}
}
