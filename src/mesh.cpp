#include "voxgie/mesh.hpp"
#include <array>
namespace voxgie {
std::vector<MeshQuad> mesh_chunk(const Chunk& chunk, const NeighborQuery& outside) {
    std::vector<MeshQuad> result;
    for(int axis=0;axis<3;++axis) for(int dir : {-1,1}) {
        const int u=(axis+1)%3, v=(axis+2)%3;
        for(int slice=0;slice<chunk_edge;++slice) {
            std::array<Voxel,chunk_edge*chunk_edge> mask{};
            for(int b=0;b<chunk_edge;++b) for(int a=0;a<chunk_edge;++a) {
                int p[3]{}; p[axis]=slice; p[u]=a; p[v]=b;
                auto material=chunk[index(p[0],p[1],p[2])];
                if(material==air) continue;
                int n[3]={p[0],p[1],p[2]}; n[axis]+=dir;
                Voxel adjacent=n[axis]>=0 && n[axis]<chunk_edge ? chunk[index(n[0],n[1],n[2])] : outside({n[0],n[1],n[2]});
                if(adjacent==air) mask[a+chunk_edge*b]=material;
            }
            for(int b=0;b<chunk_edge;++b) for(int a=0;a<chunk_edge;++a) {
                auto material=mask[a+chunk_edge*b]; if(material==air) continue;
                int width=1,height=1;
                while(a+width<chunk_edge && mask[a+width+chunk_edge*b]==material) ++width;
                for(;b+height<chunk_edge;++height) {
                    bool matches=true;
                    for(int i=0;i<width;++i) if(mask[a+i+chunk_edge*(b+height)]!=material) { matches=false;break; }
                    if(!matches) break;
                }
                for(int j=0;j<height;++j) for(int i=0;i<width;++i) mask[a+i+chunk_edge*(b+j)]=air;
                auto point=[&](int du,int dv) {
                    int p[3]{}; p[axis]=slice+(dir>0?1:0); p[u]=a+du; p[v]=b+dv;
                    return MeshPoint{p[0],p[1],p[2]};
                };
                MeshQuad quad{}; quad.material=material; quad.axis=axis; quad.direction=dir;
                if(dir>0) quad.corners={point(0,0),point(width,0),point(width,height),point(0,height)};
                else quad.corners={point(0,0),point(0,height),point(width,height),point(width,0)};
                result.push_back(quad);
            }
        }
    }
    return result;
}
}
