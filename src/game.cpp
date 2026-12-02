#include "voxgie/world.hpp"
#include "voxgie/player.hpp"
#include <SDL.h>
#include "voxgie/net.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace voxgie;
using Clock = std::chrono::steady_clock;
using Cache = std::unordered_map<Vec3, std::shared_ptr<const Chunk>, Vec3Hash>;
namespace {
struct Vector { double x,y,z; };
Vector operator+(Vector a, Vector b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Vector operator*(Vector a, double k) { return {a.x*k,a.y*k,a.z*k}; }
Vector normalize(Vector a) { auto l=std::sqrt(a.x*a.x+a.y*a.y+a.z*a.z); return a*(1.0/l); }
Vector look(double yaw, double pitch) { return {std::sin(yaw)*std::cos(pitch),std::sin(pitch),std::cos(yaw)*std::cos(pitch)}; }

class Network {
    struct Entry { std::shared_ptr<const Chunk> chunk; Clock::time_point updated; };
    std::mutex mutex_;
    std::unordered_map<Vec3,Entry,Vec3Hash> chunks_;
    std::deque<Vec3> edits_;
    Vec3 centre_{0,2,0};
    Point position_{8,40,8}, spawn_{};
    bool spawn_ready_=false;
    std::vector<Point> players_;
    std::atomic<bool> running_{true}, connected_{false};
    std::thread thread_;
    unsigned port_;
    std::string message_ = "CONNECTING";
    void fail(const std::string& m) { std::lock_guard lock(mutex_); message_=m; connected_=false; }
    void run() {
        Socket fd=socket(AF_INET,SOCK_STREAM,0);
        if (fd == invalid_socket) { fail("SOCKET ERROR"); return; }
        net_timeout(fd,2000);
        sockaddr_in a{}; a.sin_family=AF_INET; a.sin_port=htons(static_cast<uint16_t>(port_)); a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        if (connect(fd,reinterpret_cast<sockaddr*>(&a),sizeof(a)) != 0) { net_close(fd); fail("SERVER UNAVAILABLE"); return; }
        std::string pending;
        auto request=[&](const std::string& cmd, std::string& response) {
            std::string s=cmd+"\n"; std::size_t sent=0;
            while (sent<s.size()) { auto n=send(fd,s.data()+sent,s.size()-sent,0); if (n<=0) return false; sent+=static_cast<std::size_t>(n); }
            while (pending.find('\n')==std::string::npos) {
                char buf[4096]; auto n=recv(fd,buf,sizeof(buf),0); if(n<=0) return false;
                pending.append(buf,static_cast<std::size_t>(n)); if (pending.size()>65536) return false;
            }
            auto end=pending.find('\n'); response=pending.substr(0,end); pending.erase(0,end+1); return true;
        };
        std::string response;
        if (!request("HELLO",response) || response!="OK VOXGIE 1") { net_close(fd); fail("PROTOCOL ERROR"); return; }
        if (!request("JOIN",response)) { net_close(fd); fail("JOIN FAILED"); return; }
        std::istringstream join(response); std::string ok; std::uint64_t id; Point spawn;
        if (!(join>>ok>>id>>spawn.x>>spawn.y>>spawn.z) || ok!="OK") { net_close(fd); fail("JOIN FAILED"); return; }
        { std::lock_guard lock(mutex_); spawn_=position_=spawn; spawn_ready_=true; connected_=true; message_="CONNECTED"; }
        auto last_state=Clock::time_point{};
        while (running_) {
            if (Clock::now()-last_state >= std::chrono::milliseconds(100)) {
                Point pos; { std::lock_guard lock(mutex_); pos=position_; }
                auto state="STATE "+std::to_string(pos.x)+" "+std::to_string(pos.y)+" "+std::to_string(pos.z);
                if (!request(state,response)) { fail("CONNECTION LOST"); break; }
                std::istringstream input(response); std::string tag; unsigned count=0;
                if (!(input>>tag>>count) || tag!="OK" || count>32) { fail("STATE ERROR"); break; }
                std::vector<Point> others; others.reserve(count); bool valid=true;
                for (unsigned i=0;i<count;++i) { std::uint64_t other_id; Point p; if (!(input>>other_id>>p.x>>p.y>>p.z)) { valid=false; break; } others.push_back(p); }
                if(!valid) { fail("STATE ERROR"); break; }
                { std::lock_guard lock(mutex_); players_=std::move(others); }
                last_state=Clock::now();
            }
            Vec3 target{}; bool have=false, editing=false;
            {
                std::lock_guard lock(mutex_);
                if (!edits_.empty()) { target=edits_.front(); edits_.pop_front(); have=true; editing=true; }
                else {
                    // Fetch missing nearby chunks first; refresh loaded chunks for other clients' edits.
                    double best=1e30; auto now=Clock::now();
                    for (int dy=-3;dy<=3;++dy) for(int dz=-4;dz<=4;++dz) for(int dx=-4;dx<=4;++dx) {
                        Vec3 c{centre_.x+dx,centre_.y+dy,centre_.z+dz}; if (!valid_chunk_position(c)) continue;
                        auto it=chunks_.find(c); bool missing=it==chunks_.end();
                        if (!missing && now-it->second.updated<std::chrono::seconds(3)) continue;
                        double score=dx*dx+dy*dy+dz*dz+(missing ? 0 : 1000);
                        if(score<best) { best=score;target=c;have=true; }
                    }
                    for (auto it=chunks_.begin();it!=chunks_.end();) {
                        auto c=it->first;
                        if (std::abs(c.x-centre_.x)>5 || std::abs(c.y-centre_.y)>4 || std::abs(c.z-centre_.z)>5) it=chunks_.erase(it); else ++it;
                    }
                }
            }
            if (!have) { std::this_thread::sleep_for(std::chrono::milliseconds(20)); continue; }
            if (editing) {
                auto cmd="SET "+std::to_string(target.x)+" "+std::to_string(target.y)+" "+std::to_string(target.z)+" 0";
                if (!request(cmd,response)) { fail("CONNECTION LOST"); break; }
                if (response!="OK") { std::lock_guard lock(mutex_); message_="EDIT FAILED "+response; continue; }
                target=address_of(target).chunk;
            }
            auto cmd="CHUNK "+std::to_string(target.x)+" "+std::to_string(target.y)+" "+std::to_string(target.z);
            if (!request(cmd,response) || response.size()!=3+chunk_volume*2 || response.substr(0,3)!="OK ") { fail("CHUNK ERROR"); break; }
            auto chunk=std::make_shared<Chunk>(); bool valid=true;
            for (std::size_t i=0;i<chunk_volume;++i) {
                char h=response[3+i*2], l=response[4+i*2];
                if (h!='0' || l<'0' || l>'3') { valid=false; break; }
                (*chunk)[i]=static_cast<Voxel>(l-'0');
            }
            if (!valid) { fail("INVALID CHUNK"); break; }
            { std::lock_guard lock(mutex_); chunks_[target]={chunk,Clock::now()}; }
        }
        net_close(fd); connected_=false;
    }
public:
    explicit Network(unsigned port) : port_(port) { thread_=std::thread(&Network::run,this); }
    ~Network() { running_=false; if (thread_.joinable()) thread_.join(); }
    void update(Vec3 c, Point p) { std::lock_guard lock(mutex_); centre_=c; position_=p; }
    bool take_spawn(Point& p) { std::lock_guard lock(mutex_); if(!spawn_ready_) return false; p=spawn_; spawn_ready_=false; return true; }
    Cache snapshot(std::string& message, std::vector<Point>* players=nullptr) {
        std::lock_guard lock(mutex_); Cache out; out.reserve(chunks_.size());
        for (auto& [c,e]:chunks_) out.emplace(c,e.chunk);
        message=message_; if(players) *players=players_; return out;
    }
    void remove(Vec3 p) { std::lock_guard lock(mutex_); if (edits_.size()<16) edits_.push_back(p); }
    bool connected() const { return connected_; }
};
Voxel sample(const Cache& cache, Vec3 p, bool unknown_solid) {
    if (!valid_voxel_position(p)) return unknown_solid ? stone : air;
    auto a=address_of(p); auto it=cache.find(a.chunk);
    if (it==cache.end()) return unknown_solid ? stone : air;
    return (*it->second)[index(a.x,a.y,a.z)];
}
struct Hit { Voxel voxel=air; Vec3 cell{}; Vector normal{}; double dist=0; };
Hit trace(const Cache& cache, Vector pos, Vector dir, double maxdist) {
    std::int64_t x=std::floor(pos.x),y=std::floor(pos.y),z=std::floor(pos.z);
    auto initial=[](double p,double d,std::int64_t c) { return d==0 ? 1e30 : ((d>0 ? c+1.0 : double(c))-p)/d; };
    auto delta=[](double d) { return d==0 ? 1e30 : std::abs(1.0/d); };
    int sx=dir.x>0?1:-1,sy=dir.y>0?1:-1,sz=dir.z>0?1:-1;
    double tx=initial(pos.x,dir.x,x),ty=initial(pos.y,dir.y,y),tz=initial(pos.z,dir.z,z);
    double dx=delta(dir.x),dy=delta(dir.y),dz=delta(dir.z),distance=0;
    Vector n{0,1,0};
    Vec3 previous{1000,1000,1000}; const Chunk* current=nullptr;
    auto divide=[](std::int64_t v) { return v>=0 ? v/16 : (v-15)/16; };
    while(distance<maxdist) {
        Vec3 cell{x,y,z};
        if(x < -coordinate_limit || x >= coordinate_limit || y < -coordinate_limit || y >= coordinate_limit || z < -coordinate_limit || z >= coordinate_limit) break;
        Vec3 c{divide(x),divide(y),divide(z)};
        if (!(c==previous)) {
            auto it=cache.find(c);
            // An unloaded chunk is fog, not procedural data that might contradict the server.
            if(it==cache.end()) break;
            current=it->second.get(); previous=c;
        }
        Voxel v=(*current)[index(int(x-c.x*16),int(y-c.y*16),int(z-c.z*16))];
        if(v!=air) return {v,cell,n,distance};
        if(tx<ty && tx<tz) { distance=tx;tx+=dx;x+=sx;n={double(-sx),0,0}; }
        else if(ty<tz) { distance=ty;ty+=dy;y+=sy;n={0,double(-sy),0}; }
        else { distance=tz;tz+=dz;z+=sz;n={0,0,double(-sz)}; }
    }
    return {air,{}, {}, std::min(distance,maxdist)};
}
std::uint32_t rgb(int r,int g,int b) { return 0xff000000u|(std::uint32_t(std::clamp(r,0,255))<<16)|(std::uint32_t(std::clamp(g,0,255))<<8)|std::clamp(b,0,255); }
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
void render_scene(std::vector<std::uint32_t>& pixels,int w,int h,const Cache& cache,const std::vector<Point>& players,Vector eye,double yaw,double pitch) {
    Vector f=look(yaw,pitch),right{std::cos(yaw),0,-std::sin(yaw)};
    Vector up{-std::sin(yaw)*std::sin(pitch),std::cos(pitch),-std::cos(yaw)*std::sin(pitch)};
    auto stripe = [&](int first, int last) {
    for(int y=first;y<last;++y) for(int x=0;x<w;++x) {
        double px=(2.0*(x+0.5)/w-1)*(double(w)/h)*0.65,py=(1-2.0*(y+0.5)/h)*0.65;
        Vector d=normalize(f+right*px+up*py); auto hit=trace(cache,eye,d,80);
        for (const auto& p:players) {
            double distance; Vector normal;
            if (avatar_hit(eye,d,p,hit.dist,distance,normal)) { hit.voxel=4;hit.dist=distance;hit.normal=normal; }
        }
        double sky=std::clamp(d.y*0.5+0.5,0.0,1.0);
        double br=175-48*sky,bg=205-40*sky,bb=220-25*sky;
        if(hit.voxel) {
            double r=hit.voxel==4?224:hit.voxel==grass?103:hit.voxel==dirt?144:130;
            double g=hit.voxel==4?120:hit.voxel==grass?160:hit.voxel==dirt?112:138;
            double b=hit.voxel==4?85:hit.voxel==grass?103:hit.voxel==dirt?83:143;
            if(hit.voxel==grass && hit.normal.y<0.5) { r=124;g=139;b=94; }
            double shade=hit.normal.y>0.5?1.0:hit.normal.x!=0?0.72:0.84;
            double fog=std::clamp((hit.dist-40)/40,0.0,1.0)*0.8;
            br=r*shade*(1-fog)+br*fog; bg=g*shade*(1-fog)+bg*fog; bb=b*shade*(1-fog)+bb*fog;
        }
        pixels[static_cast<std::size_t>(x+w*y)]=rgb(int(br),int(bg),int(bb));
    }
    };
    static RenderWorkers workers;
    workers.run(h,stripe);
}
// Compact 5x7 font: keeps the prototype free of external fonts and asset paths.
const char* glyph(char c) {
    switch(c) {
#define G(ch,s) case ch: return s;
G('A',"01110100011000111111100011000110001") G('B',"11110100011000111110100011000111110") G('C',"01111100001000010000100001000001111")
G('D',"11110100011000110001100011000111110") G('E',"11111100001000011110100001000011111") G('F',"11111100001000011110100001000010000")
G('G',"01111100001000010111100011000101111") G('H',"10001100011000111111100011000110001") G('I',"11111001000010000100001000010011111")
G('J',"00111000100001000010100101001001100") G('K',"10001100101010011000101001001010001") G('L',"10000100001000010000100001000011111")
G('M',"10001110111010110101100011000110001") G('N',"10001110011010110011100011000110001") G('O',"01110100011000110001100011000101110")
G('P',"11110100011000111110100001000010000") G('Q',"01110100011000110001101011001001101") G('R',"11110100011000111110101001001010001")
G('S',"01111100001000001110000010000111110") G('T',"11111001000010000100001000010000100") G('U',"10001100011000110001100011000101110")
G('V',"10001100011000110001100010101000100") G('W',"10001100011000110101101011101110001") G('X',"10001100010101000100010101000110001")
G('Y',"10001100010101000100001000010000100") G('Z',"11111000010001000100010001000011111")
G('0',"01110100011001110101110011000101110") G('1',"00100011000010000100001000010001110") G('2',"01110100010000100010001000100011111")
G('3',"11110000010000101110000010000111110") G('4',"00010001100101010010111110001000010") G('5',"11111100001000011110000010000111110")
G('6',"01110100001000011110100011000101110") G('7',"11111000010001000100010000100001000") G('8',"01110100011000101110100011000101110") G('9',"01110100011000101111000010000101110")
G('-',"00000000000000011111000000000000000") G('.',"00000000000000000000000000011000110") G(':',"00000001100011000000001100011000000") G('/',"00001000100001000100010001000010000")
#undef G
    default: return "00000000000000000000000000000000000";
    }
}
void text(SDL_Renderer* r,int x,int y,const std::string& s,int scale,SDL_Color color) {
    SDL_SetRenderDrawColor(r,color.r,color.g,color.b,color.a); int start=x;
    for(char ch:s) { if(ch=='\n'){x=start;y+=9*scale;continue;} const char* p=glyph(ch);
        for(int row=0;row<7;++row) for(int col=0;col<5;++col) if(p[row*5+col]=='1') { SDL_Rect b{x+col*scale,y+row*scale,scale,scale};SDL_RenderFillRect(r,&b); }
        x+=6*scale;
    }
}
void rect(SDL_Renderer* r,int x,int y,int w,int h,SDL_Color c) { SDL_SetRenderDrawColor(r,c.r,c.g,c.b,c.a);SDL_Rect a{x,y,w,h};SDL_RenderFillRect(r,&a); }
bool save_screenshot(SDL_Renderer* renderer, const char* path) {
    std::vector<std::uint32_t> data(960*540);
    if (SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_ARGB8888,data.data(),960*4)!=0) return false;
    std::ofstream out(path,std::ios::binary); out<<"P6\n960 540\n255\n";
    for(auto p:data) { char c[3]={char(p>>16),char(p>>8),char(p)};out.write(c,3); }
    return bool(out);
}
}
int main(int argc,char** argv) {
    unsigned port=27020; std::string screenshot; bool exercise=false, fly_smoke=false;
    for(int i=1;i<argc;++i) {
        std::string arg=argv[i];
        if(arg=="--port" && i+1<argc) { try { auto s=std::string(argv[++i]); std::size_t n; auto p=std::stoul(s,&n); if(n!=s.size()||p==0||p>65535) throw std::out_of_range("port"); port=static_cast<unsigned>(p); } catch(...) { std::cerr<<"Invalid port\n";return 1; } }
        else if(arg=="--smoke" && i+1<argc) screenshot=argv[++i];
        else if(arg=="--exercise") exercise=true;
        else if(arg=="--fly-smoke") fly_smoke=true;
        else { std::cerr<<"Usage: voxgie_game [--port PORT] [--smoke screenshot.ppm]\n";return 1; }
    }
    if ((exercise || fly_smoke) && screenshot.empty()) { std::cerr << "--exercise requires --smoke\n"; return 1; }
    NetRuntime net; if (!net.ok) { std::cerr << "Socket initialization failed\n"; return 1; }
    if(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_TIMER)!=0) { std::cerr<<"SDL: "<<SDL_GetError()<<'\n';return 1; }
    SDL_Window* win=SDL_CreateWindow("VoxGie - prototype",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,960,540,SDL_WINDOW_RESIZABLE);
    if(!win) { std::cerr<<"Window: "<<SDL_GetError()<<'\n';SDL_Quit();return 1; }
    SDL_Renderer* renderer=SDL_CreateRenderer(win,-1,SDL_RENDERER_ACCELERATED|SDL_RENDERER_PRESENTVSYNC);
    if(!renderer) renderer=SDL_CreateRenderer(win,-1,SDL_RENDERER_SOFTWARE);
    if(!renderer) { std::cerr<<"Renderer: "<<SDL_GetError()<<'\n';SDL_DestroyWindow(win);SDL_Quit();return 1; }
    SDL_RenderSetLogicalSize(renderer,960,540); SDL_SetRenderDrawBlendMode(renderer,SDL_BLENDMODE_BLEND);
    constexpr int rw=240,rh=135;
    SDL_Texture* tex=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,rw,rh);
    if(!tex) { std::cerr<<"Texture: "<<SDL_GetError()<<'\n';SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();return 1; }
    std::vector<std::uint32_t> pixels(rw*rh); Player player; double yaw=0,pitch=-0.12;
    bool paused=false, running=true; SDL_SetRelativeMouseMode(SDL_TRUE);
    Network network(port); auto last=Clock::now(), started=last; int result=0, frames=0;
    bool sent_click=false, sent_pause=false, sent_resume=false, sent_second_pause=false;
    if (exercise || fly_smoke) { SDL_Event key{}; key.type=SDL_KEYDOWN; key.key.keysym.sym=SDLK_f; SDL_PushEvent(&key); }
    while(running) {
        auto now=Clock::now(); double dt=std::chrono::duration<double>(now-last).count();last=now;
        if (exercise && !sent_click && now-started>std::chrono::milliseconds(1400)) {
            SDL_Event click{}; click.type=SDL_MOUSEBUTTONDOWN; click.button.button=SDL_BUTTON_LEFT; SDL_PushEvent(&click); sent_click=true;
        }
        if (exercise && !sent_pause && now-started>std::chrono::milliseconds(2200)) {
            SDL_Event key{}; key.type=SDL_KEYDOWN; key.key.keysym.sym=SDLK_ESCAPE; SDL_PushEvent(&key); sent_pause=true;
        }
        if (exercise && !sent_resume && now-started>std::chrono::milliseconds(2450)) {
            SDL_Event click{}; click.type=SDL_MOUSEBUTTONDOWN; click.button.button=SDL_BUTTON_LEFT; click.button.x=480; click.button.y=280; SDL_PushEvent(&click); sent_resume=true;
        }
        if (exercise && !sent_second_pause && now-started>std::chrono::milliseconds(2750)) {
            SDL_Event key{}; key.type=SDL_KEYDOWN; key.key.keysym.sym=SDLK_ESCAPE; SDL_PushEvent(&key); sent_second_pause=true;
        }
        SDL_Event e;
        while(SDL_PollEvent(&e)) {
            if(e.type==SDL_QUIT) running=false;
            if(e.type==SDL_KEYDOWN && !e.key.repeat) {
                if(e.key.keysym.sym==SDLK_ESCAPE) { paused=!paused; SDL_SetRelativeMouseMode(paused?SDL_FALSE:SDL_TRUE); }
                else if(!paused && e.key.keysym.sym==SDLK_f) { player.flying=!player.flying; player.velocity_y=0; }
                else if(paused && e.key.keysym.sym==SDLK_q) running=false;
            }
            if(!paused && e.type==SDL_MOUSEMOTION) { yaw+=e.motion.xrel*0.0025; pitch=std::clamp(pitch-e.motion.yrel*0.0025,-1.54,1.54); }
            if(paused && e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT) {
                float mx,my; SDL_RenderWindowToLogical(renderer,e.button.x,e.button.y,&mx,&my);
                if(mx>=350 && mx<=610 && my>=260 && my<=300) { paused=false;SDL_SetRelativeMouseMode(SDL_TRUE); }
                if(mx>=350 && mx<=610 && my>=316 && my<=356) running=false;
                continue; // A menu click must not remove the block behind the button.
            }
            if(!paused && e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT && network.connected()) {
                std::string status; auto cache=network.snapshot(status);
                Vector eye{player.feet.x,player.feet.y+16.2,player.feet.z}; auto hit=trace(cache,eye,look(yaw,pitch),50);
                if(hit.voxel) network.remove(hit.cell);
            }
        }
        Point spawn;
        if (network.take_spawn(spawn)) { player.feet=spawn; player.velocity_y=0; }
        Vec3 pos{static_cast<std::int64_t>(std::floor(player.feet.x)),static_cast<std::int64_t>(std::floor(player.feet.y)),static_cast<std::int64_t>(std::floor(player.feet.z))};
        network.update(address_of(pos).chunk, player.feet);
        std::string status; std::vector<Point> others; Cache cache=network.snapshot(status,&others);
        if(!paused && network.connected()) {
            const Uint8* keys=SDL_GetKeyboardState(nullptr);
            double forward=double(keys[SDL_SCANCODE_W])-double(keys[SDL_SCANCODE_S]);
            double strafe=double(keys[SDL_SCANCODE_D])-double(keys[SDL_SCANCODE_A]);
            double length=std::sqrt(forward*forward+strafe*strafe); if(length>1){forward/=length;strafe/=length;}
            double speed=35.0*std::min(dt,0.05);
            double vertical=double(keys[SDL_SCANCODE_SPACE])-double(keys[SDL_SCANCODE_LSHIFT]||keys[SDL_SCANCODE_RSHIFT]);
            move_player(player,(std::sin(yaw)*forward+std::cos(yaw)*strafe)*speed,(std::cos(yaw)*forward-std::sin(yaw)*strafe)*speed,vertical,dt,[&](Vec3 p){return sample(cache,p,true)!=air;});
        }
        Vector eye{player.feet.x,player.feet.y+16.2,player.feet.z};
        render_scene(pixels,rw,rh,cache,others,eye,yaw,pitch);
        SDL_UpdateTexture(tex,nullptr,pixels.data(),rw*4); SDL_RenderCopy(renderer,tex,nullptr,nullptr);
        rect(renderer,0,0,960,38,{13,27,31,210});
        text(renderer,15,12,"VOXGIE / TEST WORLD",2,{220,240,226,255});
        text(renderer,650,12,player.flying?"MODE FLIGHT":"MODE WALK",2,{160,235,194,255});
        rect(renderer,8,490,825,42,{13,27,31,190});
        text(renderer,18,502,"WASD MOVE  /  F FLY  /  SPACE SHIFT UP DOWN  /  LMB REMOVE  /  ESC PAUSE",1,{225,239,230,255});
        text(renderer,18,516,status,1,{175,220,190,255});
        rect(renderer,477,261,6,18,{255,255,255,220}); rect(renderer,471,267,18,6,{255,255,255,220});
        if(paused) {
            rect(renderer,0,0,960,540,{4,12,15,170}); rect(renderer,310,155,340,240,{20,39,40,245});
            text(renderer,415,185,"PAUSED",3,{237,248,239,255});
            text(renderer,343,228,"SERVER KEEPS RUNNING",1,{164,199,181,255});
            rect(renderer,350,260,260,40,{93,166,127,255}); text(renderer,420,273,"RESUME",2,{12,35,25,255});
            rect(renderer,350,316,260,40,{47,72,67,255}); text(renderer,438,329,"QUIT",2,{230,244,233,255});
            text(renderer,380,375,"ESC RESUME / Q QUIT",1,{180,205,190,255});
        }
        ++frames;
        if(!screenshot.empty() && Clock::now()-started>std::chrono::seconds(3)) {
            if(!network.connected() || cache.empty() || (exercise && (!player.flying || !paused || !sent_resume || !sent_second_pause)) || !save_screenshot(renderer,screenshot.c_str())) { std::cerr<<"Smoke test failed: "<<status<<'\n';result=1; }
            std::cout << "Frames: " << frames << " in " << std::chrono::duration<double>(Clock::now()-started).count() << " seconds; loaded chunks: " << cache.size() << "\n";
            running=false;
        }
        SDL_RenderPresent(renderer);
        SDL_Delay(1);
    }
    SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();return result;
}
