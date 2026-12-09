// Test-only software scene, not compiled or shipped in the game.
// Axis-aligned avatar box, 0.6 x 1.8 x 0.6 metres, in voxel units.
bool avatar_hit(Vector origin, Vector dir, Point feet, double limit, double& distance, Vector& normal) {
    double near_t=0, far_t=limit; Vector n{};
    auto slab=[&](double p,double d,double lo,double hi,Vector low_normal,Vector high_normal) {
        if (std::abs(d)<1e-12) return p>=lo && p<=hi;
        double a=(lo-p)/d, b=(hi-p)/d; Vector side=low_normal;
        if(a>b) { std::swap(a,b);side=high_normal; }
        if(a>near_t) { near_t=a;n=side; } far_t=std::min(far_t,b); return near_t<=far_t;
    };
    if (!slab(origin.x,dir.x,feet.x-3,feet.x+3,{-1,0,0},{1,0,0}) ||
        !slab(origin.y,dir.y,feet.y,feet.y+18,{0,-1,0},{0,1,0}) ||
        !slab(origin.z,dir.z,feet.z-3,feet.z+3,{0,0,-1},{0,0,1})) return false;
    distance=near_t; normal=n; return near_t<=limit;
}
// Reuse three workers between frames instead of creating OS threads every frame.
class RenderWorkers {
    std::mutex mutex_;
    std::condition_variable work_, done_;
    std::thread threads_[3];
    std::function<void(int,int)> job_;
    int height_=0, generation_=0, finished_=0;
    bool stop_=false;
public:
    RenderWorkers() {
        for(int i=0;i<3;++i) threads_[i]=std::thread([this,i] {
            int observed=0;
            std::unique_lock lock(mutex_);
            for (;;) {
                work_.wait(lock,[&]{ return stop_ || generation_!=observed; });
                if(stop_) break;
                observed=generation_; auto task=job_; int h=height_;
                lock.unlock(); task(i*h/4,(i+1)*h/4); lock.lock();
                if(++finished_==3) done_.notify_one();
            }
        });
    }
    ~RenderWorkers() {
        { std::lock_guard lock(mutex_); stop_=true; }
        work_.notify_all();
        for(auto& thread:threads_) thread.join();
    }
    void run(int height, const std::function<void(int,int)>& task) {
        { std::lock_guard lock(mutex_); job_=task; height_=height; finished_=0; ++generation_; }
        work_.notify_all(); task(3*height/4,height);
        std::unique_lock lock(mutex_); done_.wait(lock,[&]{ return finished_==3; });
    }
};
void render_scene(std::vector<std::uint32_t>& pixels,int w,int h,const Cache& cache,const EntitySnapshot& entities,const std::vector<AvatarPose>& players,Vector eye,double yaw,double pitch,double maxdist,Hit selected,int brush_radius) {
    Vector f=look(yaw,pitch),right{std::cos(yaw),0,-std::sin(yaw)};
    Vector up{-std::sin(yaw)*std::sin(pitch),std::cos(pitch),-std::cos(yaw)*std::sin(pitch)};
    const auto avatar_model=players.empty()?nullptr:active_player_voxel_model();
    auto stripe = [&](int first, int last) {
    std::unordered_map<Vec3,std::shared_ptr<const LightCells>,Vec3Hash> light_chunks;
    std::unordered_map<Vec3,std::shared_ptr<const SkyField>,Vec3Hash> sky_chunks;
    struct SurfaceLight {Vec3 chunk;RgbLight rgb;double sun;};
    std::unordered_map<Vec3,SurfaceLight,Vec3Hash> surface_lights;surface_lights.reserve(4096);
    for(int y=first;y<last;++y) for(int x=0;x<w;++x) {
        double px=(2.0*(x+0.5)/w-1)*(double(w)/h)*0.65,py=(1-2.0*(y+0.5)/h)*0.65;
        Vector d=normalize(f+right*px+up*py); auto hit=trace_scene(cache,entities,eye,d,maxdist);
        std::uint32_t avatar_rgba=0u;
        if(avatar_model) {
            for (const auto& p:players) {
                double distance=0.0, nx=0.0, ny=0.0, nz=0.0; std::uint32_t hit_rgba=0u;
                if (avatar_model->trace_posed_ray(eye.x,eye.y,eye.z,d.x,d.y,d.z,p,hit.dist,distance,nx,ny,nz,hit_rgba)) {
                    hit.voxel=0xFFFFu;hit.dist=distance;hit.normal={nx,ny,nz};avatar_rgba=hit_rgba;
                }
            }
        }
        double sky=std::clamp(d.y*0.5+0.5,0.0,1.0);
        double br=175-48*sky,bg=205-40*sky,bb=220-25*sky;
        // Static zenith sun, hidden by any hit in front of it.
        if(!hit.voxel && d.y>0 && std::abs(d.x)<d.y*.045 && std::abs(d.z)<d.y*.045) {br=255;bg=241;bb=178;}
        if(hit.voxel) {
            Vector face=hit.entity?Vector{double(hit.local_normal.x),double(hit.local_normal.y),double(hit.local_normal.z)}:hit.normal;
            int axis=face.x!=0 ? 0 : face.y!=0 ? 1 : 2;
            int direction=axis==0 ? (face.x>0?1:-1) : axis==1 ? (face.y>0?1:-1) : (face.z>0?1:-1);
            auto pixel=(hit.voxel==0xFFFFu)?avatar_rgba:material_pixel(hit.voxel,hit.cell,axis,direction);
            double r=double(pixel&255),g=double((pixel>>8)&255),b=double((pixel>>16)&255);
            if(hit.voxel!=0xFFFFu) {
                Vec3 outside{hit.cell.x+std::int64_t(hit.normal.x),hit.cell.y+std::int64_t(hit.normal.y),hit.cell.z+std::int64_t(hit.normal.z)};
                auto c=address_of(hit.cell).chunk;auto face=surface_lights.find(outside);
                if(face==surface_lights.end() || !(face->second.chunk==c)) {
                    auto it=light_chunks.find(c);
                    if(it==light_chunks.end())it=light_chunks.emplace(c,cache.light_chunk(c)).first;
                    auto light=light_sample(*it->second,outside);double sunlight=1.0;
                    if(cache.direct_sky_level(outside)!=15) {
                        auto si=sky_chunks.find(c);if(si==sky_chunks.end())si=sky_chunks.emplace(c,cache.sky_chunk(c)).first;
                        sunlight=si->second?si->second->at(outside)/15.0:1.0;
                    }
                    face=surface_lights.insert_or_assign(outside,SurfaceLight{c,light,sunlight}).first;
                }
                auto light=face->second.rgb;double sunlight=face->second.sun;
                r*=.08+.92*sunlight+.85*light.r/15.0;g*=.08+.92*sunlight+.85*light.g/15.0;b*=.08+.92*sunlight+.85*light.b/15.0;
            }
            double shade=hit.normal.y>0.5?1.0:hit.normal.x!=0?0.72:0.84;
            if(hit.voxel!=255) {
                auto ao=hit.entity ? ambient_corners(hit.local,axis,direction,[&](Vec3 p){auto i=hit.entity->cells().find(p);return i==hit.entity->cells().end()?Voxel(air):i->second;}) : ambient_corners(hit.cell,axis,direction,[&](Vec3 p){return sample(cache,p,false);});
                Vector q=eye+d*hit.dist;
                if(hit.entity) {auto local=hit.entity->local_point({q.x,q.y,q.z});q={local.x,local.y,local.z};}
                double coords[]={q.x,q.y,q.z};int u=(axis+1)%3,v=(axis+2)%3;
                double a=std::clamp(coords[u]-std::floor(coords[u]),0.0,1.0), b=std::clamp(coords[v]-std::floor(coords[v]),0.0,1.0);
                shade*=ambient_factor(ao[0])*(1-a)*(1-b)+ambient_factor(ao[1])*a*(1-b)+ambient_factor(ao[2])*a*b+ambient_factor(ao[3])*(1-a)*b;
            }
            double fog=std::clamp((hit.dist-maxdist*0.5)/(maxdist*0.5),0.0,1.0)*0.8;
            br=r*shade*(1-fog)+br*fog; bg=g*shade*(1-fog)+bg*fog; bb=b*shade*(1-fog)+bb*fog;
            if (selected.voxel && hit.voxel!=255 && hit.entity==selected.entity) {
                auto hit_cell=hit.entity?hit.local:hit.cell;auto selected_cell=selected.entity?selected.local:selected.cell;
                auto dx=hit_cell.x-selected_cell.x,dy=hit_cell.y-selected_cell.y,dz=hit_cell.z-selected_cell.z;
                if (dx*dx+dy*dy+dz*dz<=brush_radius*brush_radius) {
                    // Highlight the actual block faces under the spherical brush.
                    Vector q=eye+d*hit.dist;
                    if(hit.entity) {auto local=hit.entity->local_point({q.x,q.y,q.z});q={local.x,local.y,local.z};}
                    auto frac=[](double v) { return v-std::floor(v); };
                    double u=face.x!=0 ? frac(q.z) : frac(q.x);
                    double v=face.y!=0 ? frac(q.z) : frac(q.y);
                    bool edge=u<0.09 || u>0.91 || v<0.09 || v>0.91;
                    double alpha=edge ? 0.80 : 0.28;
                    br=br*(1-alpha)+255*alpha; bg=bg*(1-alpha)+225*alpha; bb=bb*(1-alpha)+150*alpha;
                }
            }
        }
        pixels[static_cast<std::size_t>(x+w*y)]=rgb(int(br),int(bg),int(bb));
    }
    };
    static RenderWorkers workers;
    workers.run(h,stripe);
}
template<class P> requires std::same_as<P, Point>
inline void render_scene(std::vector<std::uint32_t>& pixels,int w,int h,const Cache& cache,const EntitySnapshot& entities,const std::vector<P>& player_points,Vector eye,double yaw,double pitch,double maxdist,Hit selected,int brush_radius) {
    std::vector<AvatarPose> poses;poses.reserve(player_points.size());
    for(const auto& pt:player_points)poses.push_back(AvatarPose::from_point(pt));
    render_scene(pixels,w,h,cache,entities,poses,eye,yaw,pitch,maxdist,selected,brush_radius);
}

