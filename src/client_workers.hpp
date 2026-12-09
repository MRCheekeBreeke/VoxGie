// Client mesh workers (native terrain, entities, distant LOD) and voxel raytracing.
std::string biome_label(int version,Vec3 pos) {
    if(version==0)return "UNKNOWN";
    if(version==static_cast<int>(TerrainVersion::flat))return "FLAT";
    if(version==static_cast<int>(TerrainVersion::islands))return "SKY ISLANDS";
    if(version!=static_cast<int>(TerrainVersion::biomes) &&
       version!=static_cast<int>(TerrainVersion::realistic))return "NONE (LEGACY WORLD)";
    const Biome bm = (version==static_cast<int>(TerrainVersion::realistic))
        ? biome_at_3d(TerrainVersion::realistic,0,pos)
        : biome_at(pos.x,pos.z);
    switch(bm) {
        case Biome::temperate:return "TEMPERATE";
        case Biome::forest:return "FOREST";
        case Biome::taiga:return "TAIGA";
        case Biome::tundra:return "TUNDRA";
        case Biome::desert:return "DESERT";
        case Biome::steppe:return "STEPPE";
        case Biome::birch_grove:return "BIRCH GROVE";
        case Biome::wetland:return "WETLAND";
        case Biome::alpine:return "ALPINE";
        case Biome::glacier:return "GLACIER";
        case Biome::badlands:return "BADLANDS";
        case Biome::karst:return "KARST";
        case Biome::limestone_caverns:return "LIMESTONE CAVERNS";
        case Biome::lush_caverns:return "LUSH CAVERNS";
        case Biome::ice_caverns:return "ICE CAVERNS";
        case Biome::basalt_depths:return "BASALT DEPTHS";
        case Biome::savanna:return "SAVANNA";
        case Biome::tropical_rainforest:return "TROPICAL RAINFOREST";
        case Biome::redwood_forest:return "REDWOOD FOREST";
        case Biome::cherry_blossom_grove:return "CHERRY BLOSSOM GROVE";
        case Biome::larch_taiga:return "LARCH TAIGA";
        case Biome::willow_fen:return "WILLOW FEN";
        case Biome::volcanic_wastes:return "VOLCANIC WASTES";
        case Biome::red_desert:return "RED DESERT";
        case Biome::shrubland:return "SHRUBLAND";
        case Biome::autumn_woodland:return "AUTUMN WOODLAND";
        case Biome::oasis:return "OASIS";
        case Biome::dead_forest:return "DEAD FOREST";
    }
    return "UNKNOWN";
}
const char* voxel_material_label(Voxel v) noexcept {
    switch(v) {
        case grass: return "GRASS";
        case dirt: return "DIRT";
        case stone: return "STONE";
        case sand: return "SAND";
        case gravel: return "GRAVEL";
        case oak_bark: return "OAK BARK";
        case oak_wood: return "OAK WOOD";
        case oak_leaves: return "OAK LEAVES";
        case spruce_bark: return "SPRUCE BARK";
        case spruce_wood: return "SPRUCE WOOD";
        case spruce_leaves: return "SPRUCE LEAVES";
        case pine_bark: return "PINE BARK";
        case pine_wood: return "PINE WOOD";
        case pine_leaves: return "PINE LEAVES";
        case birch_bark: return "BIRCH BARK";
        case birch_wood: return "BIRCH WOOD";
        case birch_leaves: return "BIRCH LEAVES";
        case maple_bark: return "MAPLE BARK";
        case maple_wood: return "MAPLE WOOD";
        case maple_leaves: return "MAPLE LEAVES";
        case snow: return "SNOW";
        case red_lamp: return "RED LAMP";
        case green_lamp: return "GREEN LAMP";
        case blue_lamp: return "BLUE LAMP";
        case water: return "WATER";
        case clay: return "CLAY";
        case silt: return "SILT";
        case peat: return "PEAT";
        case moss: return "MOSS";
        case podzol: return "PODZOL";
        case limestone: return "LIMESTONE";
        case sandstone: return "SANDSTONE";
        case terracotta: return "TERRACOTTA";
        case slate: return "SLATE";
        case granite: return "GRANITE";
        case basalt: return "BASALT";
        case ice: return "ICE";
        case willow_bark: return "WILLOW BARK";
        case willow_wood: return "WILLOW WOOD";
        case willow_leaves: return "WILLOW LEAVES";
        case acacia_bark: return "ACACIA BARK";
        case acacia_wood: return "ACACIA WOOD";
        case acacia_leaves: return "ACACIA LEAVES";
        case redwood_bark: return "REDWOOD BARK";
        case redwood_wood: return "REDWOOD WOOD";
        case redwood_leaves: return "REDWOOD LEAVES";
        case cherry_bark: return "CHERRY BARK";
        case cherry_wood: return "CHERRY WOOD";
        case cherry_leaves: return "CHERRY LEAVES";
        case jungle_bark: return "JUNGLE BARK";
        case jungle_wood: return "JUNGLE WOOD";
        case jungle_leaves: return "JUNGLE LEAVES";
        case larch_leaves: return "LARCH LEAVES";
        case dead_bark: return "DEAD BARK";
        case dead_wood: return "DEAD WOOD";
        case bush_leaves: return "BUSH LEAVES";
        case flowering_bush_leaves: return "FLOWERING BUSH LEAVES";
        case berry_bush_leaves: return "BERRY BUSH LEAVES";
        case dry_grass: return "DRY GRASS";
        case red_sand: return "RED SAND";
        case loam: return "LOAM";
        case tuff: return "TUFF";
        case obsidian: return "OBSIDIAN";
        default: return "BLOCK";
    }
}
Voxel sample(const Cache& cache, Vec3 p, bool unknown_solid) {
    if (!valid_voxel_position(p)) return unknown_solid ? stone : air;
    auto a=address_of(p); auto chunk=cache.get(a.chunk);
    if (!chunk) return unknown_solid ? stone : air;
    return chunk->blocks[index(a.x,a.y,a.z)];
}
// Mesh generation and lighting use immutable cache snapshots. GPU uploads stay
// on the render thread; the bounded worker never touches a graphics context.
std::vector<MeshQuad> build_terrain_mesh(const Cache& cache,Vec3 c) {
    auto current=cache.get(c);if(!current || current->empty)return {};
    auto neighborhood=cache.neighborhood(c);
    if(current->is_fully_opaque_solid()) {
        bool enclosed=true;
        for(std::size_t idx:std::array<std::size_t,6>{12,14,4,22,10,16}) {
            auto n=neighborhood.chunks[idx];if(!n || !n->is_fully_opaque_solid()) {enclosed=false;break;}
        }
        if(enclosed)return {};
    }
    auto lights=cache.light_chunk(c,&neighborhood.chunks);
    MeshLighting lighting(cache,c,*lights,neighborhood);
    return mesh_chunk_fast(current->blocks,
        [&](Vec3 p)->Voxel {
            const int lx=int(p.x)+16,ly=int(p.y)+16,lz=int(p.z)+16;
            auto* chunk=neighborhood.chunks[(lx>>4)+3*((lz>>4)+3*(ly>>4))];
            return chunk?chunk->blocks[index(lx&15,ly&15,lz&15)]:Voxel(air);
        },
        true,
        [&](Vec3 p){return lighting.key(p);});
}
std::vector<SmoothQuad> build_terrain_mesh_smooth(const Cache& cache,Vec3 c) {
    auto current=cache.get(c);if(!current || current->empty)return {};
    auto neighborhood=cache.neighborhood(c);
    if(current->is_fully_opaque_solid()) {
        bool enclosed=true;
        for(std::size_t idx:std::array<std::size_t,6>{12,14,4,22,10,16}) {
            auto n=neighborhood.chunks[idx];if(!n || !n->is_fully_opaque_solid()) {enclosed=false;break;}
        }
        if(enclosed)return {};
    }
    auto lights=cache.light_chunk(c,&neighborhood.chunks);
    MeshLighting lighting(cache,c,*lights,neighborhood);
    return mesh_chunk_smooth(current->blocks,
        [&](Vec3 p)->Voxel {
            const int lx=int(p.x)+16,ly=int(p.y)+16,lz=int(p.z)+16;
            auto* chunk=neighborhood.chunks[(lx>>4)+3*((lz>>4)+3*(ly>>4))];
            return chunk?chunk->blocks[index(lx&15,ly&15,lz&15)]:Voxel(air);
        },
        [&](Vec3 p){return lighting.key(p);});
}
template<class Vertex> class TerrainMeshWorker {
public:
    using Signature=std::array<std::uint64_t,36>;
    struct Result {Vec3 coord;Signature signature;std::vector<Vertex> vertices;std::exception_ptr error;bool smooth=false;};
    static constexpr std::size_t default_limit=256;
    static std::size_t recommended_threads() noexcept {
        const unsigned hc=std::thread::hardware_concurrency();
        return std::clamp<unsigned>(hc>1 ? hc-1 : 4u, 4u, 12u);
    }
private:
    struct Job {Vec3 coord;Signature signature;std::shared_ptr<const Cache> snapshot;bool smooth=false;};
    std::size_t limit_=default_limit;
    std::mutex mutex_;std::condition_variable wake_;std::deque<Job> jobs_;std::deque<Result> ready_;
    std::unordered_set<Vec3,Vec3Hash> pending_;bool stopping_=false;bool smooth_mode_=false;
    std::function<std::vector<Vertex>(const std::vector<MeshQuad>&)> encode_;
    std::function<std::vector<Vertex>(const std::vector<SmoothQuad>&)> encode_smooth_;
    std::vector<std::thread> threads_;
    void run() {
        for(;;) {
            Job job;
            {std::unique_lock lock(mutex_);wake_.wait(lock,[&]{return stopping_ || !jobs_.empty();});
             if(stopping_)return;job=std::move(jobs_.front());jobs_.pop_front();}
            Result result{job.coord,job.signature,{},{},job.smooth};
            try {
                if(job.smooth && encode_smooth_) {
                    auto sfaces=build_terrain_mesh_smooth(*job.snapshot,job.coord);
                    result.vertices=encode_smooth_(sfaces);
                } else {
                    auto faces=build_terrain_mesh(*job.snapshot,job.coord);
                    result.vertices=encode_(faces);
                }
            } catch(...) {result.error=std::current_exception();}
            {std::lock_guard lock(mutex_);if(stopping_)return;ready_.push_back(std::move(result));}
        }
    }
public:
    explicit TerrainMeshWorker(std::function<std::vector<Vertex>(const std::vector<MeshQuad>&)> encode,
                               std::size_t thread_count=1,
                               std::size_t queue_limit=default_limit,
                               std::function<std::vector<Vertex>(const std::vector<SmoothQuad>&)> encode_smooth={})
        : limit_(std::max<std::size_t>(1,queue_limit)), encode_(std::move(encode)), encode_smooth_(std::move(encode_smooth)) {
        const std::size_t n=std::max<std::size_t>(1,thread_count);
        threads_.reserve(n);
        try {
            for(std::size_t i=0;i<n;++i) threads_.emplace_back(&TerrainMeshWorker::run,this);
        } catch(...) {
            {std::lock_guard lock(mutex_);stopping_=true;jobs_.clear();}
            wake_.notify_all();
            for(auto& t:threads_) if(t.joinable()) t.join();
            throw;
        }
    }
    ~TerrainMeshWorker() {
        {std::lock_guard lock(mutex_);stopping_=true;jobs_.clear();}
        wake_.notify_all();
        for(auto& t:threads_) if(t.joinable()) t.join();
    }
    std::size_t worker_count() const noexcept { return threads_.size(); }
    std::size_t queue_limit() const noexcept { return limit_; }
    void set_smooth_mode(bool on) {
        std::lock_guard lock(mutex_);
        if(smooth_mode_==on)return;
        smooth_mode_=on;
        jobs_.clear();
        ready_.clear();
        pending_.clear();
    }
    bool submit(Vec3 c,Signature sig,std::shared_ptr<const Cache> snapshot,bool* full_out=nullptr) {
        {
            std::lock_guard lock(mutex_);
            if(pending_.size()>=limit_ || pending_.contains(c)) {
                if(full_out)*full_out=pending_.size()>=limit_;
                return false;
            }
            auto [it,inserted]=pending_.insert(c);(void)inserted;
            try {jobs_.push_back({c,sig,std::move(snapshot),smooth_mode_});}
            catch(...) {pending_.erase(it);if(full_out)*full_out=pending_.size()>=limit_;throw;}
            if(full_out)*full_out=pending_.size()>=limit_;
        }
        wake_.notify_one();return true;
    }
    bool full() {std::lock_guard lock(mutex_);return pending_.size()>=limit_;}
    // Drop obsolete queued/completed work promptly. An in-flight build cannot
    // be cancelled; the render thread validates its signature on completion.
    void discard_stale(const Cache& current) {
        std::lock_guard lock(mutex_);
        auto valid=[&](Vec3 c,const Signature& sig) {
            auto chunk=current.get(c);return chunk && !chunk->empty && current.mesh_signature(c)==sig;
        };
        for(auto it=jobs_.begin();it!=jobs_.end();) {
            if(!valid(it->coord,it->signature)) {pending_.erase(it->coord);it=jobs_.erase(it);}else ++it;
        }
        for(auto it=ready_.begin();it!=ready_.end();) {
            if(!valid(it->coord,it->signature)) {pending_.erase(it->coord);it=ready_.erase(it);}else ++it;
        }
    }
    bool pop(Result& result) {
        std::lock_guard lock(mutex_);if(ready_.empty())return false;
        result=std::move(ready_.front());ready_.pop_front();pending_.erase(result.coord);return true;
    }
};
// Frame-local view of the terrain queue. During a scan the owning render
// thread performs no pop/discard: only submit can change pending_. Completion
// on the worker thread leaves pending_ intact until a later pop/discard.
// Refresh full_ inside submit under the queue lock; construct a new view after
// any pop or discard, and never share this view across threads.
template<class Worker> class TerrainScanCapacity {
    Worker* worker_;
    bool full_;
public:
    explicit TerrainScanCapacity(Worker* worker):worker_(worker),full_(worker && worker->full()) {}
    bool full() const {return full_;}
    template<class... Args> bool submit(Args&&... args) {
        return worker_ && worker_->submit(std::forward<Args>(args)...,&full_);
    }
};
// Separate bounded queue so a large saved body cannot block terrain jobs.
// Geometry and revisions are immutable; poses are applied on the render thread.
template<class Vertex> class EntityMeshWorker {
public:
    struct Result {std::uint64_t id=0,revision=0;Vec3 anchor{};std::vector<Vertex> vertices;std::exception_ptr error;bool smooth=false;};
private:
    static constexpr std::size_t limit=4;
    struct Job {std::shared_ptr<const EntityReplica> entity;bool smooth=false;};
    std::mutex mutex_;std::condition_variable wake_;
    std::deque<Job> jobs_;std::deque<Result> ready_;
    std::unordered_set<std::uint64_t> pending_;bool stopping_=false;bool smooth_mode_=false;
    std::function<std::vector<Vertex>(const EntityMesh&)> encode_;
    std::function<std::vector<Vertex>(const SmoothEntityMesh&)> encode_smooth_;
    std::thread thread_;
    void run() {
        for(;;) {
            Job job;
            {std::unique_lock lock(mutex_);wake_.wait(lock,[&]{return stopping_ || !jobs_.empty();});
             if(stopping_)return;job=std::move(jobs_.front());jobs_.pop_front();}
            Result result;result.id=job.entity->id();result.revision=job.entity->revision();result.smooth=job.smooth;
            try {
                if(job.smooth && encode_smooth_) {
                    auto smesh=mesh_entity_smooth(*job.entity);
                    result.anchor=smesh.anchor;
                    result.vertices=encode_smooth_(smesh);
                } else {
                    auto mesh=mesh_entity_merged(*job.entity);
                    result.anchor=mesh.anchor;
                    result.vertices=encode_(mesh);
                }
            } catch(...) {result.error=std::current_exception();}
            {std::lock_guard lock(mutex_);if(stopping_)return;ready_.push_back(std::move(result));}
        }
    }
public:
    explicit EntityMeshWorker(std::function<std::vector<Vertex>(const EntityMesh&)> encode,
                              std::function<std::vector<Vertex>(const SmoothEntityMesh&)> encode_smooth={})
        :encode_(std::move(encode)),encode_smooth_(std::move(encode_smooth)),thread_(&EntityMeshWorker::run,this) {}
    ~EntityMeshWorker() {{std::lock_guard lock(mutex_);stopping_=true;jobs_.clear();}wake_.notify_one();thread_.join();}
    void set_smooth_mode(bool on) {
        std::lock_guard lock(mutex_);
        if(smooth_mode_==on)return;
        smooth_mode_=on;
        jobs_.clear();
        ready_.clear();
        pending_.clear();
    }
    bool submit(std::shared_ptr<const EntityReplica> e) {
        std::lock_guard lock(mutex_);if(pending_.size()>=limit || pending_.contains(e->id()))return false;
        pending_.insert(e->id());jobs_.push_back({std::move(e),smooth_mode_});wake_.notify_one();return true;
    }
    void discard_stale(const std::unordered_map<std::uint64_t,std::uint64_t>& revisions) {
        std::lock_guard lock(mutex_);
        auto valid=[&](std::uint64_t id,std::uint64_t revision) {auto it=revisions.find(id);return it!=revisions.end() && it->second==revision;};
        for(auto it=jobs_.begin();it!=jobs_.end();) {
            if(!valid(it->entity->id(),it->entity->revision())) {pending_.erase(it->entity->id());it=jobs_.erase(it);}else ++it;
        }
        for(auto it=ready_.begin();it!=ready_.end();) {
            if(!valid(it->id,it->revision)) {pending_.erase(it->id);it=ready_.erase(it);}else ++it;
        }
    }
    bool pop(Result& result) {
        std::lock_guard lock(mutex_);if(ready_.empty())return false;
        result=std::move(ready_.front());ready_.pop_front();pending_.erase(result.id);return true;
    }
};
struct Hit { Voxel voxel=air; Vec3 cell{}; Vector normal{}; double dist=0; const EntityReplica* entity=nullptr; Vec3 local{},local_normal{}; };
Hit trace(const Cache& cache, Vector pos, Vector dir, double maxdist, bool skip_water=false) {
    std::int64_t x=std::floor(pos.x),y=std::floor(pos.y),z=std::floor(pos.z);
    auto initial=[](double p,double d,std::int64_t c) { return d==0 ? 1e30 : ((d>0 ? c+1.0 : double(c))-p)/d; };
    auto delta=[](double d) { return d==0 ? 1e30 : std::abs(1.0/d); };
    int sx=dir.x>0?1:-1,sy=dir.y>0?1:-1,sz=dir.z>0?1:-1;
    double tx=initial(pos.x,dir.x,x),ty=initial(pos.y,dir.y,y),tz=initial(pos.z,dir.z,z);
    double dx=delta(dir.x),dy=delta(dir.y),dz=delta(dir.z),distance=0;
    Vector n{0,1,0};
    Vec3 previous{1000,1000,1000}; const CachedChunk* current=nullptr;
    auto divide=[](std::int64_t v) { return v>=0 ? v/16 : (v-15)/16; };
    while(distance<maxdist) {
        Vec3 cell{x,y,z};
        if(!valid_voxel_position(cell)) break;
        Vec3 c{divide(x),divide(y),divide(z)};
        if (!(c==previous)) {
            // An unloaded chunk is fog, not procedural data that might contradict the server.
            current=cache.get(c); if(!current) break;
            previous=c;
        }
        if (current->empty) {
            // Skip a fully known empty 8^3 group, otherwise only the current chunk.
            int width=cache.empty_group(c)?8:1;
            auto base=[&](std::int64_t v) { auto q=v/width,r=v%width; return (q-(r<0))*width; };
            Vec3 start{base(c.x),base(c.y),base(c.z)};
            auto boundary=[&](double origin,double d,std::int64_t chunk) {
                if (d==0) return 1e30;
                double edge=double((chunk+(d>0 ? width : 0))*chunk_edge);
                return (edge-origin)/d;
            };
            const double bx=boundary(pos.x,dir.x,start.x), by=boundary(pos.y,dir.y,start.y), bz=boundary(pos.z,dir.z,start.z);
            distance=std::min({bx,by,bz});
            if (distance>=maxdist) break;
            // Match the reference DDA's z/y/x tie order at chunk corners.
            int axis=bx<by && bx<bz ? 0 : by<bz ? 1 : 2;
            n=axis==0 ? Vector{double(-sx),0,0} : axis==1 ? Vector{0,double(-sy),0} : Vector{0,0,double(-sz)};
            const double before=std::nextafter(distance,-1e30);
            x=static_cast<std::int64_t>(std::floor(pos.x+dir.x*before));
            y=static_cast<std::int64_t>(std::floor(pos.y+dir.y*before));
            z=static_cast<std::int64_t>(std::floor(pos.z+dir.z*before));
            auto at_boundary=[&](std::int64_t chunk,int step,bool crossed) {
                return (chunk+(step>0?width:0))*chunk_edge - ((step>0)!=crossed ? 1 : 0);
            };
            if (bx==distance) x=at_boundary(start.x,sx,axis==0);
            if (by==distance) y=at_boundary(start.y,sy,axis==1);
            if (bz==distance) z=at_boundary(start.z,sz,axis==2);
            tx=initial(pos.x,dir.x,x);ty=initial(pos.y,dir.y,y);tz=initial(pos.z,dir.z,z);
            continue;
        }
        Voxel v=current->blocks[index(int(x-c.x*16),int(y-c.y*16),int(z-c.z*16))];
        if(v!=air && (!skip_water || v!=water)) return {v,cell,n,distance};
        if(tx<ty && tx<tz) { distance=tx;tx+=dx;x+=sx;n={double(-sx),0,0}; }
        else if(ty<tz) { distance=ty;ty+=dy;y+=sy;n={0,double(-sy),0}; }
        else { distance=tz;tz+=dz;z+=sz;n={0,0,double(-sz)}; }
    }
    return {air,{}, {}, std::min(distance,maxdist)};
}
Hit trace_scene(const Cache& cache,const EntitySnapshot& entities,Vector pos,Vector dir,double maxdist,bool skip_water=false) {
    auto hit=trace(cache,pos,dir,maxdist,skip_water);
    for(const auto& entity:entities) {
        auto result=entity->trace({pos.x,pos.y,pos.z},{dir.x,dir.y,dir.z},hit.dist);
        if(result && result->distance<hit.dist) {
            auto p=result->local_cell;
            auto centre=entity->world_point({double(p.x)+.5,double(p.y)+.5,double(p.z)+.5});
            if(!entity->rotation_pivot() && !entity->pose6d())centre.y-=entity->offset_y();
            auto n=entity->world_direction({double(result->normal.x),double(result->normal.y),double(result->normal.z)});
            hit={result->material,{std::int64_t(std::floor(centre.x)),std::int64_t(std::floor(centre.y)),std::int64_t(std::floor(centre.z))},
                 {n.x,n.y,n.z},result->distance,entity.get(),p,result->normal};
        }
    }
    return hit;
}
bool same_entity_geometry(const EntitySnapshot& a,const EntitySnapshot& b) {
    if(a.size()!=b.size())return false;
    for(std::size_t i=0;i<a.size();++i)if(a[i]->id()!=b[i]->id() || a[i]->revision()!=b[i]->revision())return false;
    return true;
}
bool entity_solid(const EntitySnapshot& entities,Vec3 p) {
    for(const auto& entity:entities)if(entity->intersects_cell(p))return true;
    return false;
}
