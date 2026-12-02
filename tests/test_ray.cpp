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
int main(int argc, char** argv) {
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
                    if(wanted==stone) return hit.voxel==stone && hit.cell==Vec3{8,55,168};
                    return hit.voxel==air;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            return false;
        };
        if(!wait_for(stone)) { std::cerr<<"Far chunk not loaded\n"; return 1; }
        std::cout<<"READY"<<std::endl;
        if(!wait_for(air)) { std::cerr<<"Far chunk update not loaded\n"; return 1; }
        std::cout<<"Far chunk loaded and updated\n"; return 0;
    }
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
    std::cout<<"25000 optimized rays and corner ties match reference traversal\n";
}
