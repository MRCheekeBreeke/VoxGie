#include "voxgie/entity_mesh.hpp"
#include "voxgie/ambient.hpp"
#include <algorithm>
namespace voxgie {
EntityMesh mesh_entity(const EntityReplica& entity) {
    EntityMesh result;
    const auto& cells=entity.cells();
    // Replica validation guarantees at least one connected cell, so all offsets
    // from any anchor fit in +/- max_voxels and hence in MeshPoint's int.
    result.anchor=cells.begin()->first;
    auto query=[&](Vec3 p)->Voxel {auto i=cells.find(p);return i==cells.end()?Voxel(air):i->second;};
    result.quads.reserve(cells.size()*3);
    for(const auto& [cell,material]:cells) for(int axis=0;axis<3;++axis) for(int dir:{-1,1}) {
        Vec3 adjacent=cell;
        if(axis==0)adjacent.x+=dir;else if(axis==1)adjacent.y+=dir;else adjacent.z+=dir;
        if(query(adjacent)!=air)continue;
        const int u=(axis+1)%3,v=(axis+2)%3;
        int pos[]={int(cell.x-result.anchor.x),int(cell.y-result.anchor.y),int(cell.z-result.anchor.z)};
        auto point=[&](int du,int dv) {
            int p[]={pos[0],pos[1],pos[2]};p[axis]+=(dir>0);p[u]+=du;p[v]+=dv;
            return MeshPoint{p[0],p[1],p[2]};
        };
        auto shade=ambient_corners(cell,axis,dir,query);
        MeshQuad q{};q.material=material;q.axis=axis;q.direction=dir;
        if(dir>0) {q.corners={point(0,0),point(1,0),point(1,1),point(0,1)};q.ambient=shade;}
        else {q.corners={point(0,0),point(0,1),point(1,1),point(1,0)};q.ambient={shade[0],shade[3],shade[2],shade[1]};}
        result.quads.push_back(q);
    }
    return result;
}
}
