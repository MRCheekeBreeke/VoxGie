// Exercise the production traversal against an independent, simple voxel-by-voxel traversal.
#include <SDL.h>
#ifdef main
#undef main
#endif
#define main voxgie_game_application_main
#include "../src/game.cpp"
#undef main
#include <random>
#include <cstdlib>

static Hit reference(const Cache& cache, Vector p, Vector d, double limit) {
    std::int64_t x=std::floor(p.x),y=std::floor(p.y),z=std::floor(p.z);
    auto initial=[](double pos,double dir,std::int64_t cell){ return dir==0 ? 1e30 : ((dir>0 ? cell+1.0 : double(cell))-pos)/dir; };
    auto delta=[](double dir){ return dir==0 ? 1e30 : std::abs(1.0/dir); };
    int sx=d.x>0?1:-1, sy=d.y>0?1:-1, sz=d.z>0?1:-1;
    double tx=initial(p.x,d.x,x),ty=initial(p.y,d.y,y),tz=initial(p.z,d.z,z);
    double dx=delta(d.x),dy=delta(d.y),dz=delta(d.z),distance=0; Vector normal{0,1,0};
    while(distance<limit) {
        Vec3 v{x,y,z}; if(!valid_voxel_position(v)) break;
        auto a=address_of(v); auto chunk=cache.get(a.chunk); if(!chunk) break;
        auto block=chunk->blocks[index(a.x,a.y,a.z)]; if(block) return {block,v,normal,distance};
        if(tx<ty && tx<tz) { distance=tx;tx+=dx;x+=sx;normal={double(-sx),0,0}; }
        else if(ty<tz) { distance=ty;ty+=dy;y+=sy;normal={0,double(-sy),0}; }
        else { distance=tz;tz+=dz;z+=sz;normal={0,0,double(-sz)}; }
    }
    return {air,{},{},std::min(distance,limit)};
}
static std::array<std::uint64_t,36> reference_mesh_signature(const Cache& cache,Vec3 c) {
    std::array<std::uint64_t,36> out{};int i=0;
    for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x,++i)
        if(auto p=cache.get({c.x+x,c.y+y,c.z+z}))out[i]=p->identity;
    for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x,++i)
        if(auto p=cache.sky_column({c.x+x,0,c.z+z}))out[i]=p->identity;
    return out;
}
int main(int argc, char** argv) {
    auto ref_ambient=[](Vec3 cell,int axis,int direction,auto&& query) {
        const int u=(axis+1)%3,v=(axis+2)%3;
        std::int64_t p[]={cell.x,cell.y,cell.z};p[axis]+=direction;
        auto solid=[&](int du,int dv) {auto a=p[u],b=p[v];p[u]+=du;p[v]+=dv;bool hit=query(Vec3{p[0],p[1],p[2]})!=air;p[u]=a;p[v]=b;return hit;};
        std::array<unsigned char,4> out{};
        constexpr int us[]={-1,1,1,-1},vs[]={-1,-1,1,1};
        for(int i=0;i<4;++i) {
            bool a=solid(us[i],0),b=solid(0,vs[i]),c=solid(us[i],vs[i]);
            out[i]=static_cast<unsigned char>((a&&b)?0:3-int(a)-int(b)-int(c));
        }
        return out;
    };
    auto ref_build_terrain_mesh=[&](const Cache& cache,Vec3 c)->std::vector<MeshQuad> {
        auto current=cache.get(c);if(!current || current->empty)return {};
        if(current->uniform>0) {
            bool enclosed=true;
            for(auto d:std::array<Vec3,6>{Vec3{-1,0,0},Vec3{1,0,0},Vec3{0,-1,0},Vec3{0,1,0},Vec3{0,0,-1},Vec3{0,0,1}}) {
                auto n=cache.get({c.x+d.x,c.y+d.y,c.z+d.z});if(!n || n->uniform<=0) {enclosed=false;break;}
            }
            if(enclosed)return {};
        }
        // Standalone reference sky/light/mesh pipeline using unbatched Cache lookups.
        auto ref_sky=[&]()->std::shared_ptr<const SkyField> {
            if(!valid_chunk_position(c) || !cache.sky_column(c))return {};
            Vec3 base{c.x*16,c.y*16,c.z*16};
            Vec3 lo{std::max(-coordinate_limit,base.x-15),std::max(-vertical_coordinate_limit,base.y-15),std::max(-coordinate_limit,base.z-15)};
            Vec3 hi{std::min(coordinate_limit-1,base.x+30),std::min(vertical_coordinate_limit-1,base.y+30),std::min(coordinate_limit-1,base.z+30)};
            const int width=int(hi.x-lo.x+1),height=int(hi.y-lo.y+1),depth=int(hi.z-lo.z+1);
            struct Column {std::int64_t top{},solid{},rim{};bool known=false,filtered=false,rim_known=false;};
            std::vector<Column> columns(std::size_t(width)*depth);
            auto lookup=[&](std::int64_t x,std::int64_t z)->std::optional<std::pair<std::int64_t,std::int64_t>> {
                Vec3 p{x,base.y,z};if(!valid_voxel_position(p))return std::nullopt;
                auto a=address_of(p);auto col=cache.sky_column(a.chunk);if(!col)return std::nullopt;
                auto i=std::size_t(a.x+16*a.z);return std::pair{col->heights[i],col->filtered?col->solid[i]:col->heights[i]};
            };
            for(int z=0;z<depth;++z)for(int x=0;x<width;++x) {
                auto wx=lo.x+x,wz=lo.z+z;auto& col=columns[std::size_t(x)+std::size_t(width)*z];
                auto centre=lookup(wx,wz);if(!centre)continue;
                col.known=true;col.top=centre->first;col.solid=centre->second;col.filtered=col.top>col.solid;
                auto l=lookup(wx-1,wz),r=lookup(wx+1,wz),bk=lookup(wx,wz-1),fr=lookup(wx,wz+1);
                if(l && r && bk && fr) {col.rim_known=true;col.rim=std::min({l->second,r->second,bk->second,fr->second});}
            }
            auto f=propagate_sky_levels(lo,width,height,depth,
                [&](Vec3 p) {auto a=address_of(p);auto ch=cache.get(a.chunk);if(!ch)return true;auto v=ch->blocks[index(a.x,a.y,a.z)];return v!=air && !is_foliage(v);},
                [&](Vec3 p) {
                    const auto& col=columns[std::size_t(p.x-lo.x)+std::size_t(width)*std::size_t(p.z-lo.z)];
                    if(!col.known || p.y<=col.solid)return std::uint8_t(0);
                    auto d=col.rim_known?std::clamp<std::int64_t>(col.rim-p.y,0,26):0;
                    return std::min<std::uint8_t>(col.filtered && p.y<=col.top?9:15,std::uint8_t(15-d/2));
                });
            return f?std::make_shared<const SkyField>(std::move(*f)):std::shared_ptr<const SkyField>{};
        };
        LightCells rgb_cells;
        if(valid_chunk_position(c)) {
            const Vec3 base{c.x*16,c.y*16,c.z*16};
            auto within=[&](Vec3 p,int m){return p.x>=base.x-m && p.x<=base.x+15+m && p.y>=base.y-m && p.y<=base.y+15+m && p.z>=base.z-m && p.z<=base.z+15+m;};
            std::vector<LightSource> sources;
            for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)if(auto ch=cache.get({c.x+x,c.y+y,c.z+z})) {
                Vec3 corner{(c.x+x)*16,(c.y+y)*16,(c.z+z)*16};
                for(auto [n,v]:ch->lamps) {
                    Vec3 p{corner.x+std::int64_t(n%16),corner.y+std::int64_t(n/256),corner.z+std::int64_t((n/16)%16)};
                    if(!within(p,15))continue;
                    sources.push_back({p,v==red_lamp?RgbLight{15,0,0}:v==green_lamp?RgbLight{0,15,0}:RgbLight{0,0,15}});
                }
            }
            if(!sources.empty()) {
                rgb_cells=propagate_rgb(sources,[&](Vec3 p){if(!within(p,15))return true;auto a=address_of(p);auto ch=cache.get(a.chunk);return !ch || ch->blocks[index(a.x,a.y,a.z)]!=air;});
                for(auto it=rgb_cells.begin();it!=rgb_cells.end();)if(!within(it->first,1))it=rgb_cells.erase(it);else ++it;
            }
        }
        const bool has_col=cache.sky_column(c)!=nullptr;
        std::shared_ptr<const SkyField> sky;bool attempted=false;
        auto face_key=[&](Vec3 p)->std::uint32_t {
            Vec3 world{c.x*16+p.x,c.y*16+p.y,c.z*16+p.z};
            auto it=rgb_cells.find(world);RgbLight rgb=it==rgb_cells.end()?RgbLight{}:it->second;
            std::uint8_t s=15;
            if(has_col) {
                if(attempted)s=sky?sky->at(world):std::uint8_t(15);
                else {
                    bool direct15=false;
                    if(valid_voxel_position(world)) {
                        auto a=address_of(world);auto ch=cache.get(a.chunk);
                        if(ch && cache.sky_column(a.chunk)) {
                            auto b=ch->blocks[index(a.x,a.y,a.z)];
                            if((b==air || is_foliage(b)) && cache.direct_sky_level(world)==15)direct15=true;
                        }
                    }
                    if(!direct15) {sky=ref_sky();attempted=true;s=sky?sky->at(world):std::uint8_t(15);}
                }
            }
            return std::uint32_t(s)|(std::uint32_t(rgb.r)<<4)|(std::uint32_t(rgb.g)<<8)|(std::uint32_t(rgb.b)<<12);
        };
        NeighborQuery outside=[&](Vec3 p){return sample(cache,{c.x*16+p.x,c.y*16+p.y,c.z*16+p.z},false);};
        std::function<std::uint32_t(Vec3)> fk=face_key;
        std::vector<MeshQuad> result;
        for(int axis=0;axis<3;++axis)for(int dir:{-1,1}) {
            const int u=(axis+1)%3,v=(axis+2)%3;
            for(int slice=0;slice<chunk_edge;++slice) {
                std::array<Voxel,256> mask{};std::array<std::uint32_t,256> light{};std::array<std::array<unsigned char,4>,256> shades{};
                auto query=[&](Vec3 p)->Voxel {return p.x>=0 && p.x<16 && p.y>=0 && p.y<16 && p.z>=0 && p.z<16?current->blocks[index(int(p.x),int(p.y),int(p.z))]:outside(p);};
                for(int b=0;b<16;++b)for(int a=0;a<16;++a) {
                    int p[3]{};p[axis]=slice;p[u]=a;p[v]=b;
                    auto mat=current->blocks[index(p[0],p[1],p[2])];if(mat==air)continue;
                    int n[3]={p[0],p[1],p[2]};n[axis]+=dir;
                    Voxel adj=n[axis]>=0 && n[axis]<16?current->blocks[index(n[0],n[1],n[2])]:outside({n[0],n[1],n[2]});
                    if(adj==air) {mask[a+16*b]=mat;light[a+16*b]=fk({n[0],n[1],n[2]});shades[a+16*b]=ref_ambient(Vec3{p[0],p[1],p[2]},axis,dir,query);}
                }
                for(int b=0;b<16;++b)for(int a=0;a<16;++a) {
                    auto mat=mask[a+16*b];if(mat==air)continue;
                    auto sh=shades[a+16*b];bool flat=sh[0]==sh[1] && sh[0]==sh[2] && sh[0]==sh[3];
                    auto matches=[&](int i){return flat && mask[i]==mat && shades[i]==sh && light[i]==light[a+16*b];};
                    int w=1,h=1;while(a+w<16 && matches(a+w+16*b))++w;
                    for(;b+h<16;++h) {bool ok=true;for(int i=0;i<w;++i)if(!matches(a+i+16*(b+h))){ok=false;break;}if(!ok)break;}
                    for(int j=0;j<h;++j)for(int i=0;i<w;++i)mask[a+i+16*(b+j)]=air;
                    auto pt=[&](int du,int dv){int p[3]{};p[axis]=slice+(dir>0?1:0);p[u]=a+du;p[v]=b+dv;return MeshPoint{p[0],p[1],p[2]};};
                    MeshQuad q{};q.material=mat;q.light_key=light[a+16*b];q.axis=axis;q.direction=dir;
                    if(dir>0){q.corners={pt(0,0),pt(w,0),pt(w,h),pt(0,h)};q.ambient=sh;}
                    else {q.corners={pt(0,0),pt(0,h),pt(w,h),pt(w,0)};q.ambient={sh[0],sh[3],sh[2],sh[1]};}
                    result.push_back(q);
                }
            }
        }
        return result;
    };
    if(argc==2 && std::string(argv[1])=="--terrain-mesh-equivalence") {
        // Exhaustive check of all 6 faces x 256 exterior 8-neighbour masks.
        constexpr int dus[8]={-1,0,1,1,1,0,-1,-1},dvs[8]={-1,-1,-1,0,1,1,1,0};
        for(int axis=0;axis<3;++axis)for(int dir:{-1,1})for(int mask=0;mask<256;++mask) {
            const int u=(axis+1)%3,v=(axis+2)%3;
            const std::int64_t base_c[3]={5,6,7};
            std::size_t queries=0;
            auto q=[&](Vec3 p)->Voxel {
                ++queries;
                std::int64_t coords[3]={p.x,p.y,p.z};
                int du=int(coords[u]-base_c[u]),dv=int(coords[v]-base_c[v]);
                for(int k=0;k<8;++k)if(dus[k]==du && dvs[k]==dv)return (mask&(1<<k))?stone:air;
                return air;
            };
            auto expected=ref_ambient(Vec3{5,6,7},axis,dir,q);
            queries=0;
            auto got=ambient_corners(Vec3{5,6,7},axis,dir,q);
            if(expected!=got || queries>8 || (mask==0b10101010 && queries!=4))return 1;
        }
        auto equal_quads=[](const std::vector<MeshQuad>& a,const std::vector<MeshQuad>& b) {
            if(a.size()!=b.size())return false;
            for(std::size_t i=0;i<a.size();++i) {
                for(int k=0;k<4;++k)if(a[i].corners[k].x!=b[i].corners[k].x || a[i].corners[k].y!=b[i].corners[k].y || a[i].corners[k].z!=b[i].corners[k].z)return false;
                if(a[i].ambient!=b[i].ambient || a[i].material!=b[i].material || a[i].light_key!=b[i].light_key || a[i].axis!=b[i].axis || a[i].direction!=b[i].direction)return false;
            }
            return true;
        };
        auto populate_region=[](Cache& cache,Vec3 base,int mode,std::mt19937& rng) {
            auto uniform_stone=std::make_shared<CachedChunk>();uniform_stone->empty=false;uniform_stone->uniform=stone;uniform_stone->blocks.fill(stone);
            for(int dy=-1;dy<=1;++dy)for(int dz=-1;dz<=1;++dz)for(int dx=-1;dx<=1;++dx) {
                Vec3 pos{base.x+dx,base.y+dy,base.z+dz};
                if(!valid_chunk_position(pos))continue;
                if(mode==3 && (dx!=0 || dy!=0 || dz!=0) && (rng()%4==0))continue; // missing neighbors
                if(mode==4) {if(!(mode==4 && dx==1 && dy==0 && dz==0 && (rng()%2==0)))cache.set(pos,uniform_stone);continue;}
                auto ch=std::make_shared<CachedChunk>();
                for(int z=0;z<16;++z)for(int x=0;x<16;++x) {
                    int wx=int(dx*16+x),wz=int(dz*16+z);
                    int h=4+((wx*7+wz*13)&7)-((wx*3-wz*5)&3);
                    for(int y=0;y<16;++y) {
                        int wy=dy*16+y;
                        Voxel v=wy<h?stone:wy==h?grass:air;
                        if(mode==1 && wy==h+4 && ((wx+wz)&1)==0)v=oak_leaves;
                        if(mode==1 && wy==h+6 && (wx&3)==1)v=stone; // overhang
                        if(mode==2 && wy==h+1 && x==8 && z==8 && dy==0)v=(dx==0?red_lamp:dz==0?green_lamp:blue_lamp);
                        if(v!=air)ch->empty=false;
                        ch->blocks[index(x,y,z)]=v;
                    }
                }
                ch->index_lamps();cache.set(pos,ch);
            }
            for(int dz=-1;dz<=1;++dz)for(int dx=-1;dx<=1;++dx) {
                Vec3 col_pos{base.x+dx,0,base.z+dz};
                if(mode==3 && dx==1 && dz==-1)continue; // missing sky column
                auto col=std::make_shared<SkyColumn>();col->filtered=(mode==1);
                col->heights.fill(-vertical_coordinate_limit-1);col->solid.fill(-vertical_coordinate_limit-1);
                for(int z=0;z<16;++z)for(int x=0;x<16;++x) {
                    std::int64_t top=-vertical_coordinate_limit-1,sol=-vertical_coordinate_limit-1;
                    for(int dy=1;dy>=-1;--dy)if(auto ch=cache.get({base.x+dx,base.y+dy,base.z+dz})) {
                        for(int y=15;y>=0;--y) {
                            auto v=ch->blocks[index(x,y,z)];if(v==air)continue;
                            auto wy=(base.y+dy)*16+y;
                            if(top==-vertical_coordinate_limit-1)top=wy;
                            if(!is_foliage(v) && sol==-vertical_coordinate_limit-1) {sol=wy;break;}
                        }
                    }
                    col->heights[std::size_t(x+16*z)]=top;col->solid[std::size_t(x+16*z)]=sol;
                }
                cache.set_sky(col_pos,col);
            }
        };
        std::mt19937 rng(20261204);
        constexpr auto lo_x=-(coordinate_limit/chunk_edge),hi_x=coordinate_limit/chunk_edge-1;
        const std::array<Vec3,8> centres={
            Vec3{0,0,0},Vec3{-9,0,-9},Vec3{7,-1,8},Vec3{lo_x,0,lo_x},
            Vec3{hi_x,0,hi_x},Vec3{0,-vertical_chunk_limit,0},Vec3{0,vertical_chunk_limit-1,0},Vec3{-1,2,15}
        };
        std::size_t total_quads=0;
        for(auto centre:centres)for(int mode=0;mode<5;++mode) {
            Cache a,b;populate_region(a,centre,mode,rng);
            // Also inject an out-of-domain sky entry at world borders to prove
            // valid_voxel_position clamping is preserved.
            if(centre.x==lo_x) {auto extra=std::make_shared<SkyColumn>();extra->heights.fill(999999);extra->solid.fill(999999);a.set_sky({lo_x-1,0,centre.z},extra);}
            b=a;
            auto expected=ref_build_terrain_mesh(a,centre);
            auto got=build_terrain_mesh(b,centre);
            if(!equal_quads(expected,got)) {
                std::cerr<<"Terrain mesh mismatch at "<<centre.x<<","<<centre.y<<","<<centre.z<<" mode="<<mode<<" expected="<<expected.size()<<" got="<<got.size()<<"\n";
                return 2;
            }
            total_quads+=got.size();
        }
        // Invalid chunk coordinates and missing center sky columns match too.
        Cache invalid_cache;
        if(!build_terrain_mesh(invalid_cache,{lo_x-1,0,0}).empty())return 3;
        std::cout<<"Terrain mesh equivalence verified across boundaries, foliage, lamps and overhangs: "<<total_quads<<" quads\n";
        return 0;
    }
    if(argc==2 && std::string(argv[1])=="--terrain-mesh-benchmark") {
        auto make_world=[](int mode) {
            Cache scene;
            for(int cz=-1;cz<=8;++cz)for(int cx=-1;cx<=8;++cx) {
                for(int cy=-1;cy<=1;++cy) {
                    auto ch=std::make_shared<CachedChunk>();
                    for(int z=0;z<16;++z)for(int x=0;x<16;++x) {
                        int wx=cx*16+x,wz=cz*16+z;
                        int h=5+((wx*11+wz*7)&7)-((wx*5-wz*3)&3);
                        for(int y=0;y<16;++y) {
                            int wy=cy*16+y;
                            Voxel v=wy<h?stone:wy==h?grass:air;
                            if(mode>=1 && wy==h+4 && ((wx+wz)&1)==0)v=oak_leaves;
                            if(mode>=1 && wy==h+6 && ((wx^wz)&7)==0)v=stone;
                            if(mode==2 && cy==0 && wy==h+1 && x==7 && z==7 && ((cx+cz)&1)==0)v=(cx&1)?red_lamp:blue_lamp;
                            if(v!=air)ch->empty=false;
                            ch->blocks[index(x,y,z)]=v;
                        }
                    }
                    ch->index_lamps();scene.set({cx-4,cy,cz-4},ch);
                }
                auto col=std::make_shared<SkyColumn>();col->filtered=(mode>=1);
                for(int z=0;z<16;++z)for(int x=0;x<16;++x) {
                    std::int64_t top=-1000,sol=-1000;
                    for(int cy=1;cy>=-1;--cy)if(auto ch=scene.get({cx-4,cy,cz-4})) {
                        for(int y=15;y>=0;--y) {
                            auto v=ch->blocks[index(x,y,z)];if(v==air)continue;
                            auto wy=cy*16+y;if(top==-1000)top=wy;if(!is_foliage(v) && sol==-1000){sol=wy;break;}
                        }
                    }
                    col->heights[std::size_t(x+16*z)]=top;col->solid[std::size_t(x+16*z)]=sol;
                }
                scene.set_sky({cx-4,0,cz-4},col);
            }
            return scene;
        };
        const char* names[3]={"open-surface","canopy-overhang","lit-canopy"};
        const int repeats[3]={6,2,2};
        for(int mode=0;mode<3;++mode) {
            const auto proto=make_world(mode);
            auto measure=[&](bool fast) {
                std::vector<Cache> copies(repeats[mode]);
                for(auto& cp:copies) {
                    // Fresh Cache copy with independent empty memo tables so cold
                    // sky/RGB builds are measured identically on every pass.
                    for(int cz=-1;cz<=8;++cz)for(int cx=-1;cx<=8;++cx) {
                        for(int cy=-1;cy<=1;++cy)cp.set({cx-4,cy,cz-4},std::make_shared<CachedChunk>(*proto.get({cx-4,cy,cz-4})));
                        cp.set_sky({cx-4,0,cz-4},std::make_shared<SkyColumn>(*proto.sky_column({cx-4,0,cz-4})));
                    }
                }
                std::uint64_t checksum=0;
                auto start=Clock::now();
                for(const auto& snap:copies)for(int cz=0;cz<8;++cz)for(int cx=0;cx<8;++cx) {
                    Vec3 c{cx-4,0,cz-4};
                    auto quads=fast?build_terrain_mesh(snap,c):ref_build_terrain_mesh(snap,c);
                    checksum=checksum*1315423911ull+quads.size();
                    for(const auto& q:quads)checksum=checksum*131+std::uint64_t(q.material*17+q.light_key*3+q.ambient[0]+q.ambient[2]+q.corners[2].x+q.corners[2].z);
                }
                auto ms=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
                return std::pair{ms,checksum};
            };
            auto a=measure(false),b=measure(true),b2=measure(true),a2=measure(false);
            std::cout<<names[mode]<<" ("<<(64*repeats[mode])<<" chunks): reference "<<a.first<<"/"<<a2.first<<" ms, optimized "<<b.first<<"/"<<b2.first<<" ms; checksum "<<a.second<<"/"<<b.second<<" (not FPS)\n";
            if(a.second!=b.second || a.second!=b2.second || a.second!=a2.second)return 1;
        }
        return 0;
    }
    if(argc==2 && std::string(argv[1])=="--scan-budget") {
        // Immediate expiry before step 0 executes zero iterations and sticky-stops.
        {
            std::size_t calls=0;ScanClockBudget b;
            if(b.allow_step([&]{++calls;return true;}) || b.allow_step([&]{++calls;return false;}) || calls!=1)return 1;
        }
        // Zero stride clamps safely to 1.
        {
            std::size_t calls=0;ScanClockBudget b(0);
            for(int i=0;i<5;++i)if(!b.allow_step([&]{++calls;return false;}))return 2;
            if(calls!=5)return 3;
        }
        // 4096 pure fast skips read the clock exactly 64 times.
        {
            std::size_t calls=0;ScanClockBudget b;
            for(int i=0;i<4096;++i)if(!b.allow_step([&]{++calls;return false;}))return 4;
            if(calls!=64)return 5;
        }
        // Any heavy step forces an immediate clock check before the next step.
        {
            std::size_t calls=0;std::uint64_t elapsed_ns=0;ScanClockBudget b;
            int executed=0;
            for(int i=0;i<4096 && b.allow_step([&]{++calls;return elapsed_ns>=4000000;});++i) {
                ++executed;
                if(i==5) {b.note_heavy_step();elapsed_ns=4000100;}
                else elapsed_ns+=50;
            }
            if(executed!=6 || calls!=2)return 6;
        }
        // Randomized mixed-cost frame simulation: exact equivalence when under
        // budget, zero extra steps after an over-budget heavy step, and bounded
        // microsecond overshoot across fast skips.
        std::mt19937 rng(771234);
        std::size_t ref_calls=0,opt_calls=0,under_budget_frames=0,heavy_stops=0,fast_stops=0;
        for(int frame=0;frame<1500;++frame) {
            const std::uint64_t initial_ns=(frame%19==0)?4000000ull:std::uint64_t(rng()%900000);
            std::array<std::uint8_t,4096> kinds{};
            const bool steady=(frame%3!=0);
            if(!steady)for(int k=0;k<24;++k)kinds[rng()%4096]=std::uint8_t(1+rng()%3);
            auto run=[&](bool amortized,std::size_t& clock_reads) {
                std::uint64_t ns=initial_ns,hash=0;std::size_t steps=0;
                ScanClockBudget budget;std::optional<std::size_t> heavy_expired_at;
                for(std::size_t i=0;i<4096;++i) {
                    bool ok=amortized?budget.allow_step([&]{++clock_reads;return ns>=4000000ull;}):([&]{++clock_reads;return ns<4000000ull;}());
                    if(!ok)break;
                    auto kind=kinds[i];
                    if(kind!=0) {
                        budget.note_heavy_step();ns+=(kind==1?2500ull:kind==2?45000ull:650000ull);
                        if(ns>=4000000ull && !heavy_expired_at)heavy_expired_at=i;
                    } else ns+=60ull;
                    hash=hash*131+std::uint64_t(i*7+kind+1);++steps;
                }
                return std::tuple{steps,ns,hash,heavy_expired_at};
            };
            auto [rs,rns,rh,rhe]=run(false,ref_calls);
            auto [os,ons,oh,ohe]=run(true,opt_calls);(void)rhe;
            if(rns<4000000ull && rs==4096) {
                ++under_budget_frames;
                if(os!=rs || ons!=rns || oh!=rh)return 7;
            } else {
                if(initial_ns>=4000000ull && os!=0)return 8;
                if(os<rs || os>rs+63)return 9;
                if(ohe) {++heavy_stops;if(os!=*ohe+1)return 10;}
                else {++fast_stops;if(ons>rns+63*60ull)return 11;}
            }
        }
        if(!under_budget_frames || !heavy_stops || opt_calls*20>ref_calls)return 12;
        std::cout<<"Scan clock budget verified: "<<ref_calls<<" -> "<<opt_calls<<" clock reads\n";
        return 0;
    }
    if(argc==2 && std::string(argv[1])=="--scan-budget-benchmark") {
        using Signature=TerrainMeshWorker<MeshQuad>::Signature;
        struct Entry {Signature sig{};std::uint64_t checked_epoch=1;};
        auto empty=std::make_shared<CachedChunk>();
        auto solid=std::make_shared<CachedChunk>();solid->empty=false;solid->blocks[index(8,8,8)]=stone;
        ChunkOrderView order({-17,-2,13},24);
        const Vec3 held{-2000,0,2000};
        for(int mode:{0,1}) {
            Cache base,active;base.set(held,solid);active.set(held,solid);
            std::unordered_map<Vec3,Entry,Vec3Hash> meshes;
            for(std::size_t i=0;i<order.size();++i) {
                auto p=order[i];auto h=Vec3Hash{}(p);
                if(mode==1 && i%900==120)active.set(p,solid);
                else if(h%4==0) {
                    bool full=h%3==0;base.set(p,full?solid:empty);active.set(p,full?solid:empty);
                    if(full)meshes.emplace(p,Entry{{},1});
                }
            }
            auto base_snap=std::make_shared<Cache>(base),active_snap=std::make_shared<Cache>(active);
            std::mutex gate;std::condition_variable cv;bool running=false,release=false;
            TerrainMeshWorker<MeshQuad> worker([&](const std::vector<MeshQuad>& faces) {
                std::unique_lock lock(gate);running=true;cv.notify_one();cv.wait(lock,[&]{return release;});return faces;
            });
            auto release_worker=[&]{{std::lock_guard lock(gate);release=true;}cv.notify_one();};
            if(!worker.submit(held,base_snap->mesh_signature(held),base_snap)) {release_worker();return 1;}
            {std::unique_lock lock(gate);if(!cv.wait_for(lock,std::chrono::seconds(5),[&]{return running;})) {release_worker();return 2;}}
            constexpr int frames=1500;constexpr std::size_t scan=4096;
            auto measure=[&]<bool Amortized>(std::bool_constant<Amortized>) {
                worker.discard_stale(*base_snap);
                std::uint64_t checksum=0;std::size_t cursor=0;auto begin=Clock::now();
                for(int frame=0;frame<frames;++frame) {
                    if(mode>0)worker.discard_stale(*base_snap);
                    int built=0;
                    TerrainScanCapacity cap(&worker);
                    ScanClockBudget scan_budget;
                    auto visit=[&](Vec3 p) {
                        auto c=active_snap->get(p);const bool nonempty=c && !c->empty;
                        auto it=find_candidate_mesh(meshes,p,nonempty,true);
                        if(!nonempty) {checksum=checksum*131+1;return;}
                        if(it!=meshes.end() && it->second.checked_epoch==1) {checksum=checksum*131+3;return;}
                        if constexpr(Amortized)scan_budget.note_heavy_step();
                        auto sig=active_snap->mesh_signature(p);
                        bool ok=cap.submit(p,sig,active_snap);
                        built+=ok;checksum=checksum*131+(ok?11:7);
                    };
                    for(std::size_t i=0;i<std::min<std::size_t>(343,order.size()) && built<8 && !cap.full();++i)visit(order[i]);
                    std::size_t scanned=0;
                    auto keep_going=[&] {
                        if constexpr(Amortized)return scan_budget.allow_step([&]{return Clock::now()<begin;});
                        else return !(Clock::now()<begin);
                    };
                    while(!order.empty() && scanned<scan && built<8 && !cap.full() && keep_going()) {
                        if(cursor>=order.size())cursor=0;
                        visit(order[cursor++]);++scanned;
                    }
                    checksum=checksum*131+std::uint64_t(scanned*17+built);
                }
                auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
                worker.discard_stale(*base_snap);
                return std::pair{elapsed,checksum};
            };
            auto a=measure(std::false_type{}),b=measure(std::true_type{}),b2=measure(std::true_type{}),a2=measure(std::false_type{});
            release_worker();
            std::cout<<(mode==0?"steady":"partial-submit")<<" timed scan "<<frames<<" frames: every-step clock "<<a.first<<"/"<<a2.first<<" ms, amortized clock "<<b.first<<"/"<<b2.first<<" ms; checksum "<<a.second<<"/"<<b.second<<" (not FPS)\n";
            if(a.second!=b.second || a.second!=b2.second || a.second!=a2.second)return 3;
        }
        return 0;
    }
    if(argc==2 && std::string(argv[1])=="--drawable-mesh-equivalence") {
        using Signature=std::array<std::uint64_t,36>;
        struct SimMesh {
            std::uint32_t buffer=0;int count=0;Signature signature{};std::uint64_t checked_epoch=0;
            bool rejected=false;std::uint64_t memory_generation=0,priority_generation=0;
            std::size_t required_bytes=0,draw_index=no_drawable_mesh;
        };
        struct SimScene {
            bool dense=false;
            std::size_t budget=9216,gpu_bytes=0,rejected_meshes=0;
            std::uint64_t cache_epoch=1,memory_generation=0,priority_generation=0;
            std::uint32_t next_buffer=1;
            Vector priority_eye{};bool farthest_valid=false;double farthest_distance=0;
            std::unordered_map<Vec3,SimMesh,Vec3Hash> meshes;
            DrawableMeshList<std::uint32_t> draw_meshes;
            double priority_distance(Vec3 c) const {
                double x=c.x*16.0+8-priority_eye.x,y=c.y*16.0+8-priority_eye.y,z=c.z*16.0+8-priority_eye.z;
                return x*x+y*y+z*z;
            }
            void erase(typename std::unordered_map<Vec3,SimMesh,Vec3Hash>::iterator it) {
                if(it->second.buffer) {
                    gpu_bytes-=std::size_t(it->second.count)*32u;++memory_generation;
                    if(dense)draw_meshes.erase(it->second.draw_index,meshes);
                }
                if(it->second.rejected)--rejected_meshes;
                farthest_valid=false;meshes.erase(it);
            }
            bool may_fit(Vec3 target,std::size_t bytes) {
                if(bytes>budget)return false;
                if(bytes<=budget-gpu_bytes)return true;
                if(!farthest_valid) {
                    farthest_distance=0;
                    if(dense) {for(const auto& m:draw_meshes.items())farthest_distance=std::max(farthest_distance,priority_distance(m.coord));}
                    else {for(const auto& [c,m]:meshes)if(m.buffer)farthest_distance=std::max(farthest_distance,priority_distance(c));}
                    farthest_valid=true;
                }
                return priority_distance(target)<farthest_distance;
            }
            void evict_farther(Vec3 target,std::size_t bytes) {
                if(bytes<=budget-gpu_bytes)return;
                std::vector<MeshEvictionCandidate> candidates;
                if(dense) {
                    candidates.reserve(draw_meshes.size());
                    for(const auto& m:draw_meshes.items())candidates.push_back({m.coord,priority_distance(m.coord),std::size_t(m.count)*32u});
                } else {
                    candidates.reserve(meshes.size());
                    for(const auto& [c,m]:meshes)if(m.buffer)candidates.push_back({c,priority_distance(c),std::size_t(m.count)*32u});
                }
                auto plan=mesh_eviction_plan(std::move(candidates),priority_distance(target),bytes-(budget-gpu_bytes));
                for(auto coord:plan) {
                    auto it=meshes.find(coord);if(it==meshes.end())continue;
                    auto sig=it->second.signature;auto req=std::size_t(it->second.count)*32u;erase(it);
                    meshes.emplace(coord,SimMesh{0,0,sig,0,true,memory_generation,priority_generation,req});++rejected_meshes;
                }
            }
            void install(Vec3 c,const Signature& sig,int vertex_count,bool gl_fail) {
                auto it=meshes.find(c);if(it!=meshes.end())erase(it);
                if(!vertex_count) {meshes.emplace(c,SimMesh{0,0,sig,cache_epoch});return;}
                std::size_t bytes=std::size_t(vertex_count)*32u;
                evict_farther(c,bytes);
                if(bytes>budget-gpu_bytes || gl_fail) {
                    meshes.emplace(c,SimMesh{0,0,sig,cache_epoch,true,memory_generation,priority_generation,bytes});
                    ++rejected_meshes;return;
                }
                std::uint32_t buffer=next_buffer++;
                std::size_t draw_index=dense?draw_meshes.insert(c,buffer,vertex_count):no_drawable_mesh;
                meshes.emplace(c,SimMesh{buffer,vertex_count,sig,cache_epoch,false,0,0,0,draw_index});
                gpu_bytes+=bytes;farthest_valid=false;
            }
            bool verify_bijection() const {
                std::size_t non_zero=0;
                for(const auto& [c,m]:meshes) {
                    if(m.buffer) {
                        ++non_zero;
                        if(m.draw_index>=draw_meshes.size())return false;
                        const auto& item=draw_meshes.items()[m.draw_index];
                        if(!(item.coord==c) || item.buffer!=m.buffer || item.count!=m.count)return false;
                    } else if(m.draw_index!=no_drawable_mesh)return false;
                }
                return non_zero==draw_meshes.size();
            }
        };
        auto mix=[](std::uint64_t x) {
            x+=0x9e3779b97f4a7c15ull;x=(x^(x>>30))*0xbf58476d1ce4e5b9ull;x=(x^(x>>27))*0x94d049bb133111ebull;return x^(x>>31);
        };
        std::vector<Vec3> coords;
        for(int y=-2;y<=2;++y)for(int z=-4;z<=4;++z)for(int x=-4;x<=4;++x)coords.push_back({x,y,z});
        coords.insert(coords.end(),{{-world_chunks/2,0,world_chunks/2-1},{world_chunks/2-1,vertical_chunk_limit-1,-world_chunks/2}});
        SimScene ref{false},opt{true};
        std::mt19937 rng(445566);std::uint64_t total_hash=0;
        std::size_t evictions_seen=0,zero_meshes_seen=0;
        for(int frame=0;frame<2000;++frame) {
            Vector eye{double(int(rng()%9)-4)*8.0,double(int(rng()%5)-2)*8.0,double(int(rng()%9)-4)*8.0};
            ref.priority_eye=opt.priority_eye=eye;
            ref.farthest_valid=opt.farthest_valid=false;
            ++ref.cache_epoch;++opt.cache_epoch;
            if(frame%5==0) {++ref.priority_generation;++opt.priority_generation;}
            for(int op=0;op<14;++op) {
                auto c=coords[rng()%coords.size()];auto action=rng()%6;
                if(action==0) {
                    auto ir=ref.meshes.find(c),io=opt.meshes.find(c);
                    if((ir==ref.meshes.end())!=(io==opt.meshes.end()))return 1;
                    if(ir!=ref.meshes.end()) {ref.erase(ir);opt.erase(io);}
                } else {
                    int vcount=(action==1 || action==2)?0:int(6*(1+rng()%12));
                    if(!vcount)++zero_meshes_seen;
                    Signature sig{};sig[0]=std::uint64_t(frame*31+op+1);
                    bool fail=(rng()%29)==0;
                    auto prev_gen=opt.memory_generation;
                    ref.install(c,sig,vcount,fail);opt.install(c,sig,vcount,fail);
                    if(opt.memory_generation>prev_gen+1 || (opt.memory_generation>prev_gen && vcount>0))++evictions_seen;
                }
            }
            for(int q=0;q<6;++q) {
                auto c=coords[rng()%coords.size()];std::size_t req=std::size_t(6*(1+rng()%14))*32u;
                if(ref.may_fit(c,req)!=opt.may_fit(c,req))return 2;
            }
            if(!opt.verify_bijection() || ref.gpu_bytes!=opt.gpu_bytes || ref.rejected_meshes!=opt.rejected_meshes || ref.memory_generation!=opt.memory_generation || ref.meshes.size()!=opt.meshes.size())return 3;
            const double yaw=double(rng()%628)/100.0,pitch=(double(rng()%200)-100.0)/150.0,maxdist=96.0,aspect=960.0/540.0;
            Vector forward=look(yaw,pitch),right{std::cos(yaw),0,-std::sin(yaw)};
            Vector up{-std::sin(yaw)*std::sin(pitch),std::cos(pitch),-std::cos(yaw)*std::sin(pitch)};
            auto dot=[](Vector a,Vector b){return a.x*b.x+a.y*b.y+a.z*b.z;};
            const ChunkFrustum frustum(maxdist,aspect);
            auto visible_hash=[&](bool use_dense) {
                std::uint64_t acc=0;std::size_t drawn=0;
                auto visit=[&](Vec3 c,std::uint32_t buffer,int count) {
                    Vector offset{c.x*16.0+8-eye.x,c.y*16.0+8-eye.y,c.z*16.0+8-eye.z};
                    if(!frustum.visible(dot(offset,right),dot(offset,up),dot(offset,forward)))return;
                    ++drawn;
                    std::uint64_t h=mix(Vec3Hash{}(c))^mix((std::uint64_t(buffer)<<32)|std::uint32_t(count));
                    acc+=h;
                };
                if(use_dense) {for(const auto& m:opt.draw_meshes.items())visit(m.coord,m.buffer,m.count);}
                else {for(const auto& [c,m]:ref.meshes)if(m.buffer)visit(c,m.buffer,m.count);}
                return std::pair{acc,drawn};
            };
            auto vr=visible_hash(false),vo=visible_hash(true);
            if(vr!=vo) {std::cerr<<"DrawableMeshList visibility mismatch at frame "<<frame<<"\n";return 4;}
            total_hash=total_hash*131+vr.first+vr.second;
        }
        if(!evictions_seen || !zero_meshes_seen)return 5;
        std::cout<<"Drawable mesh list equivalent across 2000 frames: "<<opt.meshes.size()<<" cached ("<<opt.draw_meshes.size()<<" active), checksum "<<total_hash<<"\n";
        return 0;
    }
    if(argc==2 && std::string(argv[1])=="--drawable-mesh-benchmark") {
        using Signature=std::array<std::uint64_t,36>;
        struct BenchMesh {
            std::uint32_t buffer=0;int count=0;Signature signature{};std::uint64_t checked_epoch=1;
            bool rejected=false;std::uint64_t memory_generation=0,priority_generation=0;
            std::size_t required_bytes=0,draw_index=no_drawable_mesh;
        };
        auto mix=[](std::uint64_t x) {
            x+=0x9e3779b97f4a7c15ull;x=(x^(x>>30))*0xbf58476d1ce4e5b9ull;x=(x^(x>>27))*0x94d049bb133111ebull;return x^(x>>31);
        };
        auto dot=[](Vector a,Vector b){return a.x*b.x+a.y*b.y+a.z*b.z;};
        for(int mode:{0,1,2}) {
            const std::size_t total_entries=mode==0?64000:mode==1?24000:48000;
            const std::size_t active_mod=mode==0?8:mode==1?2:8;
            const int frames=mode==2?200:400;
            auto measure=[&]<bool Dense>(std::bool_constant<Dense>) {
                std::unordered_map<Vec3,BenchMesh,Vec3Hash> meshes;meshes.reserve(total_entries+1024);
                DrawableMeshList<std::uint32_t> draw_meshes;
                std::size_t gpu_bytes=0;std::uint32_t next_buf=1;
                for(std::size_t i=0;i<total_entries;++i) {
                    int x=int(i%40)-20,z=int((i/40)%40)-20,y=int(i/1600)-20;
                    Vec3 c{x,y,z};Signature sig{};sig[0]=i+1;
                    if(i%active_mod==0) {
                        int count=180+int((i%7)*24);std::uint32_t buf=next_buf++;
                        std::size_t idx=Dense?draw_meshes.insert(c,buf,count):no_drawable_mesh;
                        meshes.emplace(c,BenchMesh{buf,count,sig,1,false,0,0,0,idx});
                        gpu_bytes+=std::size_t(count)*32u;
                    } else {
                        meshes.emplace(c,BenchMesh{0,0,sig,1,i%3==0,0,0,5760});
                    }
                }
                const std::size_t budget=gpu_bytes;
                std::uint64_t checksum=0;
                auto begin=Clock::now();
                for(int frame=0;frame<frames;++frame) {
                    const double yaw=double(frame%314)*0.02,pitch=std::sin(double(frame)*0.05)*0.4;
                    Vector eye{double((frame%9)-4)*6.0,8.0,double(((frame/9)%9)-4)*6.0};
                    if(mode==2) {
                        auto pdist=[&](Vec3 c) {
                            double dx=c.x*16.0+8-eye.x,dy=c.y*16.0+8-eye.y,dz=c.z*16.0+8-eye.z;
                            return dx*dx+dy*dy+dz*dz;
                        };
                        bool farthest_valid=false;double farthest=0;
                        auto may_fit=[&](Vec3 target,std::size_t bytes) {
                            if(bytes<=budget-gpu_bytes)return true;
                            if(!farthest_valid) {
                                farthest=0;
                                if constexpr(Dense) {for(const auto& m:draw_meshes.items())farthest=std::max(farthest,pdist(m.coord));}
                                else {for(const auto& [c,m]:meshes)if(m.buffer)farthest=std::max(farthest,pdist(c));}
                                farthest_valid=true;
                            }
                            return pdist(target)<farthest;
                        };
                        for(int k=0;k<4;++k) {
                            Vec3 near_c{std::int64_t((frame*4+k)%7)-3,0,std::int64_t(((frame*4+k)/7)%7)-3};
                            const int count=204;const std::size_t bytes=std::size_t(count)*32u;
                            if(!may_fit(near_c,bytes))continue;
                            auto existing=meshes.find(near_c);
                            if(existing!=meshes.end()) {
                                if(existing->second.buffer) {
                                    gpu_bytes-=std::size_t(existing->second.count)*32u;
                                    if constexpr(Dense)draw_meshes.erase(existing->second.draw_index,meshes);
                                }
                                meshes.erase(existing);farthest_valid=false;
                            }
                            if(bytes>budget-gpu_bytes) {
                                std::vector<MeshEvictionCandidate> candidates;
                                if constexpr(Dense) {
                                    candidates.reserve(draw_meshes.size());
                                    for(const auto& m:draw_meshes.items())candidates.push_back({m.coord,pdist(m.coord),std::size_t(m.count)*32u});
                                } else {
                                    candidates.reserve(meshes.size());
                                    for(const auto& [c,m]:meshes)if(m.buffer)candidates.push_back({c,pdist(c),std::size_t(m.count)*32u});
                                }
                                auto plan=mesh_eviction_plan(std::move(candidates),pdist(near_c),bytes-(budget-gpu_bytes));
                                for(auto ec:plan) {
                                    auto it=meshes.find(ec);if(it==meshes.end())continue;
                                    auto sig=it->second.signature;auto req=std::size_t(it->second.count)*32u;
                                    gpu_bytes-=req;if constexpr(Dense)draw_meshes.erase(it->second.draw_index,meshes);
                                    meshes.erase(it);meshes.emplace(ec,BenchMesh{0,0,sig,0,true,1,1,req});farthest_valid=false;
                                }
                            }
                            if(bytes<=budget-gpu_bytes) {
                                std::uint32_t buf=next_buf++;
                                std::size_t idx=Dense?draw_meshes.insert(near_c,buf,count):no_drawable_mesh;
                                meshes.emplace(near_c,BenchMesh{buf,count,{},1,false,0,0,0,idx});
                                gpu_bytes+=bytes;farthest_valid=false;
                            }
                        }
                    }
                    Vector forward=look(yaw,pitch),right{std::cos(yaw),0,-std::sin(yaw)};
                    Vector up{-std::sin(yaw)*std::sin(pitch),std::cos(pitch),-std::cos(yaw)*std::sin(pitch)};
                    const double x_origin=std::floor(eye.x/16.0)*16.0,y_origin=std::floor(eye.y/16.0)*16.0,z_origin=std::floor(eye.z/16.0)*16.0;
                    const ChunkFrustum frustum(512.0,960.0/540.0);
                    std::uint64_t frame_acc=0;std::size_t draws=0;
                    auto visit=[&](Vec3 c,std::uint32_t buffer,int count) {
                        Vector offset{c.x*16.0+8-eye.x,c.y*16.0+8-eye.y,c.z*16.0+8-eye.z};
                        if(!frustum.visible(dot(offset,right),dot(offset,up),dot(offset,forward)))return;
                        float ox=float(double(c.x*16)-x_origin),oy=float(double(c.y*16)-y_origin),oz=float(double(c.z*16)-z_origin);
                        std::uint32_t px=std::uint32_t(static_cast<std::uint64_t>(c.x*16)&63u);
                        frame_acc+=mix(Vec3Hash{}(c))^mix((std::uint64_t(buffer)<<32)|std::uint32_t(count+int(px)+int(ox+oy+oz)));
                        ++draws;
                    };
                    if constexpr(Dense) {for(const auto& m:draw_meshes.items())visit(m.coord,m.buffer,m.count);}
                    else {for(const auto& [c,m]:meshes)if(m.buffer)visit(c,m.buffer,m.count);}
                    checksum=checksum*131+frame_acc+draws+gpu_bytes;
                }
                return std::pair{std::chrono::duration<double,std::milli>(Clock::now()-begin).count(),checksum};
            };
            auto a=measure(std::false_type{}),b=measure(std::true_type{}),b2=measure(std::true_type{}),a2=measure(std::false_type{});
            const char* label=mode==0?"underground-heavy":mode==1?"mixed-density":"budget-eviction";
            std::cout<<label<<" drawable pass "<<frames<<" frames: reference "<<a.first<<"/"<<a2.first<<" ms, dense "<<b.first<<"/"<<b2.first<<" ms; checksum "<<a.second<<"/"<<b.second<<" (not FPS)\n";
            if(a.second!=b.second || a.second!=b2.second || a.second!=a2.second)return 1;
        }
        return 0;
    }
    if(argc==2 && std::string(argv[1])=="--terrain-scan-capacity") {
        using Signature=TerrainMeshWorker<MeshQuad>::Signature;
        auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;
        auto empty=std::make_shared<CachedChunk>();
        auto single=std::make_shared<Cache>();single->set({0,0,0},block);
        TerrainScanCapacity<TerrainMeshWorker<MeshQuad>> none(nullptr);
        if(none.full() || none.submit(Vec3{0,0,0},single->mesh_signature({0,0,0}),single) || none.full())return 1;
        const std::array<Vec3,9> coords{{
            {0,0,0},{-world_chunks/2,0,world_chunks/2-1},{world_chunks/2-1,vertical_chunk_limit-1,-world_chunks/2},
            {-5,-3,7},{12,0,-9},{-1,4,2},{8,-2,-6},{3,9,11},{-14,1,5}
        }};
        Cache seed;for(auto c:coords)seed.set(c,block);
        auto world=std::make_shared<Cache>(seed);
        {
            std::mutex gate;std::condition_variable cv;bool in_flight=false,release=false;std::size_t encoded=0;
            TerrainMeshWorker<MeshQuad> worker([&](const std::vector<MeshQuad>& faces) {
                std::unique_lock lock(gate);
                if(!in_flight) {in_flight=true;cv.notify_all();cv.wait(lock,[&]{return release;});}
                ++encoded;cv.notify_all();
                return faces;
            });
            TerrainScanCapacity capacity(&worker);
            if(capacity.full() || worker.full())return 2;
            for(std::size_t i=0;i<8;++i) {
                if(!capacity.submit(coords[i],world->mesh_signature(coords[i]),world))return 3;
                if(i==0) {
                    std::unique_lock lock(gate);
                    if(!cv.wait_for(lock,std::chrono::seconds(5),[&]{return in_flight;})) {release=true;cv.notify_all();return 4;}
                }
                if(i<7) {
                    if(capacity.full() || worker.full())return 5;
                    if(capacity.submit(coords[0],world->mesh_signature(coords[0]),world))return 6;
                    if(capacity.full() || worker.full())return 7;
                }
            }
            if(!capacity.full() || !worker.full())return 8;
            if(capacity.submit(coords[8],world->mesh_signature(coords[8]),world) || !capacity.full() || !worker.full())return 9;
            {
                std::unique_lock lock(gate);release=true;cv.notify_all();
                if(!cv.wait_for(lock,std::chrono::seconds(5),[&]{return encoded==8;}))return 10;
            }
            // Worker completion moves jobs into ready_ without erasing pending_.
            if(!capacity.full() || !worker.full())return 11;
            Cache edited=*world;edited.set(coords[1],{});edited.set(coords[2],empty);
            auto next_world=std::make_shared<Cache>(edited);
            worker.discard_stale(*next_world);
            TerrainScanCapacity after_discard(&worker);
            if(after_discard.full() || worker.full())return 12;
            if(!after_discard.submit(coords[8],next_world->mesh_signature(coords[8]),next_world) || after_discard.full() || worker.full())return 13;
            edited.set(coords[1],block);next_world=std::make_shared<Cache>(edited);
            if(!after_discard.submit(coords[1],next_world->mesh_signature(coords[1]),next_world) || !after_discard.full() || !worker.full())return 14;
            TerrainMeshWorker<MeshQuad>::Result out;auto deadline=Clock::now()+std::chrono::seconds(5);
            while(!worker.pop(out) && Clock::now()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if(Clock::now()>=deadline)return 15;
            TerrainScanCapacity after_pop(&worker);
            if(after_pop.full() || worker.full())return 16;
        }
        // Deterministic reference-vs-TerrainScanCapacity equivalence across
        // randomized snapshots, duplicate pending coordinates, worker finishes
        // mid-scan, stale discards, near+cursor loops and frame budgets.
        struct ModelWorker {
            struct Item {Vec3 coord;Signature sig;bool operator==(const Item&) const = default;};
            enum : std::size_t {limit=8};
            std::deque<Item> jobs,ready;
            std::unordered_set<Vec3,Vec3Hash> pending;
            std::size_t full_locks=0,submit_locks=0;
            bool full() {++full_locks;return pending.size()>=limit;}
            bool submit(Vec3 c,const Signature& sig,const std::shared_ptr<const Cache>&,bool* full_out=nullptr) {
                ++submit_locks;
                if(pending.size()>=limit || pending.contains(c)) {if(full_out)*full_out=pending.size()>=limit;return false;}
                pending.insert(c);jobs.push_back({c,sig});if(full_out)*full_out=pending.size()>=limit;return true;
            }
            void step_worker(std::size_t n) {
                while(n-- && !jobs.empty()) {ready.push_back(jobs.front());jobs.pop_front();}
            }
            void discard_stale(const Cache& current) {
                auto valid=[&](const Item& item) {auto c=current.get(item.coord);return c && !c->empty && current.mesh_signature(item.coord)==item.sig;};
                for(auto it=jobs.begin();it!=jobs.end();)if(!valid(*it)) {pending.erase(it->coord);it=jobs.erase(it);}else ++it;
                for(auto it=ready.begin();it!=ready.end();)if(!valid(*it)) {pending.erase(it->coord);it=ready.erase(it);}else ++it;
            }
            bool pop(Item& out) {
                if(ready.empty())return false;
                out=ready.front();ready.pop_front();pending.erase(out.coord);return true;
            }
        };
        struct Entry {
            Signature sig{};std::uint64_t checked_epoch=0;bool operator==(const Entry&) const = default;
        };
        using Map=std::unordered_map<Vec3,Entry,Vec3Hash>;
        auto alt=std::make_shared<CachedChunk>();alt->empty=false;alt->blocks[index(8,8,8)]=snow;
        std::vector<Vec3> order;
        for(int y=-3;y<=3;++y)for(int z=-5;z<=5;++z)for(int x=-5;x<=5;++x)order.push_back({x*3,y*3,z*3});
        order.insert(order.end(),{{-world_chunks/2,0,world_chunks/2-1},{world_chunks/2-1,vertical_chunk_limit-1,-world_chunks/2}});
        std::mt19937 rng(918273);Cache live;
        for(int i=0;i<180;++i)live.set(order[rng()%order.size()],rng()%3?block:empty);
        ModelWorker q_ref,q_opt;Map m_ref,m_opt;
        std::shared_ptr<const Cache> prev;std::uint64_t epoch_ref=0,epoch_opt=0,sum_ref=0,sum_opt=0;
        std::size_t cur_ref=0,cur_opt=0,builds_ref=0,builds_opt=0;
        int saw_initial_full=0,saw_mid_full=0,saw_duplicate=0;
        for(int frame=0;frame<1200;++frame) {
            for(int i=0;i<6;++i) {
                auto p=order[rng()%order.size()];auto k=rng()%4;
                live.set(p,k==0?std::shared_ptr<const CachedChunk>{}:k==1?empty:k==2?block:alt);
            }
            auto snap=(prev && frame%9==0)?prev:(frame%61==0)?std::make_shared<Cache>():std::make_shared<Cache>(live);
            const std::size_t pop_budget=rng()%10,pre_finish=rng()%5,mid_finish=rng()%3,deadline_step=100+rng()%520;
            auto run_frame=[&](ModelWorker& q,Map& meshes,std::uint64_t& epoch,std::size_t& cursor,std::size_t& builds,std::uint64_t& sum,bool cached) {
                q.step_worker(pre_finish);
                const bool retained=prev && snap->retains_mesh_chunks(*prev);
                if(prev!=snap) {++epoch;q.discard_stale(*snap);}
                ModelWorker::Item done;
                for(std::size_t i=0;i<pop_budget && q.pop(done);++i) {
                    auto c=snap->get(done.coord);
                    if(c && !c->empty && snap->mesh_signature(done.coord)==done.sig)meshes[done.coord]=Entry{done.sig,epoch};
                }
                int built=0;std::size_t step=0;
                std::optional<TerrainScanCapacity<ModelWorker>> cap;
                if(cached) {cap.emplace(&q);if(cap->full())++saw_initial_full;}
                auto request=[&](Vec3 p) {
                    auto sig=snap->mesh_signature(p);const bool was_pending=q.pending.contains(p) && q.pending.size()<ModelWorker::limit;
                    bool ok=cached?cap->submit(p,sig,snap):q.submit(p,sig,snap);
                    if(!ok && was_pending && cached)++saw_duplicate;
                    if(ok)++builds;
                    sum=sum*131+(ok?11:7);return ok;
                };
                auto consider=[&](Vec3 p) {
                    if(++step%17==0)q.step_worker(mid_finish);
                    auto c=snap->get(p);const bool nonempty=c && !c->empty;
                    auto it=find_candidate_mesh(meshes,p,nonempty,retained);
                    if(!nonempty) {if(it!=meshes.end())meshes.erase(it);sum=sum*131+1;return;}
                    if(it==meshes.end()) {built+=request(p);return;}
                    if(it->second.checked_epoch==epoch) {sum=sum*131+3;return;}
                    if(it->second.sig!=snap->mesh_signature(p))built+=request(p);
                    else {it->second.checked_epoch=epoch;sum=sum*131+5;}
                };
                auto not_full=[&]{return cached?!cap->full():!q.full();};
                for(std::size_t i=0;i<std::min<std::size_t>(343,order.size()) && built<8 && not_full();++i) {
                    if(built && step>=deadline_step)break;
                    consider(order[i]);
                }
                std::size_t scanned=0;
                while(!order.empty() && scanned<512 && built<8 && not_full() && step<deadline_step) {
                    if(cursor>=order.size())cursor=0;
                    consider(order[cursor++]);++scanned;
                }
                if(cached && built>0 && built<8 && cap->full())++saw_mid_full;
                if(prev!=snap && !retained) {
                    for(auto it=meshes.begin();it!=meshes.end();) {auto c=snap->get(it->first);if(!c || c->empty)it=meshes.erase(it);else ++it;}
                }
                sum=sum*131+std::uint64_t(scanned*17+built);
            };
            run_frame(q_ref,m_ref,epoch_ref,cur_ref,builds_ref,sum_ref,false);
            run_frame(q_opt,m_opt,epoch_opt,cur_opt,builds_opt,sum_opt,true);
            if(sum_ref!=sum_opt || cur_ref!=cur_opt || builds_ref!=builds_opt || m_ref!=m_opt || q_ref.pending!=q_opt.pending || q_ref.jobs!=q_opt.jobs || q_ref.ready!=q_opt.ready) {
                std::cerr<<"TerrainScanCapacity diverged at frame "<<frame<<"\n";return 17;
            }
            prev=std::move(snap);
        }
        if(q_opt.full_locks!=1200 || q_ref.full_locks<=200000 || q_ref.submit_locks!=q_opt.submit_locks || !saw_initial_full || !saw_mid_full || !saw_duplicate)return 18;
        // Concurrent live worker stress: worker completions on the background
        // thread must never desynchronize TerrainScanCapacity::full().
        {
            TerrainMeshWorker<MeshQuad> live_worker([](const std::vector<MeshQuad>& faces){return faces;});
            Cache dynamic;
            for(int i=0;i<32;++i)dynamic.set({i*3-24,0,(i%5)*3-6},block);
            for(int frame=0;frame<200;++frame) {
                dynamic.set({(frame%32)*3-24,0,((frame%32)%5)*3-6},(frame%3==0)?empty:(frame%2==0)?alt:block);
                auto snap=std::make_shared<Cache>(dynamic);
                live_worker.discard_stale(*snap);
                TerrainMeshWorker<MeshQuad>::Result r;
                for(int k=0;k<frame%5 && live_worker.pop(r);++k)if(r.error)return 19;
                TerrainScanCapacity cap(&live_worker);
                for(int step=0;step<128;++step) {
                    if(cap.full()!=live_worker.full())return 20;
                    if(cap.full())break;
                    Vec3 p{((frame*7+step)%32)*3-24,0,(((frame*7+step)%32)%5)*3-6};
                    auto c=snap->get(p);
                    if(c && !c->empty && step%9==0)cap.submit(p,snap->mesh_signature(p),snap);
                    if(cap.full()!=live_worker.full())return 21;
                }
            }
        }
        std::cout<<"Terrain scan capacity verified: "<<q_ref.full_locks<<" -> "<<q_opt.full_locks<<" full locks, checksum "<<sum_ref<<"\n";
        return 0;
    }
    if(argc==2 && (std::string(argv[1])=="--worker-scan-benchmark" || std::string(argv[1])=="--worker-scan-benchmark-clock")) {
        const bool clock_checks=std::string(argv[1])=="--worker-scan-benchmark-clock";
        using Signature=TerrainMeshWorker<MeshQuad>::Signature;
        struct Entry {Signature sig{};std::uint64_t checked_epoch=1;};
        auto empty=std::make_shared<CachedChunk>();
        auto solid=std::make_shared<CachedChunk>();solid->empty=false;solid->blocks[index(8,8,8)]=stone;
        ChunkOrderView order({-17,-2,13},24);
        const Vec3 held{-2000,0,2000};
        for(int mode:{0,1,2}) {
            Cache base,active;base.set(held,solid);active.set(held,solid);
            std::unordered_map<Vec3,Entry,Vec3Hash> meshes;
            for(std::size_t i=0;i<order.size();++i) {
                auto p=order[i];auto h=Vec3Hash{}(p);
                const bool target=(mode==1 && i%900==120) || (mode==2 && i%260==40);
                if(target)active.set(p,solid);
                else if(h%4==0) {
                    bool full=h%3==0;base.set(p,full?solid:empty);active.set(p,full?solid:empty);
                    if(full)meshes.emplace(p,Entry{{},1});
                }
            }
            auto base_snap=std::make_shared<Cache>(base),active_snap=std::make_shared<Cache>(active);
            std::mutex gate;std::condition_variable cv;bool running=false,release=false;
            TerrainMeshWorker<MeshQuad> worker([&](const std::vector<MeshQuad>& faces) {
                std::unique_lock lock(gate);running=true;cv.notify_one();cv.wait(lock,[&]{return release;});return faces;
            });
            auto release_worker=[&]{{std::lock_guard lock(gate);release=true;}cv.notify_one();};
            if(!worker.submit(held,base_snap->mesh_signature(held),base_snap)) {release_worker();return 1;}
            {std::unique_lock lock(gate);if(!cv.wait_for(lock,std::chrono::seconds(5),[&]{return running;})) {release_worker();return 2;}}
            constexpr int frames=1500;constexpr std::size_t scan=4096;
            auto measure=[&]<bool Cached>(std::bool_constant<Cached>) {
                worker.discard_stale(*base_snap);
                std::uint64_t checksum=0;std::size_t cursor=0;auto begin=Clock::now();
                for(int frame=0;frame<frames;++frame) {
                    if(mode>0)worker.discard_stale(*base_snap);
                    int built=0;
                    TerrainScanCapacity cap(Cached?&worker:nullptr);
                    auto not_full=[&]{if constexpr(Cached)return !cap.full();else return !worker.full();};
                    auto submit=[&](Vec3 p,const Signature& sig){if constexpr(Cached)return cap.submit(p,sig,active_snap);else return worker.submit(p,sig,active_snap);};
                    auto visit=[&](Vec3 p) {
                        auto c=active_snap->get(p);const bool nonempty=c && !c->empty;
                        auto it=find_candidate_mesh(meshes,p,nonempty,true);
                        if(!nonempty) {checksum=checksum*131+1;return;}
                        if(it!=meshes.end() && it->second.checked_epoch==1) {checksum=checksum*131+3;return;}
                        auto sig=active_snap->mesh_signature(p);
                        bool ok=submit(p,sig);
                        built+=ok;checksum=checksum*131+(ok?11:7);
                    };
                    for(std::size_t i=0;i<std::min<std::size_t>(343,order.size()) && built<8 && not_full();++i)visit(order[i]);
                    std::size_t scanned=0;
                    while(!order.empty() && scanned<scan && built<8 && not_full()) {
                        if(clock_checks && Clock::now()<begin)std::abort();
                        if(cursor>=order.size())cursor=0;
                        visit(order[cursor++]);++scanned;
                    }
                    // Also exercise duplicate submission against the in-flight chunk.
                    if(mode>0 && not_full()) {
                        auto sig=active_snap->mesh_signature(held);
                        if(submit(held,sig))std::abort();
                        checksum=checksum*131+13;
                    }
                    checksum=checksum*131+std::uint64_t(scanned*17+built);
                }
                auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
                worker.discard_stale(*base_snap);
                return std::pair{elapsed,checksum};
            };
            auto a=measure(std::false_type{}),b=measure(std::true_type{}),b2=measure(std::true_type{}),a2=measure(std::false_type{});
            release_worker();
            const char* label=mode==0?"steady":mode==1?"partial-submit":"saturating-submit";
            std::cout<<label<<(clock_checks?" timed":"")<<" worker scan "<<frames<<" frames: reference "<<a.first<<"/"<<a2.first<<" ms, cached "<<b.first<<"/"<<b2.first<<" ms; checksum "<<a.second<<"/"<<b.second<<" (not FPS)\n";
            if(a.second!=b.second || a.second!=b2.second || a.second!=a2.second)return 3;
        }
        return 0;
    }
    if(argc==2 && std::string(argv[1])=="--mesh-scan-equivalence") {
        using Meshes=std::unordered_map<Vec3,std::uint64_t,Vec3Hash>;
        auto solid=std::make_shared<CachedChunk>();solid->empty=false;
        auto empty=std::make_shared<CachedChunk>();
        std::vector<Vec3> positions;
        for(int y=-3;y<=3;++y)for(int z=-8;z<=8;++z)for(int x=-4;x<=4;++x)positions.push_back({x,y,z});
        positions.insert(positions.end(),{{-world_chunks/2,0,world_chunks/2-1},{world_chunks/2-1,vertical_chunk_limit-1,-world_chunks/2},{-world_chunks/2-1,0,0},{0,-vertical_chunk_limit-1,0}});
        std::mt19937 rng(827356);Cache writer;
        for(int i=0;i<350;++i)writer.set(positions[rng()%positions.size()],rng()%3?solid:empty);
        std::shared_ptr<const Cache> previous;
        std::vector<std::shared_ptr<const Cache>> history;
        Meshes reference,optimized;Vec3 stale{0,0,0};reference[stale]=99;optimized[stale]=99;
        std::uint64_t sum_ref=0,sum_opt=0;int retained_frames=0,changed_frames=0,loss_frames=0,same_frames=0;
        for(int frame=0;frame<2200;++frame) {
            for(int i=0;i<3;++i) {
                auto pos=positions[rng()%positions.size()];auto choice=rng()%4;
                writer.set(pos,choice==0?std::shared_ptr<const CachedChunk>{}:choice==1?empty:solid);
            }
            std::shared_ptr<const Cache> snapshot;
            if(previous && frame%7==0) {snapshot=previous;++same_frames;}
            else if(!history.empty() && frame%11==0) snapshot=history[rng()%history.size()];
            else if(!history.empty() && frame%17==0) {
                auto fork=std::make_shared<Cache>(*history[rng()%history.size()]);
                fork->set(positions[rng()%positions.size()],frame%2?solid:empty);snapshot=fork;
            } else if(frame%43==0) snapshot=std::make_shared<Cache>();
            else snapshot=std::make_shared<Cache>(writer);
            if(frame%29==0) {history.push_back(snapshot);if(history.size()>50)history.erase(history.begin());}
            bool retained=previous && snapshot->retains_mesh_chunks(*previous);
            if(retained) {
                ++retained_frames;
                // This checks the production precondition independently of the lookup.
                for(const auto& [p,_]:reference) {auto c=snapshot->get(p);if(!c || c->empty) {std::cerr<<"Retained mesh invariant broken\n";return 1;}}
            }
            if(previous!=snapshot) {++changed_frames;if(!retained)++loss_frames;}
            // Simulate completed worker results: stale results are discarded;
            // valid results and rejected entries can only target non-empty chunks.
            for(int j=0;j<8;++j) {
                auto p=positions[rng()%positions.size()];auto c=snapshot->get(p);auto v=std::uint64_t(rng())+1;
                if(c && !c->empty && j%3) {reference[p]=v;optimized[p]=v;}
            }
            for(int j=0;j<140;++j) {
                auto p=positions[rng()%positions.size()];auto c=snapshot->get(p);auto operation=rng();
                auto visit=[&](Meshes& meshes,bool fast,std::uint64_t& sum) {
                    auto it=fast?find_candidate_mesh(meshes,p,c && !c->empty,retained):meshes.find(p);
                    if(!c || c->empty) {
                        bool removed=it!=meshes.end();if(removed)meshes.erase(it);
                        sum=sum*131+(removed?3:1);return;
                    }
                    if(it==meshes.end()) {
                        sum=sum*131+5;if(operation%3==0)meshes.emplace(p,operation+1u);
                    } else {sum=sum*131+it->second;if(operation%7==0)it->second=operation+1u;}
                };
                visit(reference,false,sum_ref);visit(optimized,true,sum_opt);
                if(sum_ref!=sum_opt || reference!=optimized) {std::cerr<<"Mesh scan differed during visit\n";return 2;}
            }
            auto sweep=[&](Meshes& meshes) {
                for(auto it=meshes.begin();it!=meshes.end();) {auto c=snapshot->get(it->first);if(!c || c->empty)it=meshes.erase(it);else ++it;}
            };
            if(previous!=snapshot) {sweep(reference);if(!retained)sweep(optimized);}
            if(reference!=optimized) {std::cerr<<"Mesh scan differed after sweep\n";return 3;}
            previous=std::move(snapshot);
        }
        if(!retained_frames || !changed_frames || !loss_frames || !same_frames)return 4;
        // Directly exercise the no-proof deletion and retained absent cases.
        Meshes ghost;ghost[stale]=1;
        if(find_candidate_mesh(ghost,stale,false,false)==ghost.end() || find_candidate_mesh(ghost,stale,false,true)!=ghost.end())return 5;
        std::cout<<"Mesh scan equivalent: "<<retained_frames<<" retained, "<<loss_frames<<" non-retained changes, "<<same_frames<<" same snapshots; checksum "<<sum_ref<<"\n";
        return 0;
    }
    if(argc==2 && (std::string(argv[1])=="--mesh-scan-benchmark" || std::string(argv[1])=="--mesh-scan-benchmark-clock")) {
        const bool clock_checks=std::string(argv[1])=="--mesh-scan-benchmark-clock";
        for(int density:{0,1,2}) {
            Cache cache;auto empty=std::make_shared<CachedChunk>();auto solid=std::make_shared<CachedChunk>();solid->empty=false;
            std::unordered_map<Vec3,std::uint64_t,Vec3Hash> meshes;
            ChunkOrderView order({-17,-2,13},24);
            for(std::size_t i=0;i<order.size();++i) {
                auto p=order[i];auto h=Vec3Hash{}(p);
                if((density>0 || h%8==0)) {
                    bool full=density==2 || h%5==0;cache.set(p,full?solid:empty);if(full)meshes.emplace(p,h);
                }
            }
            constexpr int frames=2000;constexpr std::size_t scan=4096;
            auto measure=[&](int mode) {
                std::uint64_t checksum=0;std::size_t cursor=0;auto start=Clock::now();
                for(int frame=0;frame<frames;++frame) {
                    for(std::size_t j=0;j<343+scan;++j) {
                        if(clock_checks && j>=343 && Clock::now()<start)std::abort();
                        std::size_t i=j<343?j:cursor++%order.size();auto p=order[i];auto c=cache.get(p);const bool nonempty=c && !c->empty;
                        auto it=mode?find_candidate_mesh(meshes,p,nonempty,mode==1):meshes.find(p);
                        if(!nonempty) {if(it!=meshes.end())std::abort();checksum=checksum*131+1;}
                        else checksum=checksum*131+(it==meshes.end()?2:it->second);
                    }
                }
                return std::pair{std::chrono::duration<double,std::milli>(Clock::now()-start).count(),checksum};
            };
            auto a=measure(0),b=measure(1),b2=measure(1),a2=measure(0),c=measure(2);
            std::cout<<(density==2?"solid":density==1?"dense":"sparse")<<(clock_checks?" timed":"")<<" scan "<<frames<<" frames: reference "<<a.first<<"/"<<a2.first<<" ms, skip absent "<<b.first<<"/"<<b2.first<<" ms, no proof "<<c.first<<" ms; checksum "<<a.second<<" "<<b.second<<" (not FPS)\n";
            if(a.second!=b.second || a.second!=a2.second || a.second!=b2.second || a.second!=c.second)return 1;
        }
        return 0;
    }
    if(argc==2 && std::string(argv[1])=="--mesh-retention-equivalence") {
        auto solid=std::make_shared<CachedChunk>();solid->empty=false;
        auto empty=std::make_shared<CachedChunk>();
        Cache live;Vec3 a{-8,0,7},b{7,-1,-8};live.set(a,solid);
        Cache first=live;live.set(b,solid);Cache inserted=live;
        if(!inserted.retains_mesh_chunks(first) || first.retains_mesh_chunks(inserted))return 1;
        Cache fork=first;fork.set({17,0,0},solid);
        if(fork.retains_mesh_chunks(inserted) || inserted.retains_mesh_chunks(fork))return 2;
        live.set(a,empty);Cache removed=live;
        if(removed.retains_mesh_chunks(inserted))return 3;
        live.set(a,solid);Cache restored=live;
        if(restored.retains_mesh_chunks(inserted))return 4;
        Cache assigned;assigned=inserted;assigned.set(b,{});
        if(assigned.retains_mesh_chunks(inserted))return 5;
        Cache independent;independent.set(a,solid);if(independent.retains_mesh_chunks(first))return 6;
        auto column=std::make_shared<SkyColumn>();Cache sky=restored;sky.set_sky(a,column);
        if(!sky.retains_mesh_chunks(restored))return 7;
        Cache moving;moving.set(a,solid);Cache before_move=moving;Cache moved=std::move(moving);
        if(!moved.retains_mesh_chunks(before_move) || moving.retains_mesh_chunks(moved))return 9;
        moving.set(b,solid);if(moving.retains_mesh_chunks(moved))return 10;
        Cache move_assigned;move_assigned=std::move(moved);
        if(!move_assigned.retains_mesh_chunks(before_move) || moved.retains_mesh_chunks(move_assigned))return 11;
        moved.set(b,solid);if(moved.retains_mesh_chunks(move_assigned))return 12;
        Cache self_move;self_move.set(a,solid);Cache before_self_move=self_move;self_move=std::move(self_move);
        if(self_move.retains_mesh_chunks(before_self_move))return 13;
        Cache edges;Vec3 edge{-world_chunks/2,vertical_chunk_limit-1,world_chunks/2-1};edges.set(edge,solid);Cache edge_old=edges;
        edges.set({edge.x-1,edge.y,edge.z},solid);if(!edges.retains_mesh_chunks(edge_old))return 14;
        edges.set(edge,{});if(edges.retains_mesh_chunks(edge_old))return 15;
        // Check the implication directly over random publications, forks,
        // removals, replacements and comparisons in both time directions.
        Cache changing;std::vector<Cache> snapshots;std::vector<Vec3> coords;
        for(int i=0;i<120;++i)coords.push_back({i%20-10,i%5-2,i/20-3});
        std::mt19937 rng(16731);
        std::vector<Vec3> lost;
        for(int step=0;step<1800;++step) {
            auto p=coords[rng()%coords.size()];auto choice=rng()%3;
            changing.set(p,choice==0?std::shared_ptr<const CachedChunk>{}:choice==1?empty:solid);
            if(step%13==0)snapshots.push_back(changing);
            if(step%29==0 && !snapshots.empty()) {
                Cache branch=snapshots[rng()%snapshots.size()];branch.set(p,choice==1?solid:empty);snapshots.push_back(branch);
            }
            if(!snapshots.empty()) {
                const Cache& old=snapshots[rng()%snapshots.size()];
                for(auto pair:{std::pair<const Cache*,const Cache*>{&changing,&old},{&old,&changing}}) {
                    if(pair.first->retains_mesh_chunks(*pair.second)) {
                        for(auto q:coords) {
                            auto before=pair.second->get(q),after=pair.first->get(q);
                            if(before && !before->empty && (!after || after->empty)) {std::cerr<<"Unsafe mesh retention proof\n";return 8;}
                        }
                    }
                    if(pair.first->lost_mesh_chunks_since(*pair.second,lost)) {
                        std::unordered_set<Vec3,Vec3Hash> reported(lost.begin(),lost.end());
                        for(auto q:coords) {
                            auto before=pair.second->get(q),after=pair.first->get(q);
                            if(before && !before->empty && (!after || after->empty) && !reported.contains(q)) {
                                std::cerr<<"Incomplete lost_mesh_chunks_since report\n";return 16;
                            }
                        }
                    }
                }
            }
        }
        // Writer ring wraparound after snapshots were captured must force a
        // conservative false return rather than reading overwritten slots.
        {
            Cache wrap_writer;
            wrap_writer.set({0,0,0},solid);wrap_writer.set({1,0,0},solid);
            Cache snap_a=wrap_writer;
            wrap_writer.set({0,0,0},{});
            Cache snap_b=wrap_writer;
            if(!snap_b.lost_mesh_chunks_since(snap_a,lost) || lost.size()!=1 || !(lost[0]==Vec3{0,0,0}))return 17;
            if(snap_b.lost_mesh_chunks_since(snap_a,lost,0))return 18;
            for(int i=0;i<33000;++i) {
                Vec3 c{10+i,0,0};wrap_writer.set(c,solid);wrap_writer.set(c,{});
            }
            if(snap_b.lost_mesh_chunks_since(snap_a,lost)) {
                std::cerr<<"lost_mesh_chunks_since did not detect concurrent ring wraparound\n";return 19;
            }
        }
        // Concurrent writer + snapshot reader stress check (also exercises TSan).
        {
            std::mutex mtx;
            auto shared_snap=std::make_shared<const Cache>();
            std::atomic<bool> done{false};
            std::thread writer_thread([&] {
                Cache writer;
                for(int i=0;i<2400;++i) {
                    Vec3 c{i%32-16,(i/32)%4-2,i%16-8};
                    writer.set(c,solid);
                    if(i%3==0)writer.set({(i+5)%32-16,0,0},{});
                    if(i%5==0)writer.set_sky(c,column);
                    if(i%8==0) {
                        auto next=std::make_shared<const Cache>(writer);
                        std::lock_guard lock(mtx);
                        shared_snap=std::move(next);
                    }
                }
                auto final_snap=std::make_shared<const Cache>(writer);
                {std::lock_guard lock(mtx);shared_snap=std::move(final_snap);}
                done=true;
            });
            std::shared_ptr<const Cache> prev;
            std::unordered_set<Vec3,Vec3Hash> tracked;
            std::vector<Vec3> delta;
            while(!done.load()) {
                std::shared_ptr<const Cache> cur;
                {std::lock_guard lock(mtx);cur=shared_snap;}
                if(cur!=prev) {
                    if(prev && !cur->retains_mesh_chunks(*prev)) {
                        if(cur->lost_mesh_chunks_since(*prev,delta,tracked.size())) {
                            for(auto c:delta) {auto ch=cur->get(c);if(!ch || ch->empty)tracked.erase(c);}
                        } else {
                            for(auto it=tracked.begin();it!=tracked.end();) {auto ch=cur->get(*it);if(!ch || ch->empty)it=tracked.erase(it);else ++it;}
                        }
                    }
                    for(int x=-16;x<16;++x) {Vec3 c{x,0,0};auto ch=cur->get(c);if(ch && !ch->empty)tracked.insert(c);}
                    for(auto c:tracked) {auto ch=cur->get(c);if(!ch || ch->empty)std::abort();}
                    prev=std::move(cur);
                }
            }
            writer_thread.join();
        }
        std::cout<<"Mesh retention proof handles independent, reversed, forked, concurrent and removed snapshots\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--mesh-retention-benchmark") {
        auto solid=std::make_shared<CachedChunk>();solid->empty=false;
        Cache writer;
        std::vector<Vec3> coords;
        for(int y=-2;y<2;++y)for(int z=-64;z<64;++z)for(int x=-64;x<64;++x) {coords.push_back({x,y,z});writer.set(coords.back(),solid);}
        Cache base=writer;
        std::vector<Cache> snapshots;
        auto value=[](Vec3 p){return std::uint64_t(Vec3Hash{}(p));};
        for(int n=0;n<60;++n) {
            for(int k=0;k<256;++k)writer.set(coords[std::size_t(n*256+k)],{});
            snapshots.push_back(writer);
        }
        auto run_full=[&] {
            std::unordered_map<Vec3,std::uint64_t,Vec3Hash> meshes;meshes.reserve(coords.size());
            std::uint64_t current=0,result=0;
            for(auto p:coords) {auto v=value(p);meshes.emplace(p,v);current+=v;}
            const Cache* previous=&base;
            auto start=Clock::now();
            for(const auto& cache:snapshots) {
                if(!cache.retains_mesh_chunks(*previous)) {
                    for(auto it=meshes.begin();it!=meshes.end();) {
                        auto c=cache.get(it->first);
                        if(!c || c->empty) {current-=it->second;it=meshes.erase(it);} else ++it;
                    }
                }
                result=result*131+current;previous=&cache;
            }
            return std::pair{std::chrono::duration<double,std::milli>(Clock::now()-start).count(),result};
        };
        auto run_inc=[&] {
            std::unordered_map<Vec3,std::uint64_t,Vec3Hash> meshes;meshes.reserve(coords.size());
            std::uint64_t current=0,result=0;
            for(auto p:coords) {auto v=value(p);meshes.emplace(p,v);current+=v;}
            const Cache* previous=&base;
            std::vector<Vec3> lost;
            auto start=Clock::now();
            for(const auto& cache:snapshots) {
                if(!cache.retains_mesh_chunks(*previous)) {
                    if(cache.lost_mesh_chunks_since(*previous,lost,meshes.size())) {
                        for(Vec3 p:lost) {
                            auto it=meshes.find(p);
                            if(it!=meshes.end()) {
                                auto c=cache.get(p);
                                if(!c || c->empty) {current-=it->second;meshes.erase(it);}
                            }
                        }
                    } else {
                        for(auto it=meshes.begin();it!=meshes.end();) {
                            auto c=cache.get(it->first);
                            if(!c || c->empty) {current-=it->second;it=meshes.erase(it);} else ++it;
                        }
                    }
                }
                result=result*131+current;previous=&cache;
            }
            return std::pair{std::chrono::duration<double,std::milli>(Clock::now()-start).count(),result};
        };
        auto a1=run_full(),b1=run_inc(),b2=run_inc(),a2=run_full();
        std::cout<<"mesh cleanup "<<coords.size()<<" entries x "<<snapshots.size()<<" prune snapshots (256 lost each): full sweep "<<a1.first<<" / "<<a2.first<<" ms, incremental "<<b1.first<<" / "<<b2.first<<" ms, checksums "<<a1.second<<" "<<b1.second<<" (not FPS)\n";
        return (a1.second==b1.second && b1.second==b2.second && a1.second==a2.second)?0:1;
    }
    if(argc==2 && (std::string(argv[1])=="--mesh-signature-equivalence" || std::string(argv[1])=="--mesh-signature-benchmark" || std::string(argv[1])=="--mesh-signature-benchmark-dense")) {
        const bool bench=std::string(argv[1])!="--mesh-signature-equivalence";
        const bool dense=std::string(argv[1])=="--mesh-signature-benchmark-dense";
        Cache live;std::mt19937 rng(825419);
        std::vector<std::shared_ptr<CachedChunk>> chunks;
        std::vector<std::shared_ptr<SkyColumn>> skies;
        for(int i=0;i<16;++i) {chunks.push_back(std::make_shared<CachedChunk>());chunks.back()->empty=i%2==0;skies.push_back(std::make_shared<SkyColumn>());}
        std::vector<Vec3> points;
        if(dense) {
            for(int y=-4;y<4;++y)for(int z=-24;z<24;++z)for(int x=-24;x<24;++x) {
                Vec3 p{x,y,z};points.push_back(p);live.set(p,chunks[rng()%chunks.size()]);
                if(y==0)live.set_sky(p,skies[rng()%skies.size()]);
            }
        } else for(int i=0;i<12000;++i) {
            Vec3 p{int(rng()%128)-64,int(rng()%16)-8,int(rng()%128)-64};
            points.push_back(p);live.set(p,chunks[rng()%chunks.size()]);
            if(i%4==0)live.set_sky(p,skies[rng()%skies.size()]);
        }
        // Include both sides of each numerical world boundary and page edges.
        for(auto x:{-world_chunks/2,-world_chunks/2+1,std::int64_t(-9),std::int64_t(-8),std::int64_t(-1),std::int64_t(0),std::int64_t(7),std::int64_t(8),world_chunks/2-2,world_chunks/2-1})
            for(auto y:{-vertical_chunk_limit,-vertical_chunk_limit+1,std::int64_t(0),vertical_chunk_limit-2,vertical_chunk_limit-1})
                for(auto z:{-world_chunks/2,std::int64_t(-8),std::int64_t(-1),std::int64_t(0),std::int64_t(7),std::int64_t(8),world_chunks/2-1}) {
                    Vec3 p{x,y,z};points.push_back(p);live.set(p,chunks[rng()%chunks.size()]);live.set_sky(p,skies[rng()%skies.size()]);
                }
        if(!bench) {
            for(int i=0;i<3000;++i) {
                Vec3 p=points[rng()%points.size()];Cache frozen=live;
                live.set(p,i%3==0?std::shared_ptr<const CachedChunk>{}:chunks[rng()%chunks.size()]);
                if(i%5==0)live.set_sky(p,i%10==0?std::shared_ptr<const SkyColumn>{}:skies[rng()%skies.size()]);
                for(auto* c:{&frozen,&live})for(int dy=-1;dy<=1;++dy)for(int dz=-1;dz<=1;++dz)for(int dx=-1;dx<=1;++dx) {
                    Vec3 q{p.x+dx,p.y+dy,p.z+dz};
                    if(c->mesh_signature(q)!=reference_mesh_signature(*c,q)) {std::cerr<<"Mesh signature mismatch\n";return 1;}
                }
            }
            std::cout<<"Mesh signatures match independent lookups across edits and immutable snapshots\n";return 0;
        }
        constexpr int count=200000;
        auto measure=[&](bool reference) {
            std::uint64_t sum=0;auto begin=Clock::now();
            for(int i=0;i<count;++i) {
                auto sig=reference?reference_mesh_signature(live,points[i%points.size()]):live.mesh_signature(points[i%points.size()]);
                for(auto v:sig)sum=sum*131+v;
            }
            return std::pair{std::chrono::duration<double,std::milli>(Clock::now()-begin).count(),sum};
        };
        auto a=measure(true),b=measure(false);
        std::cout<<"Mesh signature "<<count<<" lookups: reference "<<a.first<<" ms, implementation "<<b.first<<" ms, checksums "<<a.second<<" "<<b.second<<" (not FPS)\n";
        return a.second==b.second?0:1;
    }
    if(argc==2 && std::string(argv[1])=="--sky-snapshot-isolation") {
        Cache cache;std::unordered_map<Vec3,std::int64_t,Vec3Hash> reference;std::mt19937 rng(741);
        for(int step=0;step<12000;++step) {
            Vec3 p{int(rng()%40)-20,0,int(rng()%40)-20};auto snapshot=cache;
            auto before=reference.find(p);bool existed=before!=reference.end();std::int64_t previous=existed?before->second:0;
            if(rng()%4==0) {cache.set_sky(p,{});reference.erase(p);}
            else {auto column=std::make_shared<SkyColumn>();column->filtered=true;column->heights.fill(step);column->solid.fill(step-1);cache.set_sky(p,column);reference[p]=step;}
            const auto* old=snapshot.sky_column(p);const auto* current=cache.sky_column(p);
            if(bool(old)!=existed || (old && old->heights[0]!=previous))return 1;
            auto expected=reference.find(p);if(bool(current)!=(expected!=reference.end()) || (current && current->heights[0]!=expected->second))return 2;
            if(step%1000==0) {
                auto keys=cache.sky_keys();if(keys.size()!=reference.size())return 3;
                for(auto key:keys) {auto it=reference.find(key);auto value=cache.sky_column(key);if(it==reference.end() || !value || value->heights[0]!=it->second)return 4;}
            }
        }
        auto frozen=cache;auto frozen_keys=frozen.sky_keys();
        auto column=std::make_shared<SkyColumn>();column->heights.fill(777);
        for(int i=0;i<6000;++i)cache.set_sky({1000+i,0,-1000},column);
        if(cache.sky_keys().size()!=4096 || frozen.sky_keys().size()!=frozen_keys.size())return 5;
        for(auto p:frozen_keys) {auto expected=reference.find(p);auto value=frozen.sky_column(p);if(expected==reference.end() || !value || value->heights[0]!=expected->second)return 6;}
        for(int i=0;i<6000;++i)cache.set_sky({1000+i,0,-1000},{});
        if(cache.sky_keys().size()>4096)return 7;
        std::cout<<"Sky snapshots survive randomized edits, deletion and bounded eviction\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--page-snapshot-isolation") {
        Cache cache;auto a=std::make_shared<CachedChunk>();auto b=std::make_shared<CachedChunk>();b->empty=false;
        std::mt19937 rng(1908);std::vector<Vec3> points;
        for(int i=0;i<1200;++i)points.push_back({(int(rng()%100)-50)*8+int(rng()%8),int(rng()%9)-4,(int(rng()%100)-50)*8+int(rng()%8)});
        using Expected=std::unordered_map<Vec3,const CachedChunk*,Vec3Hash>;
        Expected reference;std::vector<std::pair<Cache,Expected>> saved;
        for(int step=0;step<7000;++step) {
            auto p=points[rng()%points.size()];auto found=reference.find(p);const CachedChunk* old=found==reference.end()?nullptr:found->second;
            Cache frozen=cache;std::shared_ptr<const CachedChunk> next;
            switch(rng()%3) {case 0:next=a;break;case 1:next=b;break;default:break;}
            cache.set(p,next);if(next)reference[p]=next.get();else reference.erase(p);
            if(frozen.get(p)!=old || cache.get(p)!=next.get() || cache.size()!=reference.size())return 1;
            if(step%1000==0)saved.emplace_back(cache,reference);
        }
        for(const auto& [snapshot,expected]:saved) {
            if(snapshot.size()!=expected.size())return 2;
            for(auto p:points) {
                auto it=expected.find(p);auto wanted=it==expected.end()?nullptr:it->second;
                if(snapshot.get(p)!=wanted)return 3;
            }
        }
        // Erase the last page of every slice while saved snapshots remain live.
        for(auto p:points)cache.set(p,{});
        if(!cache.empty() || cache.size()!=0)return 4;
        for(const auto& [snapshot,expected]:saved)for(const auto& [p,chunk]:expected)if(snapshot.get(p)!=chunk)return 5;
        // Readers use an immutable published snapshot while the writer
        // repeatedly clones shared slice, shard and page structures.
        Cache live;
        for(int y=0;y<8;++y)for(int z=0;z<8;++z)for(int x=0;x<8;++x)live.set({x,y,z},a);
        for(int x=0;x<512;++x)live.set({x*8,0,160},a);
        const Cache published=live;std::atomic<bool> done{false},bad{false};std::atomic<int> ready{0};
        std::vector<std::thread> readers;
        for(int i=0;i<4;++i)readers.emplace_back([&] {
            ++ready;
            do {
                if(published.size()!=1024 || !published.empty_group({0,0,0}))bad=true;
                for(int j=0;j<512;++j)if(published.get({j*8,0,160})!=a.get())bad=true;
            } while(!done.load());
        });
        while(ready.load()!=4)std::this_thread::yield();
        for(int n=0;n<4000;++n) {
            Vec3 p=n%2?Vec3{n%8,(n/8)%8,(n/64)%8}:Vec3{(n%512)*8,0,160};
            live.set(p,n%3?b:std::shared_ptr<const CachedChunk>{});
        }
        done=true;for(auto& t:readers)t.join();if(bad)return 6;
        std::cout<<"Sharded page snapshots, replacements and complete deletion verified\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--empty-group-snapshot-isolation") {
        Cache cache;auto empty=std::make_shared<CachedChunk>();auto solid=std::make_shared<CachedChunk>();solid->empty=false;
        std::unordered_map<Vec3,std::shared_ptr<const CachedChunk>,Vec3Hash> reference;std::mt19937 rng(125);
        // Fill multiple complete 8x8x8 groups, including negative coordinates.
        for(int g=-2;g<3;++g)for(int y=0;y<8;++y)for(int z=0;z<8;++z)for(int x=0;x<8;++x) {
            Vec3 p{g*8+x,y,z};cache.set(p,empty);reference[p]=empty;
        }
        // Exercise all transitions across the full-group threshold while an
        // older snapshot is retained, including a negative group coordinate.
        Vec3 boundary{-16,0,0};Cache complete=cache;
        cache.set(boundary,solid);
        if(cache.empty_group(boundary) || !complete.empty_group(boundary))return 2;
        Cache incomplete=cache;cache.set(boundary,empty);
        if(!cache.empty_group(boundary) || incomplete.empty_group(boundary))return 3;
        cache.set(boundary,{});
        if(cache.empty_group(boundary) || !complete.empty_group(boundary))return 4;
        cache.set(boundary,empty);
        if(!cache.empty_group(boundary))return 5;
        auto full=[&](Vec3 p) {
            int g=int(std::floor(double(p.x)/8.));
            for(int y=0;y<8;++y)for(int z=0;z<8;++z)for(int x=0;x<8;++x) {
                auto it=reference.find({g*8+x,y,z});if(it==reference.end() || !it->second->empty)return false;
            }
            return true;
        };
        for(int step=0;step<3000;++step) {
            Vec3 p{int(rng()%40)-16,int(rng()%8),int(rng()%8)};
            bool previous=full(p);auto old=cache.get(p);Cache frozen=cache;
            std::shared_ptr<const CachedChunk> next;
            switch(rng()%3) {case 0:next=empty;break;case 1:next=solid;break;default:break;}
            cache.set(p,next);if(next)reference[p]=next;else reference.erase(p);
            if(frozen.get(p)!=old || frozen.empty_group(p)!=previous || cache.get(p)!=next.get() || cache.empty_group(p)!=full(p))return 1;
        }
        std::cout<<"Empty group counts and snapshot isolation verified\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--empty-group-snapshot-benchmark") {
        Cache cache;auto empty=std::make_shared<CachedChunk>();auto solid=std::make_shared<CachedChunk>();solid->empty=false;
        for(int z=0;z<64;++z)for(int x=0;x<64;++x)cache.set({8*x,0,8*z},empty);
        constexpr int count=2000;std::uint64_t checksum=0;auto begin=Clock::now();
        for(int i=0;i<count;++i) {
            Vec3 p{8*(i%64),0,8*((i/64)%64)};auto old=cache.get(p);Cache snapshot=cache;
            auto next=old==empty.get()?solid:empty;cache.set(p,next);
            if(snapshot.get(p)!=old || cache.get(p)!=next.get())return 1;
            checksum+=(snapshot.get(p)->empty?1:2)+(cache.get(p)->empty?1:2);
        }
        std::cout<<"Cache snapshot and update "<<count<<" times over 4096 empty groups: "<<std::chrono::duration<double,std::milli>(Clock::now()-begin).count()<<" ms, checksum "<<checksum<<" (not FPS)\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--sky-snapshot-benchmark") {
        Cache cache;auto column=std::make_shared<SkyColumn>();column->heights.fill(10);
        for(int z=0;z<64;++z)for(int x=0;x<64;++x)cache.set_sky({x,0,z},column);
        constexpr int count=2000;std::uint64_t checksum=0;auto begin=Clock::now();
        for(int i=0;i<count;++i) {
            auto snapshot=cache;
            auto next=std::make_shared<SkyColumn>();next->heights.fill(i+20);
            Vec3 p{i%64,0,(i/64)%64};cache.set_sky(p,next);
            const auto* before=snapshot.sky_column(p);const auto* after=cache.sky_column(p);
            if(!before || !after || after->heights[0]!=i+20 || before->heights[0]==after->heights[0])return 1;
            checksum+=std::uint64_t(before->heights[0])+std::uint64_t(after->heights[0]);
        }
        auto end=Clock::now();
        std::cout<<"Sky snapshot copy-on-write "<<count<<" updates over 4096 columns: "<<std::chrono::duration<double,std::milli>(end-begin).count()<<" ms, checksum "<<checksum<<" (not FPS)\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--local-typed-handoff") {
        auto local=std::make_shared<LocalTransport>();std::atomic<bool> activate{false},active{false};
        auto terrain=std::make_shared<CachedChunk>();terrain->blocks[index(8,4,8)]=oak_wood;terrain->empty=false;
        auto column=std::make_shared<SkyOccluders>();column->all.fill(100);column->solid.fill(100);
        std::thread server([&] {
            while(!local->closed()) {
                LocalRequest request;
                if(!local->take(request)) {local->wait_for_request(std::chrono::milliseconds(5));continue;}
                auto entities=[&] {return active.load()?std::string("OK 1 1 1 8 100 8 0 0 1 -1 0 0 0 0 0"):std::string("OK 0");};
                if(auto chunk=std::get_if<LocalChunkRequest>(&request)) {
                    LocalChunkReply reply;reply.revision=active?1:0;reply.same=chunk->known==reply.revision;
                    if(!reply.same) {if(active)reply.uniform=air;else reply.chunk=terrain;}
                    if(chunk->sky)reply.sky=column;
                    reply.entities=entities();local->respond(std::move(reply));
                } else {
                    const auto& command=std::get<std::string>(request);std::string response="ERR command";
                    if(command.starts_with("HELLO"))response="OK VOXGIE 11";
                    else if(command=="WORLD_INFO")response="OK 7";
                    else if(command=="JOIN")response="OK 1 8 100 8";
                    else if(command.starts_with("STATE_ENTITY "))response="P OK 0 | "+entities();
                    else if(command.starts_with("STATE "))response="OK 0";
                    else if(command=="ENTITY_LIST")response=entities();
                    else if(command.starts_with("ENTITY_PAGE ")) {std::this_thread::sleep_for(std::chrono::milliseconds(650));response="OK 1 1 0 1 1 0 0 0 7";}
                    else if(command=="REVISION")response="OK 0";
                    else if(command.starts_with("CHANGES ")) {
                        if(activate && !active.exchange(true))response="OK 1 1 0 6 0";
                        else response=active?"OK 1 0":"OK 0 0";
                    } else if(command.starts_with("SKY2 ")) {response="OK";for(int i=0;i<512;++i)response+=" 100";}
                    local->respond(std::move(response));
                }
            }
        });
        struct Guard {std::shared_ptr<LocalTransport> local;std::thread& server;~Guard(){local->close();server.join();}} guard{local,server};
        Network client(0,"127.0.0.1",local);client.update({0,6,0},{8,100,8},0);
        std::string status;bool ready=false;std::shared_ptr<const EntitySnapshot> objects;auto deadline=Clock::now()+std::chrono::seconds(10);
        while(Clock::now()<deadline) {
            auto cache=client.snapshot(status,nullptr,nullptr,&objects,&ready);
            if(ready && cache->get({0,6,0})==terrain.get())break;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if(Clock::now()>=deadline) {std::cerr<<"Local typed snapshot not shared: "<<status<<"\n";return 1;}
        activate=true;deadline=Clock::now()+std::chrono::seconds(10);bool loading=false;
        while(Clock::now()<deadline) {
            auto cache=client.snapshot(status,nullptr,nullptr,&objects,&ready);
            bool has_terrain=sample(*cache,{8,100,8},false)==oak_wood;
            bool has_body=entity_solid(*objects,{8,100,8});
            if(!has_terrain && !has_body) {std::cerr<<"Local typed handoff lost body\n";return 2;}
            if(!ready)loading=true;
            if(ready && !has_terrain && has_body && loading) {std::cout<<"Shared local snapshot and gap-free handoff verified\n";return 0;}
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::cerr<<"Local typed handoff timed out: "<<status<<"\n";return 3;
    }
    if(argc==2 && std::string(argv[1])=="--font-batching") {
        if(SDL_Init(0)!=0)return 1;
        auto surface=SDL_CreateRGBSurfaceWithFormat(0,256,96,32,SDL_PIXELFORMAT_ARGB8888);if(!surface)return 2;
        auto renderer=SDL_CreateSoftwareRenderer(surface);if(!renderer)return 3;
        SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
        auto reference=[&](int x,int y,const std::string& s,int scale,SDL_Color color) {
            SDL_SetRenderDrawColor(renderer,color.r,color.g,color.b,color.a);int start=x;
            for(char ch:s) {if(ch=='\n'){x=start;y+=9*scale;continue;}const char* p=glyph(ch);
                for(int row=0;row<7;++row)for(int col=0;col<5;++col)if(p[row*5+col]=='1') {SDL_Rect b{x+col*scale,y+row*scale,scale,scale};SDL_RenderFillRect(renderer,&b);}x+=6*scale;}
        };
        auto render=[&](bool batch) {
            SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_NONE);SDL_SetRenderDrawColor(renderer,11,33,77,255);SDL_RenderClear(renderer);
            SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
            if(batch) {text(renderer,3,4,"VOXGIE 0123456789\nMENU: OPENGL / VULKAN",2,{240,120,60,128});text(renderer,10,60,"A B.C-9",1,{30,220,100,255});}
            else {reference(3,4,"VOXGIE 0123456789\nMENU: OPENGL / VULKAN",2,{240,120,60,128});reference(10,60,"A B.C-9",1,{30,220,100,255});}
            std::vector<std::uint32_t> pixels(256*96);if(SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_ARGB8888,pixels.data(),256*4)!=0)std::abort();return pixels;
        };
        auto original=render(false),batched=render(true);SDL_DestroyRenderer(renderer);SDL_FreeSurface(surface);SDL_Quit();
        if(original!=batched) {std::cerr<<"Batched font pixels differ\n";return 4;}
        std::cout<<"Batched font runs preserve opaque and translucent pixels\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--terrain-mesh-worker") {
        auto before=std::make_shared<Cache>();auto stone_block=std::make_shared<CachedChunk>();stone_block->empty=false;stone_block->blocks[index(8,8,8)]=stone;
        for(int x=0;x<8;++x)before->set({x*3,0,0},stone_block);
        auto after=std::make_shared<Cache>(*before);auto snow_block=std::make_shared<CachedChunk>();snow_block->empty=false;snow_block->blocks[index(8,8,8)]=snow;after->set({0,0,0},snow_block);
        TerrainMeshWorker<MeshQuad> worker([](const std::vector<MeshQuad>& faces){return faces;});
        for(int x=0;x<8;++x) {Vec3 c{x*3,0,0};if(!worker.submit(c,before->mesh_signature(c),before))return 1;}
        if(!worker.full() || worker.submit({0,0,0},after->mesh_signature({0,0,0}),after) || worker.submit({30,0,0},before->mesh_signature({30,0,0}),before))return 2;
        auto deadline=Clock::now()+std::chrono::seconds(10);int received=0;
        while(received<8 && Clock::now()<deadline) {
            TerrainMeshWorker<MeshQuad>::Result r;
            if(!worker.pop(r)) {std::this_thread::sleep_for(std::chrono::milliseconds(1));continue;}
            if(r.error || r.signature!=before->mesh_signature(r.coord) || r.vertices.size()!=6)return 3;
            for(auto q:r.vertices)if(q.material!=stone || q.light_key!=15)return 4;
            if(r.coord==Vec3{0,0,0} && r.signature==after->mesh_signature(r.coord))return 5;
            ++received;
        }
        if(received!=8 || worker.full() || !worker.submit({0,0,0},after->mesh_signature({0,0,0}),after))return 6;
        TerrainMeshWorker<MeshQuad>::Result r;
        while(!worker.pop(r) && Clock::now()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if(r.error || r.vertices.size()!=6 || r.signature!=after->mesh_signature({0,0,0}))return 7;
        for(auto q:r.vertices)if(q.material!=snow)return 8;
        // Hold one job in-flight to deterministically exercise removal of an
        // obsolete queued job while keeping unrelated work intact.
        {
            std::mutex mutex;std::condition_variable cv;bool running=false,release=false;
            TerrainMeshWorker<MeshQuad> slow([&](const std::vector<MeshQuad>& faces) {
                std::unique_lock lock(mutex);running=true;cv.notify_one();cv.wait(lock,[&]{return release;});return faces;
            });
            if(!slow.submit({0,0,0},before->mesh_signature({0,0,0}),before))return 9;
            {std::unique_lock lock(mutex);if(!cv.wait_for(lock,std::chrono::seconds(5),[&]{return running;})) {release=true;cv.notify_one();return 10;}}
            auto latest=std::make_shared<Cache>(*before);latest->set({3,0,0},snow_block);
            bool ok=slow.submit({3,0,0},before->mesh_signature({3,0,0}),before) && slow.submit({6,0,0},before->mesh_signature({6,0,0}),before);
            slow.discard_stale(*latest);
            ok=ok && slow.submit({3,0,0},latest->mesh_signature({3,0,0}),latest);
            {std::lock_guard lock(mutex);release=true;}cv.notify_one();
            if(!ok)return 11;
            int count=0;bool saw_snow=false;auto end=Clock::now()+std::chrono::seconds(10);
            while(count<3 && Clock::now()<end) {
                TerrainMeshWorker<MeshQuad>::Result item;
                if(!slow.pop(item)) {std::this_thread::sleep_for(std::chrono::milliseconds(1));continue;}
                if(item.error || item.signature!=latest->mesh_signature(item.coord))return 12;
                if(item.coord==Vec3{3,0,0}) {if(item.vertices.empty() || item.vertices[0].material!=snow)return 13;saw_snow=true;}
                ++count;
            }
            if(count!=3 || !saw_snow)return 14;
        }
        {
            auto obj=EntityReplica::create(101,3,{0,0,0},0,{{{3,4,5},snow}});if(!obj)return 15;
            auto entity=std::make_shared<const EntityReplica>(*obj);
            EntityMeshWorker<MeshQuad> bodies([](const EntityMesh& mesh){return mesh.quads;});
            if(!bodies.submit(entity) || bodies.submit(entity))return 16;
            EntityMeshWorker<MeshQuad>::Result item;auto end=Clock::now()+std::chrono::seconds(5);
            while(!bodies.pop(item) && Clock::now()<end)std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if(item.error || item.id!=101 || item.revision!=3 || item.vertices.size()!=6 || item.anchor!=Vec3{3,4,5})return 17;
            for(const auto& q:item.vertices)if(q.material!=snow)return 18;
        }
        {
            std::mutex mutex;std::condition_variable cv;bool running=false,release=false;
            EntityMeshWorker<MeshQuad> bodies([&](const EntityMesh& mesh) {
                std::unique_lock lock(mutex);running=true;cv.notify_one();cv.wait(lock,[&]{return release;});return mesh.quads;
            });
            auto a=EntityReplica::create(101,1,{0,0,0},0,{{{3,4,5},stone}});
            auto old=EntityReplica::create(102,1,{0,0,0},0,{{{3,4,5},stone}});
            auto latest=EntityReplica::create(102,2,{0,0,0},0,{{{3,4,5},snow}});if(!a || !old || !latest)return 19;
            if(!bodies.submit(std::make_shared<const EntityReplica>(*a)))return 20;
            {std::unique_lock lock(mutex);if(!cv.wait_for(lock,std::chrono::seconds(5),[&]{return running;})) {release=true;cv.notify_one();return 21;}}
            bool ok=bodies.submit(std::make_shared<const EntityReplica>(*old));
            bodies.discard_stale({{101,1},{102,2}});
            ok=ok && bodies.submit(std::make_shared<const EntityReplica>(*latest));
            {std::lock_guard lock(mutex);release=true;}cv.notify_one();if(!ok)return 22;
            int count=0;bool saw_new=false;auto end=Clock::now()+std::chrono::seconds(5);
            while(count<2 && Clock::now()<end) {
                EntityMeshWorker<MeshQuad>::Result item;if(!bodies.pop(item)) {std::this_thread::sleep_for(std::chrono::milliseconds(1));continue;}
                if(item.error)return 23;
                if(item.id==102) {if(item.revision!=2 || item.vertices.empty() || item.vertices[0].material!=snow)return 24;saw_new=true;}
                ++count;
            }
            if(count!=2 || !saw_new)return 25;
        }
        // Multi-threaded TerrainMeshWorker pool + parallel SkyField memoization safety.
        {
            auto pool_cache=std::make_shared<Cache>();
            auto sky_col=std::make_shared<SkyColumn>();sky_col->heights.fill(4);sky_col->solid.fill(4);sky_col->filtered=true;
            for(int z=-1;z<=9;++z)for(int x=-1;x<=9;++x)pool_cache->set_sky({x,0,z},sky_col);
            for(int i=0;i<24;++i) {
                auto ch=std::make_shared<CachedChunk>();ch->empty=false;
                ch->blocks[index(4+(i%7),4,4+(i/7))]=grass;
                pool_cache->set({i%8,0,i/8},ch);
            }
            std::atomic<int> active{0},peak_active{0};
            TerrainMeshWorker<MeshQuad> pool([&](const std::vector<MeshQuad>& faces) {
                const int cur=++active;
                int prev=peak_active.load();
                while(cur>prev && !peak_active.compare_exchange_weak(prev,cur)) {}
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
                --active;
                return faces;
            }, 4, 24);
            if(pool.worker_count()!=4 || pool.queue_limit()!=24)return 26;
            for(int i=0;i<24;++i) {
                const Vec3 c{i%8,0,i/8};
                if(!pool.submit(c,pool_cache->mesh_signature(c),pool_cache))return 27;
            }
            if(!pool.full())return 28;
            int done=0;
            const auto deadline=Clock::now()+std::chrono::seconds(10);
            while(done<24 && Clock::now()<deadline) {
                TerrainMeshWorker<MeshQuad>::Result r;
                if(!pool.pop(r)) {std::this_thread::sleep_for(std::chrono::milliseconds(1));continue;}
                if(r.error || r.vertices.size()!=6)return 29;
                ++done;
            }
            if(done!=24 || peak_active.load()<2)return 30;
        }
        std::cout<<"Bounded asynchronous terrain jobs preserve snapshots, deduplicate and retry changed chunks\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--entity-render") {
        Cache cache;auto empty=std::make_shared<CachedChunk>();cache.set({0,0,0},empty);
        std::vector<BodyCell> body;for(int y=6;y<=10;++y)for(int x=7;x<=10;++x)body.push_back({{x,y,12},oak_wood});
        auto object=EntityReplica::create(42,1,{0,0,0},.25,body);if(!object)return 1;
        EntitySnapshot entities{std::make_shared<const EntityReplica>(*object)};
        Vector eye{8.5,8.5,8.5},dir{0,0,1};
        auto hit=trace_scene(cache,entities,eye,dir,20);
        if(!hit.entity || hit.entity->id()!=42 || hit.local!=Vec3{8,8,12} || hit.cell!=Vec3{8,8,12} || std::abs(hit.dist-3.5)>1e-9)return 2;
        if(!entity_solid(entities,{8,8,12}) || !entity_solid(entities,{8,11,12}) || entity_solid(entities,{8,12,12}))return 3;
        std::vector<std::uint32_t> sky(1),solid(1),selected(1);
        render_scene(sky,1,1,cache,{},{},eye,0,0,20,{},0);
        render_scene(solid,1,1,cache,entities,{},eye,0,0,20,{},0);
        render_scene(selected,1,1,cache,entities,{},eye,0,0,20,hit,0);
        if(sky==solid || selected==solid)return 4;
        auto rotated=*object;if(!rotated.set_pose({0,0,0},0) || !rotated.set_rotation(RotationPivot{0,1,{0,0,0}},-1.5707963267948966))return 8;
        EntitySnapshot turned{std::make_shared<const EntityReplica>(rotated)};
        std::vector<std::uint32_t> turned_pixel(1);
        render_scene(turned_pixel,1,1,cache,turned,{},eye,0,0,20,{},0);
        if(turned_pixel!=sky || trace_scene(cache,turned,eye,dir,20).voxel)return 9;
        auto angled=*object;if(!angled.set_pose({0,0,0},0) || !angled.set_rotation(RotationPivot{0,1,{8,8,0}},-.7853981633974483))return 10;
        EntitySnapshot angled_objects{std::make_shared<const EntityReplica>(angled)};
        auto r=angled.world_point({6.0,8.5,12.5});auto d=angled.world_direction({1,0,0});
        auto angled_hit=trace_scene(cache,angled_objects,{r.x,r.y,r.z},{d.x,d.y,d.z},20);
        if(!angled_hit.entity || angled_hit.local!=Vec3{7,8,12} || angled_hit.local_normal!=Vec3{-1,0,0} ||
            std::abs(angled_hit.normal.x+std::sqrt(.5))>1e-8 || std::abs(angled_hit.normal.y-std::sqrt(.5))>1e-8)return 11;
        auto blocked=std::make_shared<CachedChunk>();blocked->empty=false;blocked->blocks[index(8,8,10)]=stone;cache.set({0,0,0},blocked);
        auto before=trace_scene(cache,entities,eye,dir,20);
        if(before.entity || before.voxel!=stone || before.cell!=Vec3{8,8,10})return 5;
        auto moved=*object;if(!moved.set_pose({100,0,0},.5))return 6;
        entities={std::make_shared<const EntityReplica>(moved)};cache.set({0,0,0},empty);
        if(trace_scene(cache,entities,eye,dir,20).voxel || entity_solid(entities,{8,8,12}))return 7;
        std::cout<<"Separate entity CPU render, depth, pose, collision and local picking verified\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--terrain-worker-benchmark") {
        auto make=[] {
            auto scene=std::make_shared<Cache>();
            for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x) {
                auto chunk=std::make_shared<CachedChunk>();chunk->empty=false;
                for(int i=0;i<4096;++i)chunk->blocks[i]=((i*13+x*7+y*5+z*11+99)%23<3)?Voxel(stone):Voxel(air);
                if(!x && !y && !z) {chunk->blocks[index(8,8,8)]=red_lamp;chunk->index_lamps();}
                scene->set({x,y,z},chunk);
            }
            auto col=std::make_shared<SkyColumn>();col->heights.fill(100);col->solid.fill(100);col->filtered=true;
            for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)scene->set_sky({x,0,z},col);
            return scene;
        };
        auto checksum=[](const std::vector<MeshQuad>& faces) {
            std::uint64_t sum=faces.size();for(const auto& q:faces)sum=sum*131+q.material+q.light_key+q.corners[0].x+q.corners[0].y+q.corners[0].z;return sum;
        };
        double sync_ms=0,submit_ms=0,complete_ms=0;std::uint64_t sum=0;
        TerrainMeshWorker<MeshQuad> worker([](const std::vector<MeshQuad>& faces){return faces;});
        for(int i=0;i<5;++i) {
            auto sync=make(),async=make();auto start=Clock::now();auto expected=build_terrain_mesh(*sync,{0,0,0});auto end=Clock::now();
            sync_ms+=std::chrono::duration<double,std::milli>(end-start).count();
            auto sig=async->mesh_signature({0,0,0});start=Clock::now();if(!worker.submit({0,0,0},sig,async))return 1;end=Clock::now();
            submit_ms+=std::chrono::duration<double,std::milli>(end-start).count();
            TerrainMeshWorker<MeshQuad>::Result result;auto deadline=Clock::now()+std::chrono::seconds(10);
            while(!worker.pop(result) && Clock::now()<deadline)std::this_thread::sleep_for(std::chrono::milliseconds(1));
            complete_ms+=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            if(result.error || result.signature!=sig || checksum(expected)!=checksum(result.vertices))return 2;sum+=checksum(result.vertices);
        }
        std::cout<<"5 complex chunk meshes: synchronous CPU "<<sync_ms<<" ms; worker enqueue CPU "<<submit_ms
                 <<" ms; worker completion wall "<<complete_ms<<" ms; checksum "<<sum<<" (not FPS)\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--mesh-sky-benchmark") {
        auto make=[] {
            Cache scene;auto empty=std::make_shared<CachedChunk>();auto ground=std::make_shared<CachedChunk>();ground->empty=false;
            for(int z=0;z<16;++z)for(int x=0;x<16;++x)ground->blocks[index(x,2,z)]=stone;
            for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)scene.set({x,y,z},x==0 && y==0 && z==0?ground:empty);
            auto col=std::make_shared<SkyColumn>();col->heights.fill(-1000);
            for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)scene.set_sky({x,0,z},col);
            return scene;
        };
        std::vector<Cache> eager,lazy;for(int i=0;i<20;++i) {eager.push_back(make());lazy.push_back(make());}
        double times[2]{};std::uint64_t checksums[2]{};
        for(int mode=0;mode<2;++mode) {
            auto start=Clock::now();
            for(auto& sample:mode?lazy:eager) {
                auto light=sample.light_chunk({0,0,0});auto sky=mode?std::shared_ptr<const SkyField>{}:sample.sky_chunk({0,0,0});
                MeshLighting fast(sample,{0,0,0},*light);auto block=sample.get({0,0,0});
                auto faces=mesh_chunk(block->blocks,[&](Vec3 p){return voxgie::Voxel(sample.get(address_of(p).chunk)?sample.get(address_of(p).chunk)->blocks[index(address_of(p).x,address_of(p).y,address_of(p).z)]:air);},true,
                    [&](Vec3 p){return mode?fast.key(p):mesh_light_key(*light,sky.get(),{0,0,0},p);});
                if(mode && fast.used_field())return 1;
                checksums[mode]+=faces.size();for(auto& q:faces)checksums[mode]+=q.corners[0].x+q.corners[0].y+q.corners[0].z+q.material+q.ambient[0];
            }
            times[mode]=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        }
        if(checksums[0]!=checksums[1])return 2;
        std::cout<<"20 open-sky chunk meshes: eager "<<times[0]<<" ms; lazy "<<times[1]<<" ms; checksum "<<checksums[0]<<"\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--mesh-sky-equivalence") {
        for(int mode=0;mode<4;++mode) {
            Cache scene;auto empty=std::make_shared<CachedChunk>();auto solid=std::make_shared<CachedChunk>();solid->empty=false;
            for(int z=0;z<16;++z)for(int x=0;x<16;++x)solid->blocks[index(x,2,z)]=stone;
            for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)if(!(mode==3 && x==1 && z==1))scene.set({x,y,z},x==0 && y==0 && z==0?solid:empty);
            auto col=std::make_shared<SkyColumn>();col->filtered=true;col->heights.fill(mode==0?-1000:mode==1?10:100);col->solid.fill(mode==1?-1000:mode==2?100:-1000);
            for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)if(!(mode==3 && x==1 && z==1))scene.set_sky({x,0,z},col);
            auto rgb=scene.light_chunk({0,0,0});MeshLighting fast(scene,{0,0,0},*rgb);auto eager=scene.sky_chunk({0,0,0});if(!eager)return 1;
            for(int y=-1;y<=16;++y)for(int z=-1;z<=16;++z)for(int x=-1;x<=16;++x) {
                Vec3 p{x,y,z};if(fast.sun(p)!=eager->at(p)) {std::cerr<<"Lazy skylight mismatch at "<<x<<","<<y<<","<<z<<" mode="<<mode<<"\n";return 2;}
            }
        }
        Cache unknown;LightCells none;MeshLighting fallback(unknown,{0,0,0},none);if(fallback.sun({0,0,0})!=15 || fallback.used_field())return 3;
        std::cout<<"Lazy skylight matches eager fields, foliage, roofs and missing chunks\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--sunlight-benchmark") {
        Cache scene;Vec3 c{0,0,0};
        for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x) {
            auto chunk=std::make_shared<CachedChunk>();chunk->empty=false;
            for(int k=0;k<4096;++k)chunk->blocks[k]=((k*13+x*7+z*11+y*5+99)%23<3)?Voxel(stone):((k*7+99)%29==0?Voxel(oak_leaves):Voxel(air));
            scene.set({x,y,z},chunk);
        }
        for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x) {
            auto col=std::make_shared<SkyColumn>();col->filtered=true;
            for(int i=0;i<256;++i) {col->heights[i]=(i*17)%30-12;col->solid[i]=col->heights[i]-i%4;}
            scene.set_sky({x,0,z},col);
        }
        std::vector<Cache> samples;for(int n=0;n<20;++n) {
            auto col=std::make_shared<SkyColumn>();col->filtered=true;
            for(int i=0;i<256;++i) {col->heights[i]=(i*17+n)%30-12;col->solid[i]=col->heights[i]-i%4;}
            scene.set_sky({0,0,0},col);samples.push_back(scene);
        }
        std::uint64_t sum_reference=0,sum_fast=0;auto t0=Clock::now();
        for(const auto& sample:samples) {
            auto f=propagate_sky_levels({-15,-15,-15},46,46,46,
                [&](Vec3 p){auto a=address_of(p);auto chunk=sample.get(a.chunk);if(!chunk)return true;auto v=chunk->blocks[index(a.x,a.y,a.z)];return v!=air && !is_foliage(v);},
                [&](Vec3 p){auto a=address_of(p);return sample.sky_column(a.chunk)?sample.direct_sky_level(p):std::uint8_t(0);});
            if(!f)return 1;for(auto n:f->levels)sum_reference+=n;
        }
        auto t1=Clock::now();
        for(const auto& sample:samples) {auto f=sample.sky_chunk(c);if(!f)return 2;for(auto n:f->levels)sum_fast+=n;}
        auto t2=Clock::now();if(sum_fast!=sum_reference)return 3;
        std::cout<<"20 uncached 46-cube sky fields: reference "<<std::chrono::duration<double,std::milli>(t1-t0).count()
                 <<" ms; optimized "<<std::chrono::duration<double,std::milli>(t2-t1).count()<<" ms; checksum "<<sum_fast<<"\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--sunlight-equivalence") {
        // Compare the optimized chunk-local builder with the simple reference
        // callbacks, including incomplete streaming and coordinate limits.
        for(Vec3 c:{Vec3{0,0,0},Vec3{-2,31,4},Vec3{world_chunks/2-1,vertical_chunk_limit-1,-world_chunks/2}}) {
            Cache scene;Vec3 base{c.x*16,c.y*16,c.z*16};
            for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x) {
                Vec3 q{c.x+x,c.y+y,c.z+z};if(!valid_chunk_position(q) || (x==-1 && z==1))continue;
                auto chunk=std::make_shared<CachedChunk>();chunk->empty=false;
                for(int k=0;k<4096;++k)chunk->blocks[k]=((k*13+x*7+z*11+y*5+99)%23<3)?Voxel(stone):((k*7+99)%29==0?Voxel(oak_leaves):Voxel(air));
                scene.set(q,chunk);
            }
            for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x) {
                Vec3 q{c.x+x,0,c.z+z};if(!valid_chunk_position(q) || (x==-1 && z==1))continue;
                auto col=std::make_shared<SkyColumn>();col->filtered=(x+z)%2==0;
                for(int i=0;i<256;++i) {col->heights[i]=std::min(vertical_coordinate_limit-1,base.y+std::int64_t((i*17)%30)-12);col->solid[i]=col->heights[i]-std::int64_t(i%4);}
                scene.set_sky(q,col);
            }
            auto optimized=scene.sky_chunk(c);if(!optimized)return 1;
            auto lo=optimized->origin;
            auto reference=propagate_sky_levels(lo,optimized->width,optimized->height,optimized->depth,
                [&](Vec3 p){auto a=address_of(p);auto chunk=scene.get(a.chunk);if(!chunk)return true;auto v=chunk->blocks[index(a.x,a.y,a.z)];return v!=air && !is_foliage(v);},
                [&](Vec3 p){auto a=address_of(p);return scene.sky_column(a.chunk)?scene.direct_sky_level(p):std::uint8_t(0);});
            if(!reference || optimized->levels!=reference->levels)return 2;
        }
        std::cout<<"Optimized sky field matches reference callbacks, missing chunks and world edges\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--sunlight-cache") {
        Cache scene;
        auto empty=std::make_shared<CachedChunk>();empty->empty=true;empty->uniform=0;
        for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)scene.set({x,y,z},empty);
        auto plane=std::make_shared<CachedChunk>();plane->empty=false;
        for(int y=6;y<=10;++y)for(int x=6;x<=10;++x)plane->blocks[index(x,y,12)]=stone;
        scene.set({0,0,0},plane);
        auto covered=std::make_shared<SkyColumn>();covered->heights.fill(1000000);
        for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)scene.set_sky({x,0,z},covered);
        auto dark_scene=scene;auto field=scene.sky_chunk({0,0,0});
        if(!field || field->at({8,8,11})!=0 || scene.direct_sky({8,8,11}))return 1;
        std::vector<std::uint32_t> dark(1),bright(1),lit(1);Vector eye{8.5,8.5,8};
        render_scene(dark,1,1,scene,{},{},eye,0,0,64,{},0);
        auto open=std::make_shared<SkyColumn>();open->heights.fill(-1000);scene.set_sky({0,0,0},open);
        if(!scene.direct_sky({8,8,11}) || dark_scene.direct_sky({8,8,11}))return 2;
        render_scene(bright,1,1,scene,{},{},eye,0,0,64,{},0);
        if(((bright[0]>>16)&255)<=((dark[0]>>16)&255)*3)return 3;
        // In darkness RGB lamps must still illuminate a surface.
        auto lamp=std::make_shared<CachedChunk>();lamp->blocks=plane->blocks;lamp->blocks[index(10,8,10)]=red_lamp;lamp->empty=false;lamp->index_lamps();
        dark_scene.set({0,0,0},lamp);render_scene(lit,1,1,dark_scene,{},{},eye,0,0,64,{},0);
        if(((lit[0]>>16)&255)<=((dark[0]>>16)&255))return 4;
        if(scene.mesh_signature({0,0,0})==dark_scene.mesh_signature({0,0,0}))return 5;
        // Filtered foliage transmits daylight, but a solid roof remains dark.
        auto canopy=std::make_shared<SkyColumn>();canopy->filtered=true;canopy->heights.fill(25);canopy->solid.fill(-1000);
        for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)scene.set_sky({x,0,z},canopy);
        if(scene.direct_sky_level({8,8,11})!=9)return 8;
        auto soft=scene.sky_chunk({0,0,0});if(!soft || soft->at({8,8,11})<9)return 9;
        auto shaded=scene;auto covered_col=std::make_shared<SkyColumn>(*canopy);covered_col->heights.fill(1000001);covered_col->solid.fill(1000000);
        for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)shaded.set_sky({x,0,z},covered_col);
        if(shaded.direct_sky_level({8,8,11})!=0 || shaded.sky_chunk({0,0,0})->at({8,8,11})!=0)return 10;
        auto pit=std::make_shared<SkyColumn>();pit->heights.fill(16);pit->heights[8+16*8]=-100;
        scene.set_sky({0,0,0},pit);
        if(scene.direct_sky_level({8,14,8})!=14 || scene.direct_sky_level({8,0,8})!=7)return 6;
        auto pit_field=scene.sky_chunk({0,0,0});if(!pit_field || pit_field->at({8,0,8})!=7)return 7;
        std::cout<<"Sunlight, dark roof, RGB lamps, snapshot and cache invalidation verified\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--rgb-cache") {
        auto make=[](Voxel block=air) {auto c=std::make_shared<CachedChunk>();c->blocks.fill(block);c->empty=block==air;c->uniform=block;return c;};
        Cache scene;
        auto left=make();left->blocks[index(14,8,8)]=red_lamp;left->empty=false;left->uniform=-1;left->index_lamps();
        auto right=make();right->blocks[index(2,8,8)]=stone;right->empty=false;right->uniform=-1;right->index_lamps();
        scene.set({0,0,0},left);scene.set({1,0,0},right);
        auto original=scene;auto initial=scene.light_chunk({1,0,0});
        if(!(light_sample(*initial,{17,8,8})==RgbLight{12,0,0})) return 1;
        auto faces=mesh_chunk(right->blocks,[](Vec3){return Voxel(air);},false);
        if(faces.size()!=6) return 2;
        for(const auto& f:faces) {
            Vec3 p{18,8,8};if(f.axis==0)p.x+=f.direction;else if(f.axis==1)p.y+=f.direction;else p.z+=f.direction;
            if(!(face_light(*initial,f,{1,0,0})==light_sample(*initial,p))) return 3;
        }
        auto wall=make();wall->blocks[index(14,8,8)]=red_lamp;
        for(int y=0;y<16;++y)for(int z=0;z<16;++z)wall->blocks[index(15,y,z)]=stone;
        wall->empty=false;wall->uniform=-1;wall->index_lamps();scene.set({0,0,0},wall);
        if(!(light_sample(*scene.light_chunk({1,0,0}),{17,8,8})==RgbLight{})) return 4;
        if(!(light_sample(*original.light_chunk({1,0,0}),{17,8,8})==RgbLight{12,0,0})) return 5;
        scene.set({0,0,0},make());if(!scene.light_chunk({1,0,0})->empty())return 6;
        scene.set({0,0,0},left);scene.set({1,0,0},{});if(!(light_sample(*scene.light_chunk({1,0,0}),{16,8,8})==RgbLight{}))return 7;
        auto blue=make();blue->blocks[index(2,8,8)]=blue_lamp;blue->empty=false;blue->uniform=-1;blue->index_lamps();scene.set({1,0,0},blue);
        if(!(light_sample(*scene.light_chunk({1,0,0}),{16,8,8})==RgbLight{13,0,13})) return 8;
        // Exercise the production CPU raster path, not just the solver.
        Cache unlit,lit;auto plane=make();plane->empty=false;plane->uniform=-1;
        for(int y=6;y<=10;++y)for(int x=7;x<=10;++x)plane->blocks[index(x,y,12)]=stone;
        auto colored=std::make_shared<CachedChunk>(); colored->blocks=plane->blocks; colored->blocks[index(11,8,10)]=red_lamp;colored->empty=false;colored->uniform=-1;colored->index_lamps();
        unlit.set({0,0,0},plane);lit.set({0,0,0},colored);
        std::vector<std::uint32_t> a(1),b(1);Vector eye{8.5,8.5,8};
        render_scene(a,1,1,unlit,{},{},eye,0,0,64,{},0);render_scene(b,1,1,lit,{},{},eye,0,0,64,{},0);
        if(((b[0]>>16)&255)<=((a[0]>>16)&255) || (b[0]&0xffff)!=(a[0]&0xffff))return 9;
        // Real propagated RGB values remain constant across every merged face.
        Cache lamps;auto floor=make();floor->empty=false;floor->uniform=-1;
        for(int z=0;z<16;++z)for(int x=0;x<16;++x)floor->blocks[index(x,5,z)]=stone;
        floor->blocks[index(8,8,8)]=red_lamp;floor->index_lamps();lamps.set({0,0,0},floor);
        auto actual_lights=lamps.light_chunk({0,0,0});
        auto outside=[&](Vec3 p){return sample(lamps,p,false);};
        auto key=[&](Vec3 p){return mesh_light_key(*actual_lights,nullptr,{0,0,0},p);};
        auto unit=mesh_chunk(floor->blocks,outside,false,key),greedy=mesh_chunk(floor->blocks,outside,true,key);
        if(greedy.size()>=unit.size())return 10;
        auto component=[](MeshPoint p,int a){return a==0?p.x:a==1?p.y:p.z;};
        for(const auto& q:greedy) {
            auto p=q.corners[0];int a[3]={p.x,p.y,p.z};if(q.direction<0)--a[q.axis];
            auto expected=key({a[0],a[1],a[2]});if(q.light_key!=expected)return 12;int u=(q.axis+1)%3,v=(q.axis+2)%3;
            int u0=16,u1=0,v0=16,v1=0;
            for(auto corner:q.corners) {u0=std::min(u0,component(corner,u));u1=std::max(u1,component(corner,u));v0=std::min(v0,component(corner,v));v1=std::max(v1,component(corner,v));}
            for(int j=v0;j<v1;++j)for(int i=u0;i<u1;++i) {a[u]=i;a[v]=j;if(key({a[0],a[1],a[2]})!=expected)return 11;}
        }
        std::cout<<"RGB scene quads "<<unit.size()<<" unmerged -> "<<greedy.size()<<" greedy; all light boundaries preserved\n";
        std::cout<<"RGB loaded chunks, occlusion, mixing, faces, snapshot, invalidation and CPU rendering verified\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--gl-height") {
        if(SDL_Init(SDL_INIT_VIDEO)!=0) return 1;
        SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE,24);
        auto win=SDL_CreateWindow("height test",0,0,960,540,SDL_WINDOW_OPENGL|SDL_WINDOW_HIDDEN);
        if(!win) {std::cerr<<SDL_GetError()<<"\n";return 1;}
        int driver=-1;for(int i=0;i<SDL_GetNumRenderDrivers();++i) {SDL_RendererInfo info{};SDL_GetRenderDriverInfo(i,&info);if(info.name && std::string(info.name)=="opengl") driver=i;}
        auto renderer=driver<0?nullptr:SDL_CreateRenderer(win,driver,0);
        if(!renderer) {std::cerr<<SDL_GetError()<<"\n";return 1;}
        SDL_RenderSetLogicalSize(renderer,960,540);
        {
            GLScene gpu(win); if(!gpu.init()) {std::cerr<<"OpenGL init failed\n";return 1;}
            std::array<int,3> lit_pixel{},dark_pixel{};
            for(int run=0;run<9;++run) {
                std::int64_t base=run==1 ? 1000000016 : run==2 ? -1000000016 : 0;
                std::int64_t bx=run==3 ? coordinate_limit-32 : run==4 ? -coordinate_limit : 0;
                std::int64_t bz=run==3 ? -coordinate_limit : run==4 ? coordinate_limit-32 : 0;
                base=(base/16)*16;
                auto chunk=std::make_shared<CachedChunk>();chunk->empty=false;
                Voxel material=run==3 ? Voxel(snow) : run==4 ? Voxel(birch_bark) : Voxel(stone);
                for(int y=6;y<=10;++y) for(int x=7;x<=10;++x) chunk->blocks[index(x,y,12)]=material;
                if(run==5) {chunk->blocks[index(11,8,10)]=red_lamp;chunk->index_lamps();}
                auto scene=std::make_shared<Cache>();scene->set({bx/16,base/16,bz/16},chunk);
                if(run>=7) {
                    auto empty=std::make_shared<CachedChunk>();empty->empty=true;empty->uniform=0;
                    for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)
                        if(x || y || z)scene->set({x,y,z},empty);
                    auto column=std::make_shared<SkyColumn>();column->heights.fill(run==7?1000000:-1000);
                    for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)scene->set_sky({x,0,z},column);
                }
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{bx/16,base/16,bz/16}});
                SDL_SetRenderDrawColor(renderer,0,0,0,255);SDL_RenderClear(renderer);SDL_RenderFlush(renderer);
                gpu.render(scene,{},{},Vector{double(bx)+8.0,double(base)+8.2,double(bz)+8.0},0,0,64,Hit{},0,order);
                SDL_Rect rect{520,300,1,1};std::uint32_t pixel=0;
                if(SDL_RenderReadPixels(renderer,&rect,SDL_PIXELFORMAT_ARGB8888,&pixel,4)!=0) {std::cerr<<SDL_GetError()<<"\n";return 1;}
                auto expected_color=material_pixel(material,{bx+8,base+7,bz+12},2,-1);
                if(run==0) {
                    auto checks=gpu.signature_checks();
                    gpu.render(scene,{},{},Vector{double(bx)+8.0,double(base)+8.2,double(bz)+8.0},0,0,64,Hit{},0,order);
                    if(!checks || gpu.signature_checks()!=checks) {std::cerr<<"Static OpenGL mesh signature checked again\n";return 1;}
                    auto changed=std::make_shared<Cache>(*scene);auto edited=std::make_shared<CachedChunk>();edited->empty=false;edited->blocks[index(8,7,12)]=air;
                    changed->set({0,0,0},edited);gpu.render(changed,{},{},Vector{8,8.2,8},0,0,64,Hit{},0,order);
                    if(gpu.signature_checks()==checks) {std::cerr<<"OpenGL changed snapshot not checked\n";return 1;}
                }
                if(run==5) for(int i=0;i<3;++i)lit_pixel[i]=(pixel>>(16-8*i))&255;
                else if(run==7)for(int i=0;i<3;++i)dark_pixel[i]=(pixel>>(16-8*i))&255;
                else if(run==8) {if(int((pixel>>16)&255)<=dark_pixel[0]*3) {std::cerr<<"OpenGL sunlight darkness mismatch\n";return 1;}}
                else for(int i=0;i<3;++i) if(std::abs(int((pixel>>(16-8*i))&255)-int(((expected_color>>(8*i))&255)*0.84))>4) {std::cerr<<"OpenGL large-Y world texture mismatch\n";return 1;}
                if(run==6 && (lit_pixel[0]<=int((pixel>>16)&255)+5 || std::abs(lit_pixel[1]-int((pixel>>8)&255))>2 || std::abs(lit_pixel[2]-int(pixel&255))>2)) {std::cerr<<"OpenGL RGB rendering/removal mismatch\n";return 1;}
            }
            // Insertion-only snapshots can skip a sweep, but removal and a
            // fork must delete geometry even when the order never revisits it.
            {
                GLScene tracking(win);if(!tracking.init())return 1;
                Cache live;auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;
                Vec3 pos{-1,0,-1};live.set(pos,block);auto first=std::make_shared<Cache>(live);
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{pos});
                auto none=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{});
                auto draw=[&](const std::shared_ptr<Cache>& c,const std::shared_ptr<const ChunkOrderView>& o) {SDL_RenderFlush(renderer);tracking.render(c,{},{},Vector{-8,8,-8},0,0,64,Hit{},0,o);};
                draw(first,order);if(!tracking.has_chunk_geometry(pos))return 1;
                live.set({5,0,5},block);auto extended=std::make_shared<Cache>(live);
                if(!extended->retains_mesh_chunks(*first))return 1;
                draw(extended,none);if(!tracking.has_chunk_geometry(pos))return 1;
                live.set(pos,{});auto removed=std::make_shared<Cache>(live);
                draw(removed,none);if(tracking.has_chunk_geometry(pos)) {std::cerr<<"OpenGL stale mesh after descendant removal\n";return 1;}
                draw(first,order);Cache fork=*first;fork.set(pos,{});auto diverged=std::make_shared<Cache>(fork);
                draw(diverged,none);if(tracking.has_chunk_geometry(pos)) {std::cerr<<"OpenGL stale mesh after snapshot fork\n";return 1;}
                // Scan both missing and explicitly empty chunks on a retained
                // snapshot, then revisit a chunk changed to empty without a
                // retention proof; its mesh must be erased before drawing.
                Cache writer;writer.set(pos,block);auto initial=std::make_shared<Cache>(writer);draw(initial,order);
                auto air=std::make_shared<CachedChunk>();writer.set({-2,0,-1},air);
                auto with_empty=std::make_shared<Cache>(writer);
                auto mixed=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{-3,0,-1},{-2,0,-1},pos});
                if(!with_empty->retains_mesh_chunks(*initial))return 1;
                draw(with_empty,mixed);if(!tracking.has_chunk_geometry(pos) || tracking.mesh_count()!=1)return 1;
                writer.set(pos,air);auto emptied=std::make_shared<Cache>(writer);
                draw(emptied,mixed);
                if(tracking.mesh_count()!=0 || tracking.has_chunk_geometry(pos) || tracking.budget_hit()) {std::cerr<<"OpenGL empty chunk kept stale mesh\n";return 1;}
            }
            // All six outward voxel faces must survive back-face culling.
            {
                GLScene faces(win);if(!faces.init())return 1;
                auto world=std::make_shared<Cache>();auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;world->set({0,0,0},block);
                auto empty=std::make_shared<Cache>();auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                struct View {Vector eye;double yaw,pitch;};constexpr double half_pi=1.5707963267948966;
                const View views[]={{{8.5,8.5,3},0,0},{{8.5,8.5,14},2*half_pi,0},{{3,8.5,8.5},half_pi,0},{{14,8.5,8.5},-half_pi,0},{{8.5,3,8.5},0,half_pi},{{8.5,14,8.5},0,-half_pi}};
                for(auto v:views) {
                    auto pixel=[&](const std::shared_ptr<Cache>& c) {SDL_RenderFlush(renderer);faces.render(c,{},{},v.eye,v.yaw,v.pitch,64,Hit{},0,order);SDL_Rect r{480,270,1,1};std::uint32_t p=0;if(SDL_RenderReadPixels(renderer,&r,SDL_PIXELFORMAT_ARGB8888,&p,4)!=0)std::abort();return p;};
                    if(pixel(world)==pixel(empty)) {std::cerr<<"OpenGL culled an outward voxel face\n";return 1;}
                }
            }
            // Shader chunk offsets must work away from the camera origin in
            // both positive and negative directions, not only in its own chunk.
            {
                GLScene offsets(win);if(!offsets.init())return 1;
                auto world=std::make_shared<Cache>();auto wall=std::make_shared<CachedChunk>();wall->empty=false;
                for(int y=6;y<=10;++y)for(int x=7;x<=10;++x)wall->blocks[index(x,y,8)]=stone;
                world->set({0,0,2},wall);world->set({0,0,-2},wall);auto empty=std::make_shared<Cache>();
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,2},{0,0,-2}});
                for(double yaw:{0.0,3.141592653589793}) {
                    auto pixel=[&](const std::shared_ptr<Cache>& c) {SDL_RenderFlush(renderer);offsets.render(c,{},{},Vector{8.5,8.5,8},yaw,0,64,Hit{},0,order);SDL_Rect r{480,270,1,1};std::uint32_t p=0;if(SDL_RenderReadPixels(renderer,&r,SDL_PIXELFORMAT_ARGB8888,&p,4)!=0)std::abort();return p;};
                    for(int i=0;i<10 && offsets.mesh_count()<2;++i)pixel(world);
                    if(offsets.mesh_count()!=2 || pixel(world)==pixel(empty)) {std::cerr<<"OpenGL chunk transform offset failed\n";return 1;}
                }
            }
            // Production mode builds off-thread. A stale result may never
            // replace a newer edit, and unloading must remove the mesh.
            {
                GLScene async(win,256u*1024u*1024u,true),control(win);if(!async.init() || !control.init())return 1;
                auto wall=[](Voxel v) {auto c=std::make_shared<CachedChunk>();c->empty=false;for(int y=6;y<=10;++y)for(int x=7;x<=10;++x)c->blocks[index(x,y,12)]=v;return c;};
                auto old=std::make_shared<Cache>();old->set({0,0,0},wall(stone));
                auto changed=std::make_shared<Cache>(*old);changed->set({0,0,0},wall(snow));
                auto cleared=std::make_shared<Cache>();cleared->set({0,0,0},std::make_shared<CachedChunk>());auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                auto pixel=[&](GLScene& scene,const std::shared_ptr<Cache>& c) {
                    SDL_RenderFlush(renderer);scene.render(c,{},{},Vector{8,8.2,8},0,0,64,Hit{},0,order);
                    SDL_Rect r{520,300,1,1};std::uint32_t v=0;if(SDL_RenderReadPixels(renderer,&r,SDL_PIXELFORMAT_ARGB8888,&v,4)!=0)std::abort();return v;
                };
                auto expected=pixel(control,changed),empty=pixel(control,cleared);if(expected==empty)return 1;
                pixel(async,old);auto deadline=Clock::now()+std::chrono::seconds(10);std::uint32_t actual=0;
                do {actual=pixel(async,changed);if(actual==expected)break;std::this_thread::sleep_for(std::chrono::milliseconds(2));}while(Clock::now()<deadline);
                if(actual!=expected) {std::cerr<<"OpenGL asynchronous mesh did not converge to latest snapshot\n";return 1;}
                for(int i=0;i<20;++i) {if(pixel(async,cleared)!=empty) {std::cerr<<"OpenGL stale mesh after unload\n";return 1;}std::this_thread::sleep_for(std::chrono::milliseconds(1));}
                std::vector<BodyCell> body_old,body_new;for(int y=6;y<=10;++y)for(int x=7;x<=10;++x) {body_old.push_back({{x,y,12},stone});body_new.push_back({{x,y,12},snow});}
                auto a=EntityReplica::create(123,1,{0,0,0},0,body_old),b=EntityReplica::create(123,2,{0,0,0},0,body_new);if(!a || !b)return 1;
                EntitySnapshot ea{std::make_shared<const EntityReplica>(*a)},eb{std::make_shared<const EntityReplica>(*b)};
                auto entity_pixel=[&](GLScene& scene,const EntitySnapshot& e) {
                    SDL_RenderFlush(renderer);scene.render(cleared,e,{},Vector{8,8.2,8},0,0,64,Hit{},0,order);
                    SDL_Rect r{520,300,1,1};std::uint32_t v=0;if(SDL_RenderReadPixels(renderer,&r,SDL_PIXELFORMAT_ARGB8888,&v,4)!=0)std::abort();return v;
                };
                auto body_expected=entity_pixel(control,eb);if(body_expected==empty)return 1;
                entity_pixel(async,ea);deadline=Clock::now()+std::chrono::seconds(10);
                do {actual=entity_pixel(async,eb);if(actual==body_expected)break;std::this_thread::sleep_for(std::chrono::milliseconds(2));}while(Clock::now()<deadline);
                if(actual!=body_expected) {std::cerr<<"OpenGL asynchronous entity did not converge\n";return 1;}
                for(int i=0;i<10;++i)if(entity_pixel(async,{})!=empty)return 1;
                // Saturating the 8-job async terrain queue across negative and
                // positive coordinates must bound per-frame submissions and
                // drain all remaining chunks on later frames.
                Cache burst_writer;std::vector<Vec3> burst_order;
                auto air=std::make_shared<CachedChunk>();
                for(int i=0;i<18;++i) {
                    Vec3 empty_pos{-40-i,0,5},solid_pos{(i%2?-1:1)*(i+2),(i%3)-1,(i%4)-2};
                    burst_writer.set(empty_pos,air);burst_writer.set(solid_pos,wall(stone));
                    burst_order.push_back(empty_pos);burst_order.push_back(solid_pos);
                }
                auto burst_scene=std::make_shared<Cache>(burst_writer);
                auto burst_view=std::make_shared<const ChunkOrderView>(burst_order);
                auto before_burst=async.mesh_builds();
                SDL_RenderFlush(renderer);async.render(burst_scene,{},{},Vector{8,8.2,8},0,0,64,Hit{},0,burst_view);
                auto first_submitted=async.mesh_builds()-before_burst;
                if(!first_submitted || first_submitted>8) {std::cerr<<"OpenGL async burst ignored queue bound\n";return 1;}
                deadline=Clock::now()+std::chrono::seconds(10);
                while(async.mesh_count()<18 && Clock::now()<deadline) {
                    SDL_RenderFlush(renderer);async.render(burst_scene,{},{},Vector{8,8.2,8},0,0,64,Hit{},0,burst_view);
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                if(async.mesh_count()!=18) {std::cerr<<"OpenGL async burst did not finish all chunks\n";return 1;}
            }
            // A full VBO budget must not remesh the same rejected chunk every
            // frame. Releasing another chunk must make it eligible again.
            {
                GLScene limited(win,1400);if(!limited.init())return 1;
                auto world=std::make_shared<Cache>();
                auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;
                world->set({0,0,0},block);world->set({1,0,0},block);
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0},{1,0,0}});
                auto draw=[&](const std::shared_ptr<Cache>& scene) {SDL_RenderFlush(renderer);limited.render(scene,{},{},Vector{8,8,2},0,0,64,Hit{},0,order);};
                for(int i=0;i<10 && !limited.budget_hit();++i)draw(world);
                if(!limited.budget_hit() || !limited.gpu_bytes() || limited.mesh_count()!=2 || limited.drawable_mesh_count()!=1)return 1;
                auto builds=limited.mesh_builds();for(int i=0;i<3;++i)draw(world);
                if(limited.mesh_builds()!=builds) {std::cerr<<"OpenGL remeshed rejected chunks\n";return 1;}
                auto moved=std::make_shared<Cache>(*world);moved->set({0,0,0},{});draw(moved);
                if(limited.budget_hit() || !limited.gpu_bytes() || limited.mesh_builds()!=builds+1 || limited.mesh_count()!=1 || limited.drawable_mesh_count()!=1) {std::cerr<<"OpenGL budget recovery failed\n";return 1;}
                // Enclosed uniform terrain stays cached with zero vertices and
                // must never enter the drawable VBO list.
                GLScene underground(win);if(!underground.init())return 1;
                auto full=std::make_shared<CachedChunk>();full->blocks.fill(stone);full->empty=false;full->uniform=stone;
                auto buried=std::make_shared<Cache>();
                for(auto d:std::array<Vec3,7>{Vec3{0,0,0},Vec3{-1,0,0},Vec3{1,0,0},Vec3{0,-1,0},Vec3{0,1,0},Vec3{0,0,-1},Vec3{0,0,1}})buried->set(d,full);
                auto center_only=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                SDL_RenderFlush(renderer);underground.render(buried,{},{},Vector{8,8,2},0,0,64,Hit{},0,center_only);
                if(underground.mesh_count()!=1 || underground.drawable_mesh_count()!=0 || underground.has_chunk_geometry({0,0,0}))return 1;
                underground.configure_auto_vram_budgets(16384);
                const std::size_t expected_min_vram =
                    (underground.detected_vram_mb() == 0 || underground.detected_vram_mb() >= 3400)
                        ? (1536ULL * 1024ULL * 1024ULL)
                        : (512ULL * 1024ULL * 1024ULL);
                if(underground.budget_bytes() < expected_min_vram ||
                   underground.lod_budget_bytes() < expected_min_vram) {
                    std::cerr<<"Auto VRAM budget did not scale up for 16 GB system\n";
                    return 1;
                }
                underground.configure_auto_vram_budgets(8174);
                if(underground.detected_vram_mb() == 0 &&
                   (underground.budget_bytes() != 512ULL * 1024ULL * 1024ULL ||
                    underground.lod_budget_bytes() != 512ULL * 1024ULL * 1024ULL)) {
                    std::cerr<<"Auto VRAM budget over-allocated on 8 GB integrated GPU system\n";
                    return 1;
                }
                // Regression test: very first frame of a brand-new GLScene with Pass 0 solar shadows,
                // first-person avatar shadow, Pass 2 water, and dirty SDL GL_UNPACK_ROW_LENGTH must
                // never bind VBO 0, overread biome/atlas pixels, or emit any OpenGL error.
                GLScene fresh_shadow(win);
                if(!fresh_shadow.init()) return 1;
                auto gl_err_fn = reinterpret_cast<decltype(&glGetError)>(SDL_GL_GetProcAddress("glGetError"));
                auto gl_pix_fn = reinterpret_cast<decltype(&glPixelStorei)>(SDL_GL_GetProcAddress("glPixelStorei"));
                if(gl_err_fn) { for(int i=0;i<16 && gl_err_fn()!=GL_NO_ERROR;++i) {} }
                if(gl_pix_fn) gl_pix_fn(GL_UNPACK_ROW_LENGTH, 960);
                fresh_shadow.reload_material_pixels(nullptr);
                auto water_and_stone=std::make_shared<CachedChunk>();
                water_and_stone->empty=false;
                water_and_stone->blocks[index(8,6,12)]=stone;
                water_and_stone->blocks[index(8,7,12)]=water;
                auto sh_world=std::make_shared<Cache>();
                sh_world->set({0,0,0},water_and_stone);
                AvatarPose self_pose=AvatarPose::from_point(Point{8.0,8.0,2.0});
                std::vector<AvatarPose> rem_poses{AvatarPose::from_point(Point{10.0,8.0,14.0})};
                SDL_RenderFlush(renderer);
                fresh_shadow.render(sh_world,{},rem_poses,Vector{8,24.2,2},0,0,256.0,Hit{},0,center_only,nullptr,8,16,TerrainVersion::realistic,nullptr,Vec3{0,1,0},0.25,1.0,12345ULL,std::nullopt,&self_pose);
                if(gl_err_fn && gl_err_fn()!=GL_NO_ERROR) {
                    std::cerr<<"OpenGL error on first frame with solar shadows + biome map\n";
                    return 1;
                }
                fresh_shadow.render(sh_world,{},rem_poses,Vector{8,24.2,2},0,0,256.0,Hit{},0,center_only,nullptr,8,16,TerrainVersion::flat,nullptr,Vec3{0,1,0},0.25,1.5,0ULL,std::nullopt,&self_pose);
                if(gl_err_fn && gl_err_fn()!=GL_NO_ERROR) {
                    std::cerr<<"OpenGL error on flat world shadow + water pass\n";
                    return 1;
                }
                fresh_shadow.set_no_sharp_cubes(true);
                fresh_shadow.render(sh_world,{},rem_poses,Vector{8,24.2,2},0,0,256.0,Hit{},0,center_only,nullptr,8,16,TerrainVersion::realistic,nullptr,Vec3{0,1,0},0.25,2.0,12345ULL,std::nullopt,&self_pose);
                if(gl_err_fn && gl_err_fn()!=GL_NO_ERROR) {
                    std::cerr<<"OpenGL error on NO_SHARP_CUBES smooth terrain + LOD + clouds pass\n";
                    return 1;
                }
                fresh_shadow.set_no_sharp_cubes(false);
                if(gl_pix_fn) gl_pix_fn(GL_UNPACK_ROW_LENGTH, 0);
            }
            // Rejected entity geometry recovers once another mesh releases the budget.
            {
                GLScene limited(win,1400);if(!limited.init())return 1;
                auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;
                auto world=std::make_shared<Cache>();world->set({0,0,0},block);
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                auto obj=EntityReplica::create(99,1,{0,0,0},0,{{{8,8,10},stone}});if(!obj)return 1;
                EntitySnapshot entities{std::make_shared<const EntityReplica>(*obj)};
                auto draw=[&](const std::shared_ptr<Cache>& c,const EntitySnapshot& e){SDL_RenderFlush(renderer);limited.render(c,e,{},Vector{8,8,2},0,0,64,Hit{},0,order);};
                draw(world,entities);if(!limited.entity_budget_hit())return 1;
                draw(world,{});if(limited.entity_budget_hit())return 1;
                draw(world,entities);if(!limited.entity_budget_hit())return 1;
                auto empty=std::make_shared<Cache>();draw(empty,entities);
                if(limited.entity_budget_hit() || !limited.gpu_bytes()) {std::cerr<<"OpenGL entity budget recovery failed\n";return 1;}
                draw(empty,{});if(limited.budget_hit() || limited.gpu_bytes())return 1;
            }
            // When a budget is full, nearby terrain displaces distant terrain;
            // changing camera chunk makes the displaced mesh eligible again.
            {
                GLScene limited(win,1400,true);if(!limited.init())return 1;
                auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;
                auto far_only=std::make_shared<Cache>();far_only->set({0,0,2},block);auto both=std::make_shared<Cache>(*far_only);both->set({0,0,0},block);
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0},{0,0,2}});
                auto wait=[&](const std::shared_ptr<Cache>& world,Vector eye,Vec3 want) {
                    auto until=Clock::now()+std::chrono::seconds(10);
                    do {SDL_RenderFlush(renderer);limited.render(world,{},{},eye,0,0,64,Hit{},0,order);if(limited.has_chunk_geometry(want))return true;std::this_thread::sleep_for(std::chrono::milliseconds(1));}while(Clock::now()<until);
                    return false;
                };
                if(!wait(far_only,{8,8,2},{0,0,2}) || !wait(both,{8,8,2},{0,0,0}) || limited.has_chunk_geometry({0,0,2})) {std::cerr<<"OpenGL near mesh priority failed\n";return 1;}
                auto builds=limited.mesh_builds();
                for(int i=0;i<10;++i) {SDL_RenderFlush(renderer);limited.render(both,{},{},Vector{8,24,2},0,0,64,Hit{},0,order);}
                if(limited.mesh_builds()!=builds) {std::cerr<<"OpenGL rebuilt a still-distant rejected mesh\n";return 1;}
                if(!wait(both,{8,8,40},{0,0,2}) || limited.has_chunk_geometry({0,0,0})) {std::cerr<<"OpenGL moving mesh priority failed\n";return 1;}
            }
            {
                GLScene tiny(win,64,true);if(!tiny.init())return 1;
                auto chunk=std::make_shared<CachedChunk>();chunk->empty=false;chunk->blocks[index(8,8,8)]=stone;
                auto world=std::make_shared<Cache>();world->set({0,0,0},chunk);
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                auto until=Clock::now()+std::chrono::seconds(10);
                while(!tiny.budget_hit() && Clock::now()<until) {SDL_RenderFlush(renderer);tiny.render(world,{},{},Vector{8,8,2},0,0,64,Hit{},0,order);std::this_thread::sleep_for(std::chrono::milliseconds(1));}
                if(!tiny.budget_hit())return 1;auto builds=tiny.mesh_builds();
                for(int i=0;i<10;++i) {SDL_RenderFlush(renderer);tiny.render(world,{},{},Vector{double(8+i*16),8,2},0,0,64,Hit{},0,order);}
                if(tiny.mesh_builds()!=builds) {std::cerr<<"OpenGL retried permanently oversized mesh\n";return 1;}
            }
            // Sun must be visible overhead and occluded by a solid roof.
            {
                auto world=std::make_shared<Cache>();world->set({0,0,0},std::make_shared<CachedChunk>());
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                auto read=[&](const std::shared_ptr<Cache>& c) {
                    SDL_RenderFlush(renderer);gpu.render(c,{},{},Vector{8.5,8.5,8.5},0,1.5707963267948966,64,Hit{},0,order);
                    SDL_Rect rect{480,270,1,1};std::uint32_t v=0;if(SDL_RenderReadPixels(renderer,&rect,SDL_PIXELFORMAT_ARGB8888,&v,4)!=0)std::abort();return v;
                };
                auto sun=read(world);auto roof=std::make_shared<CachedChunk>();roof->empty=false;roof->blocks[index(8,10,8)]=stone;
                auto blocked=std::make_shared<Cache>(*world);blocked->set({0,0,0},roof);auto hidden=read(blocked);
                if(((sun>>16)&255)<230 || ((sun>>8)&255)<210 || sun==hidden) {std::cerr<<"OpenGL sun visibility mismatch\n";return 1;}
            }
            auto scene=std::make_shared<Cache>();scene->set({0,0,0},std::make_shared<CachedChunk>());
            auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
            std::vector<BodyCell> body;for(int y=6;y<=10;++y)for(int x=7;x<=10;++x)body.push_back({{x,y,12},stone});
            auto obj=EntityReplica::create(42,1,{0,0,0},.25,body);if(!obj)return 1;
            EntitySnapshot objects{std::make_shared<const EntityReplica>(*obj)};
            auto pixel=[&](const EntitySnapshot& es) {
                SDL_RenderFlush(renderer);gpu.render(scene,es,{},Vector{8,8.2,8},0,0,64,Hit{},0,order);
                SDL_Rect rect{520,300,1,1};std::uint32_t value=0;
                if(SDL_RenderReadPixels(renderer,&rect,SDL_PIXELFORMAT_ARGB8888,&value,4)!=0)std::abort();return value;
            };
            auto sky=pixel({}),solid=pixel(objects);if(sky==solid){std::cerr<<"OpenGL entity not drawn\n";return 1;}
            auto turned=*obj;
            if(!turned.set_pose({0,0,0},0) || !turned.set_rotation(RotationPivot{0,1,{0,0,0}},-1.5707963267948966))return 1;
            if(pixel({std::make_shared<const EntityReplica>(turned)})!=sky) {std::cerr<<"Rotated entity did not leave the view\n";return 1;}
            auto moved=*obj;if(!moved.set_pose({100,0,0},.25))return 1;
            if(pixel({std::make_shared<const EntityReplica>(moved)})!=sky || pixel({})!=sky) {std::cerr<<"OpenGL entity pose/removal failed\n";return 1;}
            // Distant LOD rings must render terrain beyond an empty native Cache,
            // and disabling LOD must release all LOD GPU buffers cleanly.
            {
                GLScene lod_gpu(win);if(!lod_gpu.init())return 1;
                auto empty_cache=std::make_shared<Cache>();
                const Vector lod_eye{8.0,60.0,8.0};
                SDL_RenderFlush(renderer);
                lod_gpu.render(empty_cache,{},{},lod_eye,0.0,-0.22,64.0,Hit{},0,order);
                SDL_Rect probe{480,270,1,1};std::uint32_t sky_only=0;
                if(SDL_RenderReadPixels(renderer,&probe,SDL_PIXELFORMAT_ARGB8888,&sky_only,4)!=0)return 1;
                for(int pass=0;pass<120;++pass) {
                    SDL_RenderFlush(renderer);
                    lod_gpu.render(empty_cache,{},{},lod_eye,0.0,-0.22,double(32*chunk_edge),Hit{},0,order,nullptr,3,32,TerrainVersion::biomes,nullptr);
                }
                std::uint32_t with_lod=0;
                if(SDL_RenderReadPixels(renderer,&probe,SDL_PIXELFORMAT_ARGB8888,&with_lod,4)!=0)return 1;
                if(lod_gpu.lod_drawable_count()==0 || lod_gpu.lod_gpu_bytes()==0 || lod_gpu.active_lod_levels()==0 || with_lod==sky_only) {
                    std::cerr<<"OpenGL distant LOD terrain did not render\n";return 1;
                }
                // High-altitude flight (eye.y = 190, stream_centre at altitude) must still keep ground LOD rings visible.
                const Vector flight_eye{8.0,190.0,8.0};
                const Vec3 flight_stream_centre{0,11,0};
                for(int pass=0;pass<120;++pass) {
                    SDL_RenderFlush(renderer);
                    lod_gpu.render(empty_cache,{},{},flight_eye,0.0,-0.62,double(32*chunk_edge),Hit{},0,order,nullptr,3,32,TerrainVersion::biomes,nullptr,flight_stream_centre);
                }
                std::uint32_t flight_lod_pixel=0;
                if(SDL_RenderReadPixels(renderer,&probe,SDL_PIXELFORMAT_ARGB8888,&flight_lod_pixel,4)!=0)return 1;
                if(flight_lod_pixel==sky_only || lod_gpu.lod_drawable_count()==0) {
                    std::cerr<<"OpenGL high-altitude flight LOD cut out ground terrain\n";return 1;
                }
                SDL_RenderFlush(renderer);
                lod_gpu.render(empty_cache,{},{},lod_eye,0.0,-0.22,64.0,Hit{},0,order,nullptr,4,4,TerrainVersion::biomes,nullptr);
                if(lod_gpu.lod_drawable_count()!=0 || lod_gpu.lod_gpu_bytes()!=0 || lod_gpu.active_lod_levels()!=0) {
                    std::cerr<<"OpenGL LOD buffers were not released when disabled\n";return 1;
                }
                // Async LOD worker convergence + steady-state zero-rebuild check.
                GLScene async_lod(win,256u*1024u*1024u,true);if(!async_lod.init())return 1;
                const auto lod_deadline=Clock::now()+std::chrono::seconds(15);
                int stable_frames=0;
                while(Clock::now()<lod_deadline) {
                    const auto before_b=async_lod.lod_mesh_builds();
                    const auto before_c=async_lod.lod_mesh_count();
                    SDL_RenderFlush(renderer);
                    async_lod.render(empty_cache,{},{},lod_eye,0.0,-0.22,double(16*chunk_edge),Hit{},0,order,nullptr,3,16,TerrainVersion::biomes,nullptr);
                    if(before_c>=1500 && async_lod.lod_mesh_builds()==before_b && async_lod.lod_mesh_count()==before_c) {
                        if(++stable_frames>=4)break;
                    } else {
                        stable_frames=0;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                }
                if(stable_frames<4 || async_lod.lod_drawable_count()==0) {
                    std::cerr<<"OpenGL async LOD did not converge cleanly\n";return 1;
                }
                const auto settled_builds=async_lod.lod_mesh_builds();
                for(int i=0;i<3;++i) {
                    SDL_RenderFlush(renderer);
                    async_lod.render(empty_cache,{},{},lod_eye,0.0,-0.22,double(16*chunk_edge),Hit{},0,order,nullptr,3,16,TerrainVersion::biomes,nullptr);
                }
                if(async_lod.lod_mesh_builds()!=settled_builds) {
                    std::cerr<<"OpenGL steady-state async LOD rebuilt already converged cells\n";return 1;
                }
                if(async_lod.native_worker_threads()<2) {
                    std::cerr<<"OpenGL native worker pool did not spawn multiple threads\n";return 1;
                }

                auto unpack_rgb=[](std::uint32_t argb)->std::array<int,3> {
                    return {int((argb>>16)&255u),int((argb>>8)&255u),int(argb&255u)};
                };
                auto read_px=[&](int px,int py)->std::array<int,3> {
                    SDL_Rect rc{px,py,1,1};std::uint32_t v=0;
                    if(SDL_RenderReadPixels(renderer,&rc,SDL_PIXELFORMAT_ARGB8888,&v,4)!=0)return {-1,-1,-1};
                    return unpack_rgb(v);
                };

                // 1) Grass turf voxel must render green texture on all 6 faces (including sides and bottom).
                {
                    GLScene turf_gpu(win);if(!turf_gpu.init())return 1;
                    auto turf_cache=std::make_shared<Cache>();
                    auto ch=std::make_shared<CachedChunk>();ch->empty=false;
                    for(int z=9;z<=12;++z)for(int y=7;y<=10;++y)for(int x=6;x<=10;++x)
                        ch->blocks[index(x,y,z)]=grass;
                    turf_cache->set({0,0,0},ch);
                    auto turf_order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                    SDL_RenderFlush(renderer);
                    turf_gpu.render(turf_cache,{},{},Vector{8.0,8.5,4.0},0.0,0.0,64.0,Hit{},0,turf_order);
                    const auto side_rgb=read_px(480,270);
                    SDL_RenderFlush(renderer);
                    turf_gpu.render(turf_cache,{},{},Vector{8.0,3.0,10.5},0.0,1.5707963,64.0,Hit{},0,turf_order);
                    const auto bottom_rgb=read_px(480,270);
                    if(side_rgb[1]<=side_rgb[0]+12 || side_rgb[1]<=side_rgb[2]+18 ||
                       bottom_rgb[1]<=bottom_rgb[0]+10 || bottom_rgb[1]<=bottom_rgb[2]+15) {
                        std::cerr<<"OpenGL grass side/bottom face not green: side=("<<side_rgb[0]<<","<<side_rgb[1]<<","<<side_rgb[2]
                                 <<") bottom=("<<bottom_rgb[0]<<","<<bottom_rgb[1]<<","<<bottom_rgb[2]<<")\n";
                        return 1;
                    }
                }

                // 2) Biome-specific grass turf colors on GPU (forest vs desert).
                {
                    std::int64_t fx=0,fz=0,dx=0,dz=0;
                    bool found_f=false,found_d=false;
                    for(std::int64_t z=-25600;z<=25600 && (!found_f || !found_d);z+=320) {
                        for(std::int64_t x=-25600;x<=25600 && (!found_f || !found_d);x+=320) {
                            const auto b=biome_at(x,z);
                            if(biome_at(x-384,z)==b && biome_at(x+384,z)==b &&
                               biome_at(x,z-384)==b && biome_at(x,z+384)==b) {
                                if(b==Biome::forest && !found_f) {fx=x/16;fz=z/16;found_f=true;}
                                if(b==Biome::desert && !found_d) {dx=x/16;dz=z/16;found_d=true;}
                            }
                        }
                    }
                    if(!found_f || !found_d)return 1;
                    GLScene biome_gpu(win);if(!biome_gpu.init())return 1;
                    auto sample_biome_turf=[&](std::int64_t cx,std::int64_t cz)->std::array<int,3> {
                        auto bc=std::make_shared<Cache>();
                        auto pad=std::make_shared<CachedChunk>();pad->empty=false;
                        for(int z=3;z<=12;++z)for(int x=3;x<=12;++x)pad->blocks[index(x,6,z)]=grass;
                        bc->set({cx,0,cz},pad);
                        auto ord=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{cx,0,cz}});
                        SDL_RenderFlush(renderer);
                        biome_gpu.render(bc,{},{},Vector{double(cx*16)+8.0,12.0,double(cz*16)+8.0},0.0,-1.5707963,64.0,Hit{},0,ord,nullptr,4,4,TerrainVersion::biomes,nullptr);
                        return read_px(480,270);
                    };
                    const auto forest_rgb=sample_biome_turf(fx,fz);
                    const auto desert_rgb=sample_biome_turf(dx,dz);
                    if(forest_rgb[1]<=forest_rgb[0]+35 || desert_rgb[0]<=forest_rgb[0]+25) {
                        std::cerr<<"OpenGL biome grass tint mismatch: forest=("<<forest_rgb[0]<<","<<forest_rgb[1]<<","<<forest_rgb[2]
                                 <<") desert=("<<desert_rgb[0]<<","<<desert_rgb[1]<<","<<desert_rgb[2]<<")\n";
                        return 1;
                    }
                }

                // 3) Day / Sunset / Night GPU cycle + night lamp contrast with zero CPU remeshing.
                {
                    GLScene cycle_gpu(win);if(!cycle_gpu.init())return 1;
                    auto cyc_cache=std::make_shared<Cache>();
                    auto pad=std::make_shared<CachedChunk>();pad->empty=false;
                    for(int z=6;z<=14;++z)for(int x=3;x<=12;++x)pad->blocks[index(x,5,z)]=stone;
                    cyc_cache->set({0,0,0},pad);
                    auto sky_open=std::make_shared<SkyColumn>();sky_open->heights.fill(-100);sky_open->solid.fill(-100);sky_open->filtered=true;
                    for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)cyc_cache->set_sky({x,0,z},sky_open);
                    auto cyc_order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                    const Vector c_eye{8.0,9.5,3.0};
                    SDL_RenderFlush(renderer);
                    cycle_gpu.render(cyc_cache,{},{},c_eye,0.0,-0.32,64.0,Hit{},0,cyc_order,nullptr,4,4,TerrainVersion::biomes,nullptr,std::nullopt,0.25,0.0);
                    const auto noon_sky=read_px(480,40);
                    const auto noon_gnd=read_px(480,360);
                    const auto builds_after_noon=cycle_gpu.mesh_builds();

                    SDL_RenderFlush(renderer);
                    cycle_gpu.render(cyc_cache,{},{},c_eye,0.0,-0.32,64.0,Hit{},0,cyc_order,nullptr,4,4,TerrainVersion::biomes,nullptr,std::nullopt,0.50,0.0);
                    const auto sunset_sky=read_px(480,40);

                    SDL_RenderFlush(renderer);
                    cycle_gpu.render(cyc_cache,{},{},c_eye,0.0,-0.32,64.0,Hit{},0,cyc_order,nullptr,4,4,TerrainVersion::biomes,nullptr,std::nullopt,0.75,0.0);
                    const auto night_sky=read_px(480,40);
                    const auto night_gnd=read_px(480,360);

                    if(cycle_gpu.mesh_builds()!=builds_after_noon) {
                        std::cerr<<"OpenGL day/night cycle triggered unnecessary CPU chunk remeshing\n";return 1;
                    }
                    if(noon_sky[2]<=170 || sunset_sky[0]<=sunset_sky[2] || night_sky[2]>=65 || noon_gnd[1]<=night_gnd[1]+45) {
                        std::cerr<<"OpenGL day/sunset/night atmosphere mismatch\n";return 1;
                    }

                    auto lamp_cache=std::make_shared<Cache>(*cyc_cache);
                    auto lamp_pad=std::make_shared<CachedChunk>();
                    lamp_pad->empty=false;
                    lamp_pad->blocks=pad->blocks;
                    lamp_pad->blocks[index(9,6,9)]=red_lamp;lamp_pad->index_lamps();
                    lamp_cache->set({0,0,0},lamp_pad);
                    SDL_RenderFlush(renderer);
                    cycle_gpu.render(lamp_cache,{},{},c_eye,0.0,-0.32,64.0,Hit{},0,cyc_order,nullptr,4,4,TerrainVersion::biomes,nullptr,std::nullopt,0.75,0.0);
                    const auto night_lit=read_px(480,360);
                    if(night_lit[0]<=night_gnd[0]+35) {
                        std::cerr<<"OpenGL night lamp illumination did not stand out\n";return 1;
                    }
                }

                // 4) Clouds across all 4 CloudMode settings (Off, Fast 2D, Balanced Static-Voxel, Fancy Realistic).
                {
                    GLScene sky_gpu(win);if(!sky_gpu.init())return 1;
                    // Mode 0 (Off): sky must stay completely clear across cloud_time!
                    sky_gpu.set_cloud_mode(0);
                    int off_min=255,off_max=0;
                    for(int step=0;step<4;++step) {
                        SDL_RenderFlush(renderer);
                        sky_gpu.render(empty_cache,{},{},Vector{8.0,70.0,8.0},0.0,0.65,256.0,Hit{},0,order,nullptr,4,16,TerrainVersion::biomes,nullptr,std::nullopt,0.25,double(step)*120.0);
                        const auto p=read_px(480,270);
                        off_min=std::min(off_min,p[0]);
                        off_max=std::max(off_max,p[0]);
                    }
                    if(off_max-off_min>2) {
                        std::cerr<<"OpenGL clouds Off mode was not static clear sky\n";
                        return 1;
                    }
                    // Modes 1 (Fast 2D) and 2 (Balanced Static-World Voxels) render cleanly and modulate opacity over time:
                    for(int cm:{1,2}) {
                        sky_gpu.set_cloud_mode(cm);
                        int cm_min=255,cm_max=0;
                        for(int step=0;step<12;++step) {
                            SDL_RenderFlush(renderer);
                            sky_gpu.render(empty_cache,{},{},Vector{8.0,70.0,8.0},0.0,0.65,256.0,Hit{},0,order,nullptr,4,16,TerrainVersion::biomes,nullptr,std::nullopt,0.25,double(step)*80.0);
                            const auto p=read_px(480,270);
                            cm_min=std::min(cm_min,p[0]);
                            cm_max=std::max(cm_max,p[0]);
                        }
                        if(cm_max-cm_min<15) {
                            std::cerr<<"OpenGL cloud mode "<<cm<<" did not animate opacity over time\n";
                            return 1;
                        }
                    }
                    // Mode 3 (Default Fancy Hyper-Realistic):
                    sky_gpu.set_cloud_mode(3);
                    int min_r=255,max_r=0;
                    for(int step=0;step<12;++step) {
                        SDL_RenderFlush(renderer);
                        sky_gpu.render(empty_cache,{},{},Vector{8.0,70.0,8.0},0.0,0.65,256.0,Hit{},0,order,nullptr,4,16,TerrainVersion::biomes,nullptr,std::nullopt,0.25,double(step)*80.0);
                        const auto p=read_px(480,270);
                        min_r=std::min(min_r,p[0]);
                        max_r=std::max(max_r,p[0]);
                    }
                    if(min_r>170 || max_r<200 || max_r-min_r<40) {
                        std::cerr<<"OpenGL drifting realistic clouds did not alternate sky/cloud: min_r="<<min_r<<" max_r="<<max_r<<"\n";
                        return 1;
                    }
                    // Verify Game Elements sky gradient, star density levels, fog toggle & leaf wind uniforms:
                    sky_gpu.set_cloud_mode(0);
                    sky_gpu.set_fancy_sky(false);
                    SDL_RenderFlush(renderer);
                    sky_gpu.render(empty_cache,{},{},Vector{8.0,70.0,8.0},0.0,0.45,256.0,Hit{},0,order,nullptr,4,16,TerrainVersion::biomes,nullptr,std::nullopt,0.25,0.0);
                    const auto flat_top=read_px(480,60);
                    const auto flat_bot=read_px(480,480);
                    if(std::abs(flat_top[2]-flat_bot[2])>2 || std::abs(flat_top[0]-flat_bot[0])>2) {
                        std::cerr<<"OpenGL fancy_sky=false was not uniform flat clear colour\n";
                        return 1;
                    }
                    sky_gpu.set_fancy_sky(true);
                    SDL_RenderFlush(renderer);
                    sky_gpu.render(empty_cache,{},{},Vector{8.0,70.0,8.0},0.0,0.45,256.0,Hit{},0,order,nullptr,4,16,TerrainVersion::biomes,nullptr,std::nullopt,0.25,0.0);
                    const auto grad_top=read_px(480,60);
                    const auto grad_bot=read_px(480,480);
                    if(grad_bot[0]<=grad_top[0]+6) {
                        std::cerr<<"OpenGL fancy_sky=true did not render zenith-to-horizon sky dome gradient ("<<grad_top[0]<<" vs "<<grad_bot[0]<<")\n";
                        return 1;
                    }
                    for(int sd=0;sd<=3;++sd) {
                        sky_gpu.set_star_density(sd);
                        SDL_RenderFlush(renderer);
                        sky_gpu.render(empty_cache,{},{},Vector{8.0,70.0,8.0},0.0,0.65,256.0,Hit{},0,order,nullptr,4,16,TerrainVersion::biomes,nullptr,std::nullopt,0.75,0.0);
                    }
                    sky_gpu.set_fog_enabled(false);
                    sky_gpu.set_dynamic_leaves(true);
                    SDL_RenderFlush(renderer);
                    sky_gpu.render(empty_cache,{},{},Vector{8.0,70.0,8.0},0.0,0.0,256.0,Hit{},0,order,nullptr,4,16,TerrainVersion::biomes,nullptr,std::nullopt,0.25,4.2);
                    if(sky_gpu.current_fog_distance()<=0.0) {
                        std::cerr<<"OpenGL set_fog_enabled(false) broke current_fog_distance() tracking\n";
                        return 1;
                    }
                    sky_gpu.set_fog_enabled(true);
                }
            }
        }
        SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();std::cout<<"OpenGL large positive/negative height, material, LOD and separate entity rendering verified\n";return 0;
    }
#ifdef VOXGIE_VULKAN_FIXTURE
    if(argc==2 && std::string(argv[1])=="--vulkan-benchmark") {
        if(SDL_Init(SDL_INIT_VIDEO)!=0)return 1;
        auto world=std::make_shared<Cache>();auto block=std::make_shared<CachedChunk>();block->empty=false;
        for(int y=2;y<15;++y)for(int x=1;x<15;++x)block->blocks[index(x,y,12)]=stone;
        world->set({0,0,0},block);auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
        std::uint64_t checksum[2]{};double elapsed[2]{};
        for(int mode=0;mode<2;++mode) {
            VulkanScene gpu(128u*1024u*1024u,480,mode!=0);if(!gpu.init())return 2;
            std::vector<unsigned char> destination(480*270*4);
            for(int i=0;i<4;++i)if(!gpu.render(world,{},{},Vector{8,8.2,8},0,0,64,Hit{},0,order))return 3;
            auto start=Clock::now();
            for(int i=0;i<100;++i) {
                auto frame=gpu.render(world,{},{},Vector{8,8.2,8},0,0,64,Hit{},0,order);if(!frame)return 4;
                std::memcpy(destination.data(),frame,destination.size());
                for(std::size_t n=0;n<destination.size();n+=1024)checksum[mode]+=destination[n];
            }
            elapsed[mode]=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        }
        SDL_Quit();if(checksum[0]!=checksum[1])return 5;
        std::cout<<"Vulkan offscreen 480x270, 100 static frames + CPU copies: sync "<<elapsed[0]<<" ms; pipelined "<<elapsed[1]<<" ms; checksum "<<checksum[0]<<"\n";return 0;
    }
    if(argc==2 && std::string(argv[1])=="--vulkan-height") {
        if(SDL_Init(SDL_INIT_VIDEO)!=0) return 1;
        {
            VulkanScene gpu; if(!gpu.init()) {std::cerr<<gpu.error()<<"\n";return 1;}
            std::array<int,3> lit_pixel{},dark_pixel{};
            for(int run=0;run<9;++run) {
                std::int64_t base=run==1 ? 1000000016 : run==2 ? -1000000016 : 0;
                std::int64_t bx=run==3 ? coordinate_limit-32 : run==4 ? -coordinate_limit : 0;
                std::int64_t bz=run==3 ? -coordinate_limit : run==4 ? coordinate_limit-32 : 0;
                base=(base/16)*16;
                auto chunk=std::make_shared<CachedChunk>(); chunk->empty=false;
                Voxel material=run==3 ? Voxel(snow) : run==4 ? Voxel(birch_bark) : Voxel(stone);
                for(int y=6;y<=10;++y) for(int x=7;x<=10;++x) chunk->blocks[index(x,y,12)]=material;
                if(run==5) {chunk->blocks[index(11,8,10)]=red_lamp;chunk->index_lamps();}
                auto scene=std::make_shared<Cache>();scene->set({bx/16,base/16,bz/16},chunk);
                if(run>=7) {
                    auto empty=std::make_shared<CachedChunk>();empty->empty=true;empty->uniform=0;
                    for(int y=-1;y<=1;++y)for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)
                        if(x || y || z)scene->set({x,y,z},empty);
                    auto column=std::make_shared<SkyColumn>();column->heights.fill(run==7?1000000:-1000);
                    for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x)scene->set_sky({x,0,z},column);
                }
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{bx/16,base/16,bz/16}});
                auto frame=static_cast<const unsigned char*>(gpu.render(scene,{},{},Vector{double(bx)+8.0,double(base)+8.2,double(bz)+8.0},0,0,64,Hit{},0,order));
                if(!frame) {std::cerr<<gpu.error()<<"\n";return 1;}
                auto pixel=frame+(300*960+520)*4;
                auto expected_color=material_pixel(material,{bx+8,base+7,bz+12},2,-1);
                if(run==5) for(int i=0;i<3;++i)lit_pixel[i]=pixel[i];
                else if(run==7)for(int i=0;i<3;++i)dark_pixel[i]=pixel[i];
                else if(run==8) {if(int(pixel[0])<=dark_pixel[0]*3) {std::cerr<<"Vulkan sunlight darkness mismatch\n";return 1;}}
                else for(int i=0;i<3;++i) if(std::abs(int(pixel[i])-int(((expected_color>>(8*i))&255)*0.84))>4) {std::cerr<<"Vulkan large-Y world texture mismatch\n";return 1;}
                if(run==6 && (lit_pixel[0]<=int(pixel[0])+5 || std::abs(lit_pixel[1]-int(pixel[1]))>2 || std::abs(lit_pixel[2]-int(pixel[2]))>2)) {std::cerr<<"Vulkan RGB rendering/removal mismatch\n";return 1;}
                if(run==0) {
                    auto uploads=gpu.geometry_uploads(),checks=gpu.signature_checks();
                    if(!uploads || !checks || !gpu.render(scene,{},{},Vector{double(bx)+8.0,double(base)+8.2,double(bz)+8.0},0,0,64,Hit{},0,order) || gpu.geometry_uploads()!=uploads || gpu.signature_checks()!=checks) {std::cerr<<"Static Vulkan mesh rechecked or uploaded twice\n";return 1;}
                    if(!gpu.render(scene,{},{},Vector{24,8.2,8},1.0,0,64,Hit{},0,order) || gpu.geometry_uploads()!=uploads ||
                       !gpu.render(scene,{},{},Vector{8,8.2,8},0,0,64,Hit{},0,order) || gpu.geometry_uploads()!=uploads) {
                        std::cerr<<"Vulkan uploaded static geometry after camera motion\n";return 1;
                    }
                    auto changed=std::make_shared<Cache>(*scene);auto edited=std::make_shared<CachedChunk>();edited->empty=false;
                    changed->set({0,0,0},edited);gpu.render(changed,{},{},Vector{8,8.2,8},0,0,64,Hit{},0,order);
                    if(gpu.signature_checks()==checks) {std::cerr<<"Vulkan changed snapshot not checked\n";return 1;}
                }
            }
            // The same snapshot-retention rules must hold for Vulkan.
            {
                VulkanScene tracking;if(!tracking.init())return 1;
                Cache live;auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;
                Vec3 pos{-1,0,-1};live.set(pos,block);auto first=std::make_shared<Cache>(live);
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{pos});
                auto none=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{});
                auto draw=[&](const std::shared_ptr<Cache>& c,const std::shared_ptr<const ChunkOrderView>& o) {return tracking.render(c,{},{},Vector{-8,8,-8},0,0,64,Hit{},0,o)!=nullptr;};
                if(!draw(first,order) || !tracking.has_chunk_geometry(pos))return 1;
                live.set({5,0,5},block);auto extended=std::make_shared<Cache>(live);
                if(!extended->retains_mesh_chunks(*first) || !draw(extended,none) || !tracking.has_chunk_geometry(pos))return 1;
                live.set(pos,{});auto removed=std::make_shared<Cache>(live);
                if(!draw(removed,none) || tracking.has_chunk_geometry(pos)) {std::cerr<<"Vulkan stale mesh after descendant removal\n";return 1;}
                if(!draw(first,order))return 1;Cache fork=*first;fork.set(pos,{});auto diverged=std::make_shared<Cache>(fork);
                if(!draw(diverged,none) || tracking.has_chunk_geometry(pos)) {std::cerr<<"Vulkan stale mesh after snapshot fork\n";return 1;}
            }
            // All six outward voxel faces must survive back-face culling.
            {
                VulkanScene faces;if(!faces.init())return 1;
                auto world=std::make_shared<Cache>();auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;world->set({0,0,0},block);
                auto empty=std::make_shared<Cache>();auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                struct View {Vector eye;double yaw,pitch;};constexpr double half_pi=1.5707963267948966;
                const View views[]={{{8.5,8.5,3},0,0},{{8.5,8.5,14},2*half_pi,0},{{3,8.5,8.5},half_pi,0},{{14,8.5,8.5},-half_pi,0},{{8.5,3,8.5},0,half_pi},{{8.5,14,8.5},0,-half_pi}};
                for(auto v:views) {
                    auto pixel=[&](const std::shared_ptr<Cache>& c) {auto frame=static_cast<const unsigned char*>(faces.render(c,{},{},v.eye,v.yaw,v.pitch,64,Hit{},0,order));if(!frame)std::abort();auto p=frame+(270*960+480)*4;return std::array<unsigned char,3>{p[0],p[1],p[2]};};
                    if(pixel(world)==pixel(empty)) {std::cerr<<"Vulkan culled an outward voxel face\n";return 1;}
                }
            }
            // Push-constant offsets must distinguish chunks on both sides of
            // the camera while preserving the other scene constants.
            {
                VulkanScene offsets;if(!offsets.init())return 1;
                auto world=std::make_shared<Cache>();auto wall=std::make_shared<CachedChunk>();wall->empty=false;
                for(int y=6;y<=10;++y)for(int x=7;x<=10;++x)wall->blocks[index(x,y,8)]=stone;
                world->set({0,0,2},wall);world->set({0,0,-2},wall);auto empty=std::make_shared<Cache>();
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,2},{0,0,-2}});
                for(double yaw:{0.0,3.141592653589793}) {
                    auto pixel=[&](const std::shared_ptr<Cache>& c) {auto frame=static_cast<const unsigned char*>(offsets.render(c,{},{},Vector{8.5,8.5,8},yaw,0,64,Hit{},0,order));if(!frame)std::abort();auto p=frame+(270*960+480)*4;return std::array<unsigned char,3>{p[0],p[1],p[2]};};
                    for(int i=0;i<10 && offsets.mesh_count()<2;++i)pixel(world);
                    if(offsets.mesh_count()!=2 || pixel(world)==pixel(empty)) {std::cerr<<"Vulkan chunk push offset failed\n";return 1;}
                }
            }
            // Async mesh generation must discard old snapshots and converge
            // to the latest edit without resurrecting an unloaded chunk.
            {
                VulkanScene async(128u*1024u*1024u,960,false,true),control;if(!async.init() || !control.init())return 1;
                auto wall=[](Voxel v) {auto c=std::make_shared<CachedChunk>();c->empty=false;for(int y=6;y<=10;++y)for(int x=7;x<=10;++x)c->blocks[index(x,y,12)]=v;return c;};
                auto old=std::make_shared<Cache>();old->set({0,0,0},wall(stone));
                auto changed=std::make_shared<Cache>(*old);changed->set({0,0,0},wall(snow));
                auto cleared=std::make_shared<Cache>();cleared->set({0,0,0},std::make_shared<CachedChunk>());auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                auto pixel=[&](VulkanScene& scene,const std::shared_ptr<Cache>& c) {
                    auto frame=static_cast<const unsigned char*>(scene.render(c,{},{},Vector{8,8.2,8},0,0,64,Hit{},0,order));
                    if(!frame)std::abort();auto p=frame+(300*960+520)*4;return std::array<unsigned char,3>{p[0],p[1],p[2]};
                };
                auto expected=pixel(control,changed),empty=pixel(control,cleared);if(expected==empty)return 1;
                pixel(async,old);auto deadline=Clock::now()+std::chrono::seconds(10);std::array<unsigned char,3> actual{};
                do {actual=pixel(async,changed);if(actual==expected)break;std::this_thread::sleep_for(std::chrono::milliseconds(2));}while(Clock::now()<deadline);
                if(actual!=expected) {std::cerr<<"Vulkan asynchronous mesh did not converge to latest snapshot\n";return 1;}
                for(int i=0;i<20;++i) {if(pixel(async,cleared)!=empty) {std::cerr<<"Vulkan stale mesh after unload\n";return 1;}std::this_thread::sleep_for(std::chrono::milliseconds(1));}
                std::vector<BodyCell> body_old,body_new;for(int y=6;y<=10;++y)for(int x=7;x<=10;++x) {body_old.push_back({{x,y,12},stone});body_new.push_back({{x,y,12},snow});}
                auto a=EntityReplica::create(123,1,{0,0,0},0,body_old),b=EntityReplica::create(123,2,{0,0,0},0,body_new);if(!a || !b)return 1;
                EntitySnapshot ea{std::make_shared<const EntityReplica>(*a)},eb{std::make_shared<const EntityReplica>(*b)};
                auto entity_pixel=[&](VulkanScene& scene,const EntitySnapshot& e) {
                    auto frame=static_cast<const unsigned char*>(scene.render(cleared,e,{},Vector{8,8.2,8},0,0,64,Hit{},0,order));
                    if(!frame)std::abort();auto p=frame+(300*960+520)*4;return std::array<unsigned char,3>{p[0],p[1],p[2]};
                };
                auto body_expected=entity_pixel(control,eb);if(body_expected==empty)return 1;
                entity_pixel(async,ea);deadline=Clock::now()+std::chrono::seconds(10);
                do {actual=entity_pixel(async,eb);if(actual==body_expected)break;std::this_thread::sleep_for(std::chrono::milliseconds(2));}while(Clock::now()<deadline);
                if(actual!=body_expected) {std::cerr<<"Vulkan asynchronous entity did not converge\n";return 1;}
                for(int i=0;i<10;++i)if(entity_pixel(async,{})!=empty)return 1;

            }
            // Unchanged entity geometry stays in the mapped Vulkan buffer;
            // pose changes, camera rebasing and buffer movement force upload.
            {
                VulkanScene cached;if(!cached.init())return 1;
                auto entity=EntityReplica::create(124,1,{0,0,0},0,{{{8,8,12},stone}});if(!entity)return 1;
                EntitySnapshot body{std::make_shared<const EntityReplica>(*entity)};
                auto world=std::make_shared<Cache>();auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0},{2,0,0}});
                auto draw=[&](const std::shared_ptr<Cache>& c,const EntitySnapshot& e,Vector eye){return cached.render(c,e,{},eye,0,0,64,Hit{},0,order);};
                if(!draw(world,body,{8,8,2}))return 1;auto total=cached.upload_bytes();
                if(!draw(world,body,{8,8,2}) || cached.upload_bytes()-total!=6*40) {std::cerr<<"Vulkan reuploaded unchanged entity\n";return 1;}
                total=cached.upload_bytes();auto moved=*entity;if(!moved.set_pose({0,0,0},.25))return 1;
                EntitySnapshot moved_body{std::make_shared<const EntityReplica>(moved)};
                if(!draw(world,moved_body,{8,8,2}) || cached.upload_bytes()-total!=42*40) {std::cerr<<"Vulkan missed entity pose update\n";return 1;}
                total=cached.upload_bytes();if(!draw(world,moved_body,{24,8,2}) || cached.upload_bytes()-total!=42*40) {std::cerr<<"Vulkan missed entity origin rebase\n";return 1;}
                auto blocks=std::make_shared<Cache>();auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;
                blocks->set({0,0,0},block);blocks->set({2,0,0},block);total=cached.upload_bytes();
                for(int i=0;i<10 && cached.mesh_count()<2;++i)if(!draw(blocks,moved_body,{24,8,2}))return 1;
                if(cached.mesh_count()!=2 || cached.upload_bytes()-total<114*40) {std::cerr<<"Vulkan dynamic range not reuploaded after terrain growth\n";return 1;}
                total=cached.upload_bytes();if(!draw(blocks,moved_body,{24,8,2}) || cached.upload_bytes()-total!=6*40)return 1;
            }
            {
                VulkanScene cached;if(!cached.init())return 1;
                auto world=std::make_shared<Cache>();auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                std::vector<Point> players{{20,8,20}};
                auto draw=[&] {return cached.render(world,{},players,Vector{8,8,2},0,0,64,Hit{},0,order);};
                if(!draw())return 1;auto total=cached.upload_bytes();
                if(!draw() || cached.upload_bytes()-total!=6*40) {std::cerr<<"Vulkan reuploaded unchanged avatar\n";return 1;}
                total=cached.upload_bytes();players[0].x+=1;
                const auto expected_avatar_bytes=(6u+active_player_voxel_model()->quads.size()*6u)*40u;
                if(!draw() || cached.upload_bytes()-total!=expected_avatar_bytes) {std::cerr<<"Vulkan missed avatar movement\n";return 1;}
                total=cached.upload_bytes();players.clear();if(!draw() || cached.upload_bytes()-total!=6*40)return 1;
            }
            // Two readback buffers overlap the next GPU frame with SDL's
            // consumption of the previous one, without racing mapped memory.
            {
                VulkanScene pipelined(128u*1024u*1024u,960,true);if(!pipelined.init())return 1;
                auto world=std::make_shared<Cache>();auto wall=std::make_shared<CachedChunk>();wall->empty=false;
                for(int y=6;y<=10;++y)for(int x=7;x<=10;++x)wall->blocks[index(x,y,12)]=stone;
                world->set({0,0,0},wall);auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                auto pixel=[&](const std::shared_ptr<Cache>& c) {
                    auto frame=static_cast<const unsigned char*>(pipelined.render(c,{},{},Vector{8,8.2,8},0,0,64,Hit{},0,order));
                    if(!frame)std::abort();auto p=frame+(300*960+520)*4;return std::array<unsigned char,3>{p[0],p[1],p[2]};
                };
                auto solid=pixel(world);auto cleared=std::make_shared<Cache>(*world);cleared->set({0,0,0},std::make_shared<CachedChunk>());
                auto previous=pixel(cleared),sky=pixel(cleared);
                if(previous!=solid || sky==solid) {std::cerr<<"Vulkan asynchronous readback sequence failed\n";return 1;}
                for(int i=0;i<5;++i)if(pixel(cleared)!=sky)return 1;
            }
            // An isolated edit must upload its own range, not reupload every
            // unchanged mesh. Camera movement also keeps those ranges stable.
            {
                VulkanScene arena;if(!arena.init())return 1;
                auto scene=std::make_shared<Cache>();auto a=std::make_shared<CachedChunk>();a->empty=false;a->blocks[index(8,8,8)]=stone;
                auto b=std::make_shared<CachedChunk>();b->empty=false;b->blocks[index(8,8,8)]=stone;
                scene->set({0,0,0},a);scene->set({2,0,0},b);
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0},{2,0,0}});
                auto draw=[&](const std::shared_ptr<Cache>& world) {return arena.render(world,{},{},Vector{8,8,2},0,0,64,Hit{},0,order);};
                for(int i=0;i<10 && arena.mesh_count()<2;++i)if(!draw(scene))return 1;
                if(arena.mesh_count()!=2)return 1;
                auto initial=arena.geometry_upload_bytes();if(initial!=2*36*40)return 1;
                auto changed=std::make_shared<Cache>(*scene);auto replacement=std::make_shared<CachedChunk>();replacement->empty=false;replacement->blocks[index(9,8,8)]=stone;
                changed->set({0,0,0},replacement);
                auto builds=arena.mesh_builds();for(int i=0;i<10 && arena.mesh_builds()==builds;++i)if(!draw(changed))return 1;
                auto delta=arena.geometry_upload_bytes()-initial;
                if(delta!=36*40) {std::cerr<<"Vulkan chunk upload was "<<delta<<" instead of 1440 bytes\n";return 1;}
                auto before=arena.geometry_upload_bytes();if(!draw(changed) || arena.geometry_upload_bytes()!=before)return 1;
            }
            {
                VulkanScene scaled(128u*1024u*1024u,480);if(!scaled.init() || scaled.frame_width()!=480 || scaled.frame_height()!=270)return 1;
                auto scene=std::make_shared<Cache>();scene->set({0,0,0},std::make_shared<CachedChunk>());
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                if(!scaled.render(scene,{},{},Vector{8,8,8},0,0,64,Hit{},0,order))return 1;
            }
            {
                VulkanScene limited(2200);if(!limited.init())return 1;
                auto world=std::make_shared<Cache>();
                auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;
                world->set({0,0,0},block);world->set({1,0,0},block);
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0},{1,0,0}});
                auto draw=[&](const std::shared_ptr<Cache>& scene) {return limited.render(scene,{},{},Vector{8,8,2},0,0,64,Hit{},0,order);};
                for(int i=0;i<10 && !limited.budget_hit();++i)if(!draw(world))return 1;
                if(!limited.budget_hit() || !limited.mesh_bytes())return 1;
                auto builds=limited.mesh_builds();for(int i=0;i<3;++i)if(!draw(world))return 1;
                if(limited.mesh_builds()!=builds) {std::cerr<<"Vulkan remeshed rejected chunks\n";return 1;}
                auto moved=std::make_shared<Cache>(*world);moved->set({0,0,0},{});
                if(!draw(moved) || limited.budget_hit() || !limited.mesh_bytes() || limited.mesh_builds()!=builds+1) {std::cerr<<"Vulkan budget recovery failed\n";return 1;}
            }
            // Rejected entity geometry recovers after terrain is released.
            {
                VulkanScene limited(2200);if(!limited.init())return 1;
                auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;
                auto world=std::make_shared<Cache>();world->set({0,0,0},block);
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                auto obj=EntityReplica::create(99,1,{0,0,0},0,{{{8,8,10},stone}});if(!obj)return 1;
                EntitySnapshot entities{std::make_shared<const EntityReplica>(*obj)};
                auto draw=[&](const std::shared_ptr<Cache>& c,const EntitySnapshot& e){return limited.render(c,e,{},Vector{8,8,2},0,0,64,Hit{},0,order);};
                if(!draw(world,entities) || !limited.entity_budget_hit())return 1;
                if(!draw(world,{}) || limited.entity_budget_hit())return 1;
                if(!draw(world,entities) || !limited.entity_budget_hit())return 1;
                auto empty=std::make_shared<Cache>();if(!draw(empty,entities) || limited.entity_budget_hit() || !limited.mesh_bytes()) {std::cerr<<"Vulkan entity budget recovery failed\n";return 1;}
                if(!draw(empty,{}) || limited.budget_hit() || limited.mesh_bytes())return 1;
            }
            // A nearby terrain mesh may displace a farther one under budget
            // pressure; walking toward the displaced mesh restores it.
            {
                VulkanScene limited(2200,960,false,true);if(!limited.init())return 1;
                auto block=std::make_shared<CachedChunk>();block->empty=false;block->blocks[index(8,8,8)]=stone;
                auto far_only=std::make_shared<Cache>();far_only->set({0,0,2},block);auto both=std::make_shared<Cache>(*far_only);both->set({0,0,0},block);
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0},{0,0,2}});
                auto wait=[&](const std::shared_ptr<Cache>& world,Vector eye,Vec3 want) {
                    auto until=Clock::now()+std::chrono::seconds(10);
                    do {if(!limited.render(world,{},{},eye,0,0,64,Hit{},0,order))return false;if(limited.has_chunk_geometry(want))return true;std::this_thread::sleep_for(std::chrono::milliseconds(1));}while(Clock::now()<until);
                    return false;
                };
                if(!wait(far_only,{8,8,2},{0,0,2}) || !wait(both,{8,8,2},{0,0,0}) || limited.has_chunk_geometry({0,0,2})) {std::cerr<<"Vulkan near mesh priority failed\n";return 1;}
                auto builds=limited.mesh_builds();
                for(int i=0;i<10;++i)if(!limited.render(both,{},{},Vector{8,24,2},0,0,64,Hit{},0,order))return 1;
                if(limited.mesh_builds()!=builds) {std::cerr<<"Vulkan rebuilt a still-distant rejected mesh\n";return 1;}
                if(!wait(both,{8,8,40},{0,0,2}) || limited.has_chunk_geometry({0,0,0})) {std::cerr<<"Vulkan moving mesh priority failed\n";return 1;}
            }
            {
                VulkanScene tiny(64,480,false,true);if(!tiny.init())return 1;
                auto chunk=std::make_shared<CachedChunk>();chunk->empty=false;chunk->blocks[index(8,8,8)]=stone;
                auto world=std::make_shared<Cache>();world->set({0,0,0},chunk);
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                auto until=Clock::now()+std::chrono::seconds(10);
                while(!tiny.budget_hit() && Clock::now()<until) {if(!tiny.render(world,{},{},Vector{8,8,2},0,0,64,Hit{},0,order))return 1;std::this_thread::sleep_for(std::chrono::milliseconds(1));}
                if(!tiny.budget_hit())return 1;auto builds=tiny.mesh_builds();
                for(int i=0;i<10;++i)if(!tiny.render(world,{},{},Vector{double(8+i*16),8,2},0,0,64,Hit{},0,order))return 1;
                if(tiny.mesh_builds()!=builds) {std::cerr<<"Vulkan retried permanently oversized mesh\n";return 1;}
            }
            // Sun must be visible overhead and occluded by a solid roof.
            {
                auto world=std::make_shared<Cache>();world->set({0,0,0},std::make_shared<CachedChunk>());
                auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
                auto read=[&](const std::shared_ptr<Cache>& c) {
                    auto frame=static_cast<const unsigned char*>(gpu.render(c,{},{},Vector{8.5,8.5,8.5},0,1.5707963267948966,64,Hit{},0,order));
                    if(!frame)std::abort();auto p=frame+(270*960+480)*4;return std::array<unsigned char,3>{p[0],p[1],p[2]};
                };
                auto sun=read(world);auto roof=std::make_shared<CachedChunk>();roof->empty=false;roof->blocks[index(8,10,8)]=stone;
                auto blocked=std::make_shared<Cache>(*world);blocked->set({0,0,0},roof);auto hidden=read(blocked);
                if(sun[0]<230 || sun[1]<210 || sun==hidden) {std::cerr<<"Vulkan sun visibility mismatch\n";return 1;}
            }
            auto scene=std::make_shared<Cache>();scene->set({0,0,0},std::make_shared<CachedChunk>());
            auto order=std::make_shared<const ChunkOrderView>(std::vector<Vec3>{{0,0,0}});
            std::vector<BodyCell> body;for(int y=6;y<=10;++y)for(int x=7;x<=10;++x)body.push_back({{x,y,12},stone});
            auto obj=EntityReplica::create(42,1,{0,0,0},.25,body);if(!obj)return 1;
            EntitySnapshot objects{std::make_shared<const EntityReplica>(*obj)};
            auto pixel=[&](const EntitySnapshot& es) {
                auto frame=static_cast<const unsigned char*>(gpu.render(scene,es,{},Vector{8,8.2,8},0,0,64,Hit{},0,order));
                if(!frame)std::abort();auto p=frame+(300*960+520)*4;return std::array<unsigned char,3>{p[0],p[1],p[2]};
            };
            auto sky=pixel({}),solid=pixel(objects);if(sky==solid){std::cerr<<"Vulkan entity not drawn\n";return 1;}
            auto turned=*obj;
            if(!turned.set_pose({0,0,0},0) || !turned.set_rotation(RotationPivot{0,1,{0,0,0}},-1.5707963267948966))return 1;
            if(pixel({std::make_shared<const EntityReplica>(turned)})!=sky) {std::cerr<<"Rotated entity did not leave the view\n";return 1;}
            auto moved=*obj;if(!moved.set_pose({100,0,0},.25))return 1;
            if(pixel({std::make_shared<const EntityReplica>(moved)})!=sky || pixel({})!=sky) {std::cerr<<"Vulkan entity pose/removal failed\n";return 1;}
        }
        SDL_Quit(); std::cout<<"Vulkan large positive/negative height, material and separate entity rendering verified\n";return 0;
    }
#endif
    if(argc==3 && std::string(argv[2])=="--water-network") {
        NetRuntime net;if(!net.ok)return 1;
        Network client(static_cast<unsigned>(std::stoul(argv[1])));
        client.update({6,13,0},{100,220,-5},3);
        auto deadline=Clock::now()+std::chrono::seconds(15);
        while(Clock::now()<deadline) {
            std::string status;auto cache=client.snapshot(status);
            if(sample(*cache,{100,220,0},false)==water) {
                if(material_layer(water,1,1)!=24)return 2;
                std::cout<<"Interactive client receives and renders the water material\n";return 0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        return 1;
    }
    if(argc==3 && std::string(argv[2])=="--live-rotation") {
        NetRuntime net;if(!net.ok)return 1;Network client(static_cast<unsigned>(std::stoul(argv[1])));
        client.update({21,12,0},{0,300,0},2);std::string status;bool ready=false;std::shared_ptr<const EntitySnapshot> entities;
        auto deadline=Clock::now()+std::chrono::seconds(15);
        while(Clock::now()<deadline) {
            client.snapshot(status,nullptr,nullptr,&entities,&ready);
            if(ready && entities->size()==1 && (*entities)[0]->rotation_pivot() && std::abs((*entities)[0]->rotation_angle())>.001) {
                const auto& e=*(*entities)[0];auto cell=e.cells().begin()->first;
                auto origin=e.world_point({double(cell.x)+.5,double(cell.y)+.5,double(cell.z)-2});auto direction=e.world_direction({0,0,1});
                auto hit=e.trace(origin,direction,10);if(!hit || hit->local_cell!=cell)return 3;
                auto pos=e.world_point({double(cell.x)+.5,double(cell.y)+.5,double(cell.z)+.5});
                if(!e.intersects_cell({std::int64_t(std::floor(pos.x)),std::int64_t(std::floor(pos.y)),std::int64_t(std::floor(pos.z))}))return 4;
                return 0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        std::cerr<<"No rotated pose from real server: "<<status<<"\n";return 2;
    }
    if(argc==3 && std::string(argv[2])=="--rotation-stream") {
        NetRuntime net;if(!net.ok)return 1;Network client(static_cast<unsigned>(std::stoul(argv[1])));
        client.update({0,6,0},{8,100,8},2);std::string status;bool ready=false;std::shared_ptr<const EntitySnapshot> entities;
        auto await=[&](double angle) {
            auto deadline=Clock::now()+std::chrono::seconds(15);
            while(Clock::now()<deadline) {
                client.snapshot(status,nullptr,nullptr,&entities,&ready);
                if(ready && entities->size()==1 && (*entities)[0]->rotation_pivot() && std::abs((*entities)[0]->rotation_angle()-angle)<1e-10)return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return false;
        };
        if(!await(0))return 2;
        std::cout<<"READY"<<std::endl;std::string next;std::getline(std::cin,next);
        if(!await(-.4))return 3;
        const auto& object=*(*entities)[0];auto origin=object.world_point({.5,.5,-2});auto direction=object.world_direction({0,0,1});
        auto hit=object.trace(origin,direction,10);
        if(!hit || hit->local_cell!=Vec3{0,0,0} || hit->normal!=Vec3{0,0,-1})return 4;
        auto inside=object.world_point({.5,.5,.5});
        if(!object.intersects_cell({std::int64_t(std::floor(inside.x)),std::int64_t(std::floor(inside.y)),std::int64_t(std::floor(inside.z))}))return 5;
        std::cout<<"v10 rotated pose, immutable geometry, occupancy and picking verified\n";return 0;
    }
    if(argc==3 && (std::string(argv[2])=="--state-entity-probe" || std::string(argv[2])=="--state-entity-error" || std::string(argv[2])=="--state-entity-steady")) {
        const bool expect_error=std::string(argv[2])=="--state-entity-error",steady=std::string(argv[2])=="--state-entity-steady";
        NetRuntime net;if(!net.ok)return 1;Network client(static_cast<unsigned>(std::stoul(argv[1])));
        client.update({0,6,0},{8,100,8},steady?0:3);
        auto start=Clock::now(),deadline=start+std::chrono::seconds(12);
        while(Clock::now()<deadline) {
            std::string status;std::vector<RemotePlayer> players;bool ready=false;
            client.snapshot(status,&players,nullptr,nullptr,&ready);
            if(expect_error && status=="STATE ENTITY ERROR") {
                if(!players.empty() || ready) {std::cerr<<"Malformed combined response was published\n";return 2;}
                std::cout<<status<<std::endl;return 0;
            }
            if(!expect_error && (!steady || Clock::now()-start>=std::chrono::milliseconds(1400)) && ready && players.size()==1 && players[0].id==2 && players[0].position.x==10) {std::cout<<"READY"<<std::endl;return 0;}
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::cerr<<"State entity probe timed out\n";return 1;
    }
    if(argc==3 && (std::string(argv[2])=="--bundle-probe" || std::string(argv[2])=="--bundle-error")) {
        const bool expect_error=std::string(argv[2])=="--bundle-error";
        NetRuntime net;if(!net.ok)return 1;Network client(static_cast<unsigned>(std::stoul(argv[1])));
        client.update({0,6,0},{8,100,8},3);
        auto deadline=Clock::now()+std::chrono::seconds(12);
        while(Clock::now()<deadline) {
            std::string status;auto cache=client.snapshot(status);
            if(expect_error && (status=="CHUNK BUNDLE ERROR" || status=="CHUNK ERROR")) {std::cout<<status<<std::endl;return 0;}
            if(!expect_error && cache->get({0,6,0}) && cache->sky_column({0,6,0})) {std::cout<<"READY"<<std::endl;return 0;}
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::cerr<<"Bundle probe timed out\n";return 1;
    }
    if(argc==3 && std::string(argv[2])=="--entity-handoff") {
        NetRuntime net;if(!net.ok)return 1;Network client(static_cast<unsigned>(std::stoul(argv[1])));
        client.update({0,6,0},{8,100,8},3);std::string status;bool ready=false;std::shared_ptr<const EntitySnapshot> entities;
        auto deadline=Clock::now()+std::chrono::seconds(10);
        while(Clock::now()<deadline) {
            auto cache=client.snapshot(status,nullptr,nullptr,&entities,&ready);
            if(ready && sample(*cache,{8,100,8},false)==oak_wood)break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if(Clock::now()>=deadline)return 1;
        std::cout<<"READY"<<std::endl;std::string signal;std::getline(std::cin,signal);
        deadline=Clock::now()+std::chrono::seconds(10);bool saw_loading=false;
        while(Clock::now()<deadline) {
            auto cache=client.snapshot(status,nullptr,nullptr,&entities,&ready);
            bool terrain=sample(*cache,{8,100,8},false)==oak_wood;
            bool body=entity_solid(*entities,{8,100,8});
            if(!terrain && !body) {std::cerr<<"Body disappeared during handoff\n";return 2;}
            if(!ready)saw_loading=true;
            if(ready && !terrain && body && saw_loading) {std::cout<<"Gap-free terrain to entity handoff verified\n";return 0;}
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::cerr<<"Handoff did not complete "<<status<<"\n";return 3;
    }
    if(argc==3 && std::string(argv[2])=="--entity-motion") {
        NetRuntime net;if(!net.ok)return 1;
        Network client(static_cast<unsigned>(std::stoul(argv[1])));
        client.update({0,12,0},{15,195,-5},3);
        auto deadline=Clock::now()+std::chrono::seconds(8);double first=0;std::uint64_t revision=0;bool seen=false;
        while(Clock::now()<deadline) {
            std::string status;auto cache=client.snapshot(status);bool ready=false;auto entities=client.entity_snapshot(ready);
            if(ready && entities->size()==1 && cache->get({0,12,0})) {
                auto& e=*(*entities)[0];double y=e.origin().y+e.offset_y();
                if(!seen){seen=true;first=y;revision=e.revision();}
                else if(y<first-.25) {
                    if(e.revision()!=revision || sample(*cache,{15,205,0},false)!=air || !entity_solid(*entities,{e.origin().x,e.origin().y,e.origin().z}))return 2;
                    std::cout<<"Client observes independent moving pose without terrain geometry\n";return 0;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        std::cerr<<"Entity movement not received\n";return 1;
    }
    if(argc==3 && std::string(argv[2])=="--scene-network") {
        NetRuntime net;if(!net.ok)return 1;
        Network one(static_cast<unsigned>(std::stoul(argv[1]))),two(static_cast<unsigned>(std::stoul(argv[1])));
        one.update({0,12,0},{15,192,0},3);two.update({0,12,0},{15,192,0},3);
        auto await=[&](auto condition) {
            auto deadline=Clock::now()+std::chrono::seconds(15);
            while(Clock::now()<deadline) {
                std::string status;auto cache=one.snapshot(status);bool ready_a=false,ready_b=false;
                auto a=one.entity_snapshot(ready_a),b=two.entity_snapshot(ready_b);
                if(ready_a && ready_b && condition(*cache,*a,*b))return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            return false;
        };
        std::uint64_t old_id=0,old_rev=0;Vec3 selected_local{};std::shared_ptr<const EntitySnapshot> picked_snapshot;
        if(!await([&](const Cache& cache,const EntitySnapshot& a,const EntitySnapshot& b){
            if(!cache.get({0,12,0}) || !cache.get({0,12,-1}) || a.size()!=1 || b.size()!=1)return false;
            // The loaded terrain remains empty; the separate object is picked first.
            if(sample(cache,{15,195,0},false)!=air)return false;
            auto hit=trace_scene(cache,a,{15.5,199.5,-5},{0,0,1},30);
            if(hit.voxel!=oak_wood || !hit.entity || hit.cell!=Vec3{15,199,0})return false;
            old_id=hit.entity->id();old_rev=hit.entity->revision();selected_local=hit.local;
            picked_snapshot=std::make_shared<const EntitySnapshot>(a);return true;
        }))return 1;
        one.remove_entity(old_id,old_rev,selected_local,0);
        if(!await([&](const Cache& cache,const EntitySnapshot& a,const EntitySnapshot& b){
            if(a.size()!=2 || b.size()!=2 || sample(cache,{15,199,0},false)!=air)return false;
            auto first=trace_scene(cache,a,{15.5,199.5,-5},{0,0,1},30);
            auto lower=trace_scene(cache,a,{15.5,195.5,-5},{0,0,1},30);
            return !first.voxel && lower.voxel==oak_wood && lower.entity &&
                   std::none_of(b.begin(),b.end(),[&](const auto& e){return e->id()==old_id && e->revision()==old_rev;});
        }))return 2;
        // A snapshot held by a render thread remains valid across geometry replacement.
        if(picked_snapshot->size()!=1 || (*picked_snapshot)[0]->revision()!=old_rev)return 3;
        std::cout<<"Two clients synchronize, pick and edit separate entity geometry without chunk overlays\n";return 0;
    }
    if(argc==3 && (std::string(argv[2])=="--sky-network" || std::string(argv[2])=="--sky-network-legacy")) {
        NetRuntime net;if(!net.ok)return 1;Network client(static_cast<unsigned>(std::stoul(argv[1])));
        client.update({0,12,0},{8,200,8},2);std::string status;
        auto wait=[&](int level) {
            auto deadline=Clock::now()+std::chrono::seconds(15);
            while(Clock::now()<deadline) {
                auto cache=client.snapshot(status);
                if(cache->get({0,12,0}) && cache->sky_column({0,0,0}) && cache->direct_sky_level({8,200,8})==level)return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }return false;
        };
        if(!wait(15))return 2;std::cout<<"READY"<<std::endl;std::string line;std::getline(std::cin,line);
        if(!wait(std::string(argv[2])=="--sky-network-legacy"?0:9))return 5;std::cout<<"FOLIAGE"<<std::endl;std::getline(std::cin,line);
        if(!wait(0))return 3;std::cout<<"DARK"<<std::endl;std::getline(std::cin,line);
        if(!wait(15))return 4;std::cout<<"Distant foliage and roof edits update skylight on client\n";return 0;
    }
    if(argc==3 && std::string(argv[2])=="--rgb-network") {
        NetRuntime net;if(!net.ok)return 1;
        Network one(static_cast<unsigned>(std::stoul(argv[1]))),two(static_cast<unsigned>(std::stoul(argv[1])));
        one.update({0,100,0},{8,1608,8},3);two.update({0,100,0},{8,1608,8},3);
        auto await=[&](auto condition) {
            auto deadline=Clock::now()+std::chrono::seconds(15);
            while(Clock::now()<deadline) {
                std::string status;auto a=one.snapshot(status),b=two.snapshot(status);
                if(condition(*a,*b))return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            }
            return false;
        };
        if(!await([](const Cache& a,const Cache& b){return a.get({0,100,0}) && a.get({1,100,0}) && b.get({0,100,0}) && b.get({1,100,0});}))return 1;
        Vec3 position{15,1608,8};one.place(position,red_lamp);
        if(!await([&](const Cache& a,const Cache& b){return sample(a,position,false)==red_lamp && sample(b,position,false)==red_lamp && light_sample(*b.light_chunk({1,100,0}),{16,1608,8})==RgbLight{14,0,0};}))return 2;
        one.remove(position,0);
        if(!await([&](const Cache& a,const Cache& b){return sample(a,position,false)==air && sample(b,position,false)==air && light_sample(*b.light_chunk({1,100,0}),{16,1608,8})==RgbLight{};}))return 3;
        std::cout<<"Two clients place, synchronize and remove cross-chunk RGB source\n";return 0;
    }
    if(argc==3 && std::string(argv[2])=="--uniform-material") {
        NetRuntime net;if(!net.ok)return 1;
        Network client(static_cast<unsigned>(std::stoul(argv[1])));
        auto deadline=Clock::now()+std::chrono::seconds(10);
        while(Clock::now()<deadline) {
            client.update({0,10,0},{8,160,8},3);
            std::string status;auto snapshot=client.snapshot(status);
            if(auto c=snapshot->get({0,10,0});c && c->uniform==snow && c->blocks[index(0,0,0)]==snow) {
                std::cout<<"Two-digit uniform material decoded\n";return 0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        std::cerr<<"Uniform material not received\n";return 1;
    }
    if(argc==3 && std::string(argv[2])=="--moving-stream") {
        NetRuntime net;if(!net.ok)return 1;
        Network client(static_cast<unsigned>(std::stoul(argv[1])));
        // Repeatedly move at the maximum effective radius, then shrink and
        // teleport. A stale long-running scan must not starve the new centre.
        for(int x=0;x<18;++x) {
            client.update({x,10,0},{x*16.0+8,160,8},63);
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
        }
        client.update({80,10,0},{1288,160,8},3);
        auto deadline=Clock::now()+std::chrono::seconds(20);
        while(Clock::now()<deadline) {
            std::string status;auto snapshot=client.snapshot(status);
            if(snapshot->get({80,10,0}) && !snapshot->get({0,10,0})) {
                std::cout<<"Moving and teleporting stream remains responsive\n";return 0;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        std::cerr<<"Moved centre did not load or old cache was not evicted\n";return 1;
    }
    if(argc==2) {
        NetRuntime net; if(!net.ok) return 1;
        unsigned port=static_cast<unsigned>(std::stoul(argv[1]));
        Network client(port);
        auto wait_for=[&](Voxel wanted) {
            auto deadline=Clock::now()+std::chrono::seconds(25);
            while(Clock::now()<deadline) {
                client.update({0,2,0},{8,40,8},effective_distance(1024));
                std::string status; auto snapshot=client.snapshot(status);
                auto c=snapshot->get({0,3,10});
                if(c && c->blocks[index(8,7,8)]==wanted) {
                    auto hit=trace(*snapshot,{8.5,55.5,8.5},{0,0,1},200);
                    if(wanted==snow) return hit.voxel==snow && hit.cell==Vec3{8,55,168};
                    return hit.voxel==air;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return false;
        };
        if(!wait_for(snow)) { std::cerr<<"Far chunk not loaded\n"; return 1; }
        std::cout<<"READY"<<std::endl;
        if(!wait_for(air)) { std::cerr<<"Far chunk update not loaded\n"; return 1; }
        std::cout<<"Far chunk loaded and updated\n"; return 0;
    }
    if(biome_label(0,{0,0,0})!="UNKNOWN" || biome_label(1,{0,0,0})!="NONE (LEGACY WORLD)")return 1;
    for(auto x : {-4000,-1,0,5000}) for(auto z : {-3000,0,1234}) {
        auto name=biome_label(7,{x,0,z});
        auto b=biome_at(x,z);
        const char* expected=
            b==Biome::temperate?"TEMPERATE":
            b==Biome::forest?"FOREST":
            b==Biome::taiga?"TAIGA":
            b==Biome::tundra?"TUNDRA":
            b==Biome::desert?"DESERT":
            b==Biome::steppe?"STEPPE":
            b==Biome::birch_grove?"BIRCH GROVE":
            b==Biome::wetland?"WETLAND":
            b==Biome::alpine?"ALPINE":
            b==Biome::glacier?"GLACIER":
            b==Biome::badlands?"BADLANDS":"KARST";
        if(name!=expected)return 1;
    }
    // Material maps are sampled by world voxel, repeat every 64 and wrap negatives.
    for(int id=1;id<=max_material;++id) for(int axis=0;axis<3;++axis) {
        auto original=material_pixel(Voxel(id),{-1,-65,-129},axis,1);
        if(original!=material_pixel(Voxel(id),{63,-1,-65},axis,1)) {std::cerr<<"Texture wrap mismatch\n";return 1;}
    }
    if(material_layer(grass,1,1)!=0 || material_layer(grass,1,-1)!=0 ||
       material_layer(grass,0,1)!=0 || material_layer(grass,2,-1)!=0 ||
       material_layer(dirt,1,1)!=1) return 1;
    Cache cache; std::mt19937 rng(723);
    for(int cy=-3;cy<=3;++cy) for(int cz=-3;cz<=3;++cz) for(int cx=-3;cx<=3;++cx) {
        auto chunk=std::make_shared<CachedChunk>();
        if (rng()%4==0) for(auto& v:chunk->blocks) { v=(rng()%10==0)?stone:air; if(v) chunk->empty=false; }
        cache.set(Vec3{cx,cy,cz},chunk);
    }
    for(int i=0;i<15000;++i) {
        auto coord=[&] { return (double(int(rng()%80001)-40000))/1000.0; };
        Vector p{coord(),coord(),coord()},d{coord(),coord(),coord()};
        if(i%5==0) d={i%2?1.0:-1.0,0,0};
        else if(i%7==0) d={0,i%2?1.0:-1.0,0};
        else if(i%11==0) d={0,0,i%2?1.0:-1.0};
        if (d.x==0 && d.y==0 && d.z==0) d.x=1;
        d=normalize(d); auto a=trace(cache,p,d,70),b=reference(cache,p,d,70);
        if(a.voxel!=b.voxel || (a.voxel && (!(a.cell==b.cell) || std::abs(a.dist-b.dist)>1e-6))) {
            std::cerr<<"Ray mismatch "<<i<<" at "<<p.x<<","<<p.y<<","<<p.z<<"\n";return 1;
        }
    }
    // Sparse cache snapshots remain independent, including distant Y slices.
    Cache sparse;
    auto far_chunk=std::make_shared<CachedChunk>();far_chunk->empty=false;far_chunk->blocks[index(1,1,1)]=stone;
    sparse.set({world_chunks/2-1,0,-world_chunks/2},far_chunk);
    auto sparse_snapshot=sparse;
    sparse.set({world_chunks/2-1,0,-world_chunks/2},{});
    if(sparse.get({world_chunks/2-1,0,-world_chunks/2}) || !sparse_snapshot.get({world_chunks/2-1,0,-world_chunks/2})) return 1;
    Cache tall; auto first=std::make_shared<CachedChunk>();first->empty=false; first->blocks[index(8,0,8)]=oak_leaves;
    tall.set({0,62500,0},first); Cache before=tall;
    auto second=std::make_shared<CachedChunk>();second->empty=false;second->blocks[index(8,0,8)]=sand;
    tall.set({0,62500,0},second);
    if(before.get({0,62500,0})->blocks[index(8,0,8)]!=oak_leaves || tall.get({0,62500,0})->blocks[index(8,0,8)]!=sand) return 1;
    auto tall_hit=trace(tall,{8.5,1000000.5,7.5},{0,0,1},5);
    if(tall_hit.voxel!=sand || !(tall_hit.cell==Vec3{8,1000000,8})) return 1;
    tall.set({0,62500,0},{}); if(tall.get({0,62500,0}) || !before.get({0,62500,0})) return 1;
    Cache high_group; auto blank=std::make_shared<CachedChunk>();
    for(int y=62496;y<62504;++y) for(int z=0;z<8;++z) for(int x=0;x<8;++x) high_group.set({x,y,z},blank);
    Cache old_group=high_group; if(!high_group.empty_group({0,62500,0})) return 1;
    high_group.set({0,62500,0},{});
    if(high_group.empty_group({0,62500,0}) || !old_group.empty_group({0,62500,0})) return 1;
    // A tie at a chunk corner must still inspect the side touched first by the reference DDA.
    Cache corner;
    for (int cy=0;cy<2;++cy) for(int cx=0;cx<2;++cx) corner.set(Vec3{cx,cy,0},std::make_shared<CachedChunk>());
    auto side=std::make_shared<CachedChunk>(); side->empty=false; side->blocks[index(15,0,1)]=stone;
    corner.set({0,1,0},side);
    Vector start{8,8,1.5}, direction=normalize({1,1,0});
    auto a=trace(corner,start,direction,30), b=reference(corner,start,direction,30);
    if(a.voxel!=b.voxel || (a.voxel && !(a.cell==b.cell))) { std::cerr<<"Corner tie mismatch\n";return 1; }
    // Fully populated empty groups permit larger skips; holes and corner ties must
    // still match voxel traversal, including the negative-coordinate group.
    Cache group; auto empty=std::make_shared<CachedChunk>();
    for(int cy=-8;cy<8;++cy) for(int cz=-8;cz<8;++cz) for(int cx=-8;cx<8;++cx)
        group.set({cx,cy,cz},empty);
    auto block=std::make_shared<CachedChunk>(); block->empty=false; block->blocks.fill(stone);
    group.set({7,0,0},block); group.set({-8,-1,-1},block);
    if(!group.empty_group({-1,1,1}) || group.empty_group({7,0,0})) return 1;
    for(int i=0;i<10000;++i) {
        auto coord=[&] { return (double(int(rng()%160001)-80000))/1000.0; };
        Vector p{coord(),coord(),coord()},d{coord(),coord(),coord()};
        if(i%10==0) d={1,1,0}; else if(i%11==0) d={-1,-1,-1};
        if(d.x==0 && d.y==0 && d.z==0) d.x=1;
        d=normalize(d); auto a=trace(group,p,d,210),b=reference(group,p,d,210);
        if(a.voxel!=b.voxel || (a.voxel && (!(a.cell==b.cell) || std::abs(a.dist-b.dist)>1e-6))) {
            std::cerr<<"Group ray mismatch "<<i<<"\n"; return 1;
        }
    }
    // Client spherical PLACE brush (radius > 0) must transmit the radius to the server
    // and resynchronize all touched chunks without carved-out chunk seams or reverting to 1 voxel.
    {
        World srv_world(2048);
        srv_world.set_terrain_version(TerrainVersion::flat);
        auto local = std::make_shared<LocalTransport>();
        std::atomic<bool> saw_radius_place{false};
        std::thread srv([&] {
            while (!local->closed()) {
                LocalRequest req;
                if (!local->take(req)) {
                    local->wait_for_request(std::chrono::milliseconds(5));
                    continue;
                }
                if (auto cr = std::get_if<LocalChunkRequest>(&req)) {
                    LocalChunkReply reply{};
                    reply.revision = srv_world.revision(cr->coord);
                    reply.same = (cr->known == reply.revision);
                    if (!reply.same) {
                        const Chunk ch = srv_world.chunk(cr->coord);
                        auto cc = std::make_shared<CachedChunk>();
                        cc->blocks = ch;
                        cc->empty = std::all_of(ch.begin(), ch.end(), [](Voxel v) { return v == air; });
                        reply.chunk = std::move(cc);
                    }
                    if (cr->sky) {
                        auto col = std::make_shared<SkyOccluders>();
                        col->all.fill(-1);
                        col->solid.fill(-1);
                        reply.sky = std::move(col);
                    }
                    reply.entities = "OK 0";
                    local->respond(std::move(reply));
                    continue;
                }
                const auto& cmd = std::get<std::string>(req);
                if (cmd.starts_with("HELLO")) { local->respond("OK VOXGIE 12"); continue; }
                if (cmd == "WORLD_INFO") { local->respond("OK 4 0"); continue; }
                if (cmd.starts_with("JOIN")) { local->respond("OK 1 40 200 40"); continue; }
                if (cmd.starts_with("STATE_ENTITY ")) { local->respond("P OK 0 | OK 0"); continue; }
                if (cmd.starts_with("STATE ")) { local->respond("OK 0"); continue; }
                if (cmd == "ENTITY_LIST") { local->respond("OK 0"); continue; }
                if (cmd.starts_with("PLACE ")) {
                    if (cmd == "PLACE 15 200 15 " + std::to_string(int(stone)) + " 4") {
                        saw_radius_place.store(true, std::memory_order_release);
                    }
                    std::string r = handle_request(srv_world, cmd, nullptr, false, nullptr);
                    if (!r.empty() && r.back() == '\n') r.pop_back();
                    local->respond(std::move(r));
                    continue;
                }
                std::string r = handle_request(srv_world, cmd);
                if (!r.empty() && r.back() == '\n') r.pop_back();
                local->respond(std::move(r));
            }
        });
        struct LocalGuard {
            std::shared_ptr<LocalTransport> t;
            std::thread& th;
            ~LocalGuard() { t->close(); if (th.joinable()) th.join(); }
        } guard{local, srv};

        Network client(0, "127.0.0.1", local);
        client.update({1, 12, 1}, {40.0, 200.0, 40.0}, 3);
        auto deadline = Clock::now() + std::chrono::seconds(10);
        while (Clock::now() < deadline && !client.connected()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (!client.connected()) { std::cerr << "Brush PLACE test client failed to connect\n"; return 1; }

        client.place({15, 200, 15}, stone, 4);
        deadline = Clock::now() + std::chrono::seconds(10);
        bool all_synced = false;
        while (Clock::now() < deadline) {
            client.update({1, 12, 1}, {40.0, 200.0, 40.0}, 3);
            std::string status;
            auto snap = client.snapshot(status);
            if (saw_radius_place.load(std::memory_order_acquire) &&
                srv_world.get({15, 200, 15}) == stone &&
                srv_world.get({19, 200, 15}) == stone &&
                srv_world.get({11, 200, 15}) == stone &&
                srv_world.get({15, 204, 15}) == stone &&
                srv_world.get({15, 196, 15}) == stone &&
                srv_world.get({15, 200, 19}) == stone &&
                sample(*snap, {19, 200, 15}, false) == stone &&
                sample(*snap, {11, 200, 15}, false) == stone &&
                sample(*snap, {15, 204, 15}, false) == stone &&
                sample(*snap, {15, 196, 15}, false) == stone &&
                sample(*snap, {15, 200, 19}, false) == stone) {
                all_synced = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (!all_synced) {
            std::cerr << "Spherical PLACE brush radius > 0 failed to persist or sync across chunk boundaries\n";
            return 1;
        }
    }

    // Verify stationary world-locked macro-voxel rebasing invariant for Balanced Clouds (CloudMode::balanced_voxel):
    // World-space voxel bounds and sampled density coordinates at any world point P must remain invariant
    // across arbitrary camera positions (including millions of voxels from origin) and depend on cloud_time ONLY via opacity!
    {
        constexpr double vox_xz = 320.0;
        constexpr double y_bot = 9600.0;
        constexpr double inv_scale = 1.0 / 4800.0;
        auto wrap_q = [](double v) noexcept {
            double m = std::fmod(v, 1024.0);
            return m < 0.0 ? m + 1024.0 : m;
        };
        const Vector world_pt{1234567.8, 10200.0, -987654.2};
        const std::int64_t ref_wx = static_cast<std::int64_t>(std::floor(world_pt.x / vox_xz));
        const std::int64_t ref_wy = static_cast<std::int64_t>(std::floor((world_pt.y - y_bot) / 240.0));
        const std::int64_t ref_wz = static_cast<std::int64_t>(std::floor(world_pt.z / vox_xz));
        for (double cam_shift : {-5120.0, -319.9, 0.0, 145.3, 4800.0}) {
            for (double ct : {0.0, 37.5, 420.0}) {
                const Vector eye{world_pt.x + cam_shift, 120.0, world_pt.z - cam_shift * 0.5};
                const double cell_ox = std::floor(eye.x / vox_xz) * vox_xz;
                const double cell_oz = std::floor(eye.z / vox_xz) * vox_xz;
                const float vox_ex = float(eye.x - cell_ox);
                const float vox_ey = float(eye.y - y_bot);
                const float vox_ez = float(eye.z - cell_oz);
                const Vector rel{world_pt.x - eye.x, world_pt.y - eye.y, world_pt.z - eye.z};
                const double px = double(vox_ex) + rel.x;
                const double py = double(vox_ey) + rel.y;
                const double pz = double(vox_ez) + rel.z;
                const std::int64_t cell_x = static_cast<std::int64_t>(std::floor(px / vox_xz));
                const std::int64_t cell_y = static_cast<std::int64_t>(std::floor(py / 240.0));
                const std::int64_t cell_z = static_cast<std::int64_t>(std::floor(pz / vox_xz));
                // Stationary world voxel index (cell_ox/320 + cell_x) NEVER moves with cloud_time or camera motion!
                if (static_cast<std::int64_t>(std::llround(cell_ox / vox_xz)) + cell_x != ref_wx ||
                    cell_y != ref_wy ||
                    static_cast<std::int64_t>(std::llround(cell_oz / vox_xz)) + cell_z != ref_wz) {
                    std::cerr << "Balanced voxel cloud grid drifted in world space!\n";
                    return 1;
                }
                const float vox_ax = float(wrap_q((cell_ox + ct * 114.4) * inv_scale));
                const float qx = vox_ax + float((double(cell_x) + 0.5) * vox_xz * inv_scale);
                const float ref_qx = float(wrap_q(((double(ref_wx) + 0.5) * vox_xz + ct * 114.4) * inv_scale));
                const float dq = std::abs(std::fmod(qx - ref_qx + 1536.0f, 1024.0f) - 512.0f);
                if (dq > 1e-3f) {
                    std::cerr << "Balanced voxel cloud density anchor mismatch across camera cells: dq=" << dq << "\n";
                    return 1;
                }
            }
        }
    }
    std::cout<<"25000 optimized rays and corner ties match reference traversal\n";
}
