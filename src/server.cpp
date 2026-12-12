#include "voxgie/protocol.hpp"
#include "voxgie/generators.hpp"
#include "voxgie/storage.hpp"
#include "voxgie/server.hpp"
#include "voxgie/local_transport.hpp"
#include "voxgie/session_log.hpp"
#include "voxgie/secure_transport.hpp"
#include "voxgie/social.hpp"
#include "voxgie/player_model.hpp"
#include "voxgie/player_position_store.hpp"
#include "voxgie/nickname_registry.hpp"
#include "voxgie/world_catalog.hpp"
#include "voxgie/survival.hpp"
#include "voxgie/rate_limit.hpp"
#include "voxgie/scene.hpp"
#include <chrono>
#include <array>
#include <deque>
#include <memory>
#include <algorithm>
#include <cmath>
#include <sstream>
#include <string_view>
#include <cstdint>
#include "voxgie/net.hpp"
#include <charconv>
#include <cerrno>
#include <cstring>
#include <iostream>
#include <limits>
#include <iomanip>
#include <string>
#include <thread>
#include <vector>

namespace {
class BatchGenPool {
public:
    struct SkyJob {
        voxgie::Vec3 key{};
        std::shared_ptr<const voxgie::SkyOccluders> result;
        std::vector<std::size_t> waiters;
    };
private:
    std::mutex m_;
    std::condition_variable cv_work_, cv_done_;
    const voxgie::World* world_ = nullptr;
    const std::vector<voxgie::LocalChunkRequest>* reqs_ = nullptr;
    const std::vector<std::size_t>* indices_ = nullptr;
    std::vector<voxgie::LocalChunkBatchItemReply>* reps_ = nullptr;
    std::vector<SkyJob>* sky_jobs_ = nullptr;
    std::atomic<std::size_t> next_sky_{0};
    std::atomic<std::size_t> next_{0};
    std::size_t remaining_ = 0;
    std::uint64_t job_id_ = 0;
    bool stop_ = false;
    std::vector<std::thread> threads_;

    void execute_work() {
        if (sky_jobs_) {
            for (;;) {
                const std::size_t sk = next_sky_.fetch_add(1, std::memory_order_relaxed);
                if (sk >= sky_jobs_->size()) break;
                auto& sj = (*sky_jobs_)[sk];
                sj.result = std::make_shared<const voxgie::SkyOccluders>(
                    world_->compute_procedural_sky_layers(sj.key.x, sj.key.z));
            }
        }
        if (indices_) {
            for (;;) {
                const std::size_t k = next_.fetch_add(1, std::memory_order_relaxed);
                if (k >= indices_->size()) break;
                const std::size_t idx = (*indices_)[k];
                const auto coord = (*reqs_)[idx].coord;
                auto& rep = (*reps_)[idx];
                auto blocks = world_->generate_procedural_chunk(coord);
                if (std::all_of(blocks.begin() + 1, blocks.end(), [&](voxgie::Voxel v) { return v == blocks[0]; })) {
                    rep.uniform = blocks[0];
                } else {
                    auto chunk = std::make_shared<voxgie::CachedChunk>();
                    chunk->blocks = std::move(blocks);
                    chunk->empty = false;
                    chunk->index_lamps();
                    rep.chunk = std::move(chunk);
                }
            }
        }
    }

    void worker_loop() {
        std::uint64_t seen_job = 0;
        for (;;) {
            {
                std::unique_lock lock(m_);
                cv_work_.wait(lock, [&] { return stop_ || job_id_ != seen_job; });
                if (stop_) return;
                seen_job = job_id_;
            }
            execute_work();
            {
                std::lock_guard lock(m_);
                if (--remaining_ == 0) cv_done_.notify_one();
            }
        }
    }
public:
    explicit BatchGenPool(int nthreads) {
        nthreads = std::clamp(nthreads, 1, 12);
        threads_.reserve(static_cast<std::size_t>(nthreads));
        for (int i = 0; i < nthreads; ++i) threads_.emplace_back([this] { worker_loop(); });
    }
    ~BatchGenPool() {
        { std::lock_guard lock(m_); stop_ = true; }
        cv_work_.notify_all();
        for (auto& t : threads_) if (t.joinable()) t.join();
    }
    void run(const voxgie::World& world,
             const std::vector<voxgie::LocalChunkRequest>& reqs,
             const std::vector<std::size_t>& indices,
             std::vector<voxgie::LocalChunkBatchItemReply>& reps,
             std::vector<SkyJob>& sky_jobs) {
        if (indices.empty() && sky_jobs.empty()) return;
        // Fast inline path for tiny single-chunk/edit batches without condition-variable wake overhead:
        if (indices.size() + sky_jobs.size() <= 2) {
            world_ = &world;
            reqs_ = &reqs;
            indices_ = &indices;
            reps_ = &reps;
            sky_jobs_ = &sky_jobs;
            next_sky_.store(0, std::memory_order_relaxed);
            next_.store(0, std::memory_order_relaxed);
            execute_work();
            return;
        }
        {
            std::lock_guard lock(m_);
            world_ = &world;
            reqs_ = &reqs;
            indices_ = &indices;
            reps_ = &reps;
            sky_jobs_ = &sky_jobs;
            next_sky_.store(0, std::memory_order_relaxed);
            next_.store(0, std::memory_order_relaxed);
            remaining_ = threads_.size();
            ++job_id_;
        }
        cv_work_.notify_all();
        // Calling server thread participates directly instead of idling on cv_done_!
        execute_work();
        std::unique_lock lock(m_);
        cv_done_.wait(lock, [&] { return remaining_ == 0; });
    }
};
struct Client {
    Socket fd; std::string input, output; bool alive = true; bool read_closed = false;
    std::uint32_t remote_ip=0; // Network-order IPv4; used only for pre-authentication limits.
    // Bounded to one socket read; work is shared fairly between peers.
    std::string inbound;
    std::uint64_t id=0; bool joined=false; double x=0,y=0,z=0;
    double yaw=0,pitch=0,vx=0,vy=0,vz=0; std::uint32_t anim_flags=0; bool has_pose=false;
    std::chrono::steady_clock::time_point last_state_tp{};
    double trail_x=0,trail_y=0,trail_z=0; bool trail_ready=false, right_foot=false;
    bool lan_peer=false; bool entity_mode=false; bool angular_mode=false; bool large_angular=false; bool rigid6d_mode=false; bool protocol_chosen=false; std::string peer; std::string nickname; int ping=-1; std::chrono::steady_clock::time_point last_chat{};
    std::unique_ptr<voxgie::SecureStream> tls;bool tls_ready=false,tls_check_pending=true;
    int tls_wait=voxgie::secure_want_read,tls_read_wait=voxgie::secure_want_read,tls_write_wait=voxgie::secure_want_write;
    // Heap allocation remains stable if the client vector moves during a pending TLS write.
    std::unique_ptr<std::string> tls_pending_write;std::chrono::steady_clock::time_point tls_deadline{};
    std::chrono::steady_clock::time_point last_progress{},partial_since{};
    voxgie::RateBucket edit_budget{40,40},request_budget{1024,512};
    bool pending_command=false,can_edit=true;std::string auth_identity;
    bool position_dirty=false, profile_ready=false;
    bool nickname_policy=false, nickname_profiles=false, allow_nickname_changes=false, allow_other_nicknames=false;
    std::string profile_key;
    voxgie::SurvivalState vitals;
    bool vitals_loaded=false;
    bool approval_required=false;
    std::uint64_t approval_id=0;
    std::chrono::steady_clock::time_point approval_deadline{},next_approval_file_check{};
    std::chrono::steady_clock::time_point position_saved_at{};
};
bool visible_player(const Client& c) noexcept {
    return c.joined && c.alive && !c.read_closed && (!c.nickname_profiles || c.profile_ready);
}
template<class Int>
inline void srv_append_int(std::string& dst, Int v) {
    char buf[32];
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v);
    if (ec == std::errc{}) dst.append(buf, static_cast<std::size_t>(ptr - buf));
}
inline void srv_append_double(std::string& dst, double v, int prec) {
    if (std::abs(v) < 1e-12) { dst.push_back('0'); return; }
    if (std::abs(v - 1.0) < 1e-12) { dst.push_back('1'); return; }
    if (std::abs(v + 1.0) < 1e-12) { dst.append("-1"); return; }
    char buf[48];
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::general, prec);
    if (ec == std::errc{}) dst.append(buf, static_cast<std::size_t>(ptr - buf));
    else dst.push_back('0');
}
inline void srv_append_fixed6(std::string& dst, double v) {
    char buf[48];
    auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, 6);
    if (ec == std::errc{}) dst.append(buf, static_cast<std::size_t>(ptr - buf));
    else dst.append("0.000000");
}
constexpr bool srv_space(char c) noexcept {
    return c == ' ' || static_cast<unsigned>(static_cast<unsigned char>(c) - '\t') < 5u;
}
template<std::size_t N>
std::size_t srv_split_tokens(std::string_view line, std::array<std::string_view, N>& out) noexcept {
    std::size_t count = 0, i = 0;
    while (i < line.size()) {
        while (i < line.size() && srv_space(line[i])) ++i;
        if (i >= line.size()) break;
        std::size_t end = i + 1;
        while (end < line.size() && !srv_space(line[end])) ++end;
        if (count < out.size()) out[count] = line.substr(i, end - i);
        ++count;
        i = end;
    }
    return count;
}
std::string player_request(Client& client, const std::vector<Client>& clients, const std::string& line, std::uint64_t& next_id, const voxgie::World& world, voxgie::Scene* scene=nullptr) {
    std::array<std::string_view, 12> toks{};
    const std::size_t tc = srv_split_tokens(line, toks);
    if (tc == 0) return {};
    const std::string_view cmd = toks[0];
    if (cmd=="JOIN") {
        if (tc != 1) return "ERR arguments\n";
        if (client.joined) return "ERR joined\n";
        client.joined=true; client.id=next_id++;
        client.nickname=(client.auth_identity.empty() || client.nickname_profiles)?"P"+std::to_string(client.id):client.auth_identity;
        for(unsigned suffix=1;;++suffix) {
            bool used=false;for(const auto& c:clients)if(&c!=&client && c.joined && c.alive && !c.read_closed && voxgie::social_nickname_key(c.nickname)==voxgie::social_nickname_key(client.nickname))used=true;
            if(!used)break;
            if(!client.auth_identity.empty() && !client.nickname_profiles) {client.joined=false;return "ERR identity\n";}
            client.nickname="P"+std::to_string(client.id)+"_"+std::to_string(suffix);
        }
        client.x=8.0+double((client.id % 8)*10); client.z=8.0+double(((client.id / 8)%8)*10);
        client.y=40.0;
        if(world.terrain_version()!=voxgie::TerrainVersion::legacy) {
            // Place the entire player footprint above solid terrain, including edits.
            int top=-9999;
            const bool unedited = (world.modified_chunks() == 0);
            for(int z=int(client.z)-3;z<int(client.z)+3;++z) for(int x=int(client.x)-3;x<int(client.x)+3;++x) {
                int y_hi = 472, y_lo = -96;
                if(world.terrain_version()==voxgie::TerrainVersion::realistic) {
                    const auto col = voxgie::sample_earth_column_fast(voxgie::TerrainVersion::realistic, x, z, world.seed());
                    y_hi = unedited ? (col.ground_y + 224) : std::max(472, col.ground_y + 224);
                    y_lo = std::min(-96, col.ground_y - 32);
                } else if(world.terrain_version()==voxgie::TerrainVersion::islands && unedited) {
                    const auto icol = voxgie::sample_island_column(x, z, world.seed());
                    if(!icol.any()) continue;
                    y_hi = std::min(voxgie::islands_max_world_y, icol.highest_y() + 56);
                    y_lo = std::max(voxgie::islands_min_world_y, icol.lowest_y() - 4);
                } else if(world.terrain_version()==voxgie::TerrainVersion::flat && unedited) {
                    y_hi = voxgie::flat_ground_y + 2;
                    y_lo = voxgie::flat_ground_y - 2;
                }
                for(int y=y_hi;y>=y_lo;--y) {
                    const auto v=world.view_get({x,y,z});
                    if(v!=voxgie::air && v!=voxgie::water) {top=std::max(top,y);break;}
                }
            }
            if(world.terrain_version()==voxgie::TerrainVersion::flat) {
                client.y = (top > -9999) ? (top + 1.0) : 1.0;
            } else if(world.terrain_version()==voxgie::TerrainVersion::islands) {
                client.y = (top > -9999) ? (top + 1.0) : 72.0;
            } else {
                client.y = std::max(40.0, double(std::max(-96, top)) + 1.0);
            }
        }
        return "OK " + std::to_string(client.id) + " " + std::to_string(client.x) + " " + std::to_string(client.y) + " " + std::to_string(client.z) + "\n";
    }
    if (cmd!="STATE") return {};
    if (tc != 4 && tc != 10) return "ERR arguments\n";
    auto parse_d=[](std::string_view s,double& v)->bool {
        if(!s.empty() && s.front()=='+') s.remove_prefix(1);
        if(s.empty()) return false;
        auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        return ec == std::errc{} && ptr == s.data() + s.size() && std::isfinite(v);
    };
    double x=0,y=0,z=0;
    if (!parse_d(toks[1],x) || !parse_d(toks[2],y) || !parse_d(toks[3],z)) return "ERR arguments\n";
    double yaw=0,pitch=0,vx=0,vy=0,vz=0;
    std::uint32_t flags=0;
    if (tc == 10) {
        if(!parse_d(toks[4],yaw) || !parse_d(toks[5],pitch) ||
           !parse_d(toks[6],vx)  || !parse_d(toks[7],vy)    || !parse_d(toks[8],vz)) return "ERR arguments\n";
        auto [fe,fec]=std::from_chars(toks[9].data(),toks[9].data()+toks[9].size(),flags);
        if(fec!=std::errc{} || fe!=toks[9].data()+toks[9].size()) return "ERR arguments\n";
        if(std::abs(yaw)>1000.0 || std::abs(pitch)>4.0 ||
           std::abs(vx)>2000.0 || std::abs(vy)>2000.0 || std::abs(vz)>2000.0) return "ERR arguments\n";
    }
    if (!client.joined) return "ERR join\n";
    if (x < -double(voxgie::coordinate_limit) || x >= double(voxgie::coordinate_limit) || z < -double(voxgie::coordinate_limit) || z >= double(voxgie::coordinate_limit) || y < -double(voxgie::vertical_coordinate_limit) || y >= double(voxgie::vertical_coordinate_limit)) return "ERR range\n";
    const auto now_tp=std::chrono::steady_clock::now();
    if (tc == 10) {
        // Server-side sanity clamp for v12 player movement: enforce world barrier and cap extreme single-packet teleports
        constexpr double kBarrier = static_cast<double>(voxgie::player_coordinate_barrier);
        x = std::clamp(x, -kBarrier, kBarrier);
        z = std::clamp(z, -kBarrier, kBarrier);
        if (client.has_pose && client.last_state_tp != std::chrono::steady_clock::time_point{}) {
            const double dt = std::clamp(std::chrono::duration<double>(now_tp - client.last_state_tp).count(), 0.0, 5.0);
            const double max_step = std::max(512.0, dt * 1600.0);
            const double dx = x - client.x, dy = y - client.y, dz = z - client.z;
            const double dist2 = dx * dx + dy * dy + dz * dz;
            if (dist2 > max_step * max_step) {
                const double s = max_step / std::sqrt(dist2);
                x = client.x + dx * s;
                y = client.y + dy * s;
                z = client.z + dz * s;
            }
        }
        client.yaw=yaw; client.pitch=pitch;
        client.vx=vx; client.vy=vy; client.vz=vz;
        client.anim_flags=flags | voxgie::avatar_flag_oriented;
        client.has_pose=true;
    } else if (client.last_state_tp!=std::chrono::steady_clock::time_point{}) {
        const double dt=std::chrono::duration<double>(now_tp-client.last_state_tp).count();
        if(dt>1e-3 && dt<1.0) {
            client.vx=std::clamp((x-client.x)/dt,-200.0,200.0);
            client.vy=std::clamp((y-client.y)/dt,-200.0,200.0);
            client.vz=std::clamp((z-client.z)/dt,-200.0,200.0);
        }
    }
    client.last_state_tp=now_tp;
    client.x=x; client.y=y; client.z=z;
    client.position_dirty=true;
    if(scene && scene->physics_enabled() && client.can_edit) {
        if(!client.trail_ready) {
            client.trail_x=x; client.trail_y=y; client.trail_z=z; client.trail_ready=true;
        } else {
            const double dx=x-client.trail_x, dz=z-client.trail_z, dy=y-client.trail_y;
            const double hdist=std::hypot(dx,dz);
            if(hdist>=4.2) {
                if(hdist<=28.0 && std::abs(dy)<=2.5) {
                    scene->step_player_footprint(client.trail_x,client.trail_y,client.trail_z,x,y,z,client.right_foot);
                }
                client.trail_x=x; client.trail_y=y; client.trail_z=z;
            } else if(std::abs(dy)>2.5) {
                client.trail_x=x; client.trail_y=y; client.trail_z=z;
            }
        }
    }
    unsigned count=0;
    for (const auto& other:clients) if (visible_player(other) && other.id!=client.id) ++count;
    if (count == 0) return "OK 0\n";
    std::string out;
    out.reserve(16 + count * 96);
    out.append("OK ");
    srv_append_int(out, count);
    for (const auto& other:clients) if (visible_player(other) && other.id!=client.id) {
        out.push_back(' '); srv_append_int(out, other.id);
        out.push_back(' '); srv_append_fixed6(out, other.x);
        out.push_back(' '); srv_append_fixed6(out, other.y);
        out.push_back(' '); srv_append_fixed6(out, other.z);
        if(client.rigid6d_mode) {
            const std::uint32_t out_flags=other.has_pose?(other.anim_flags|voxgie::avatar_flag_oriented):0u;
            out.push_back(' '); srv_append_fixed6(out, other.yaw);
            out.push_back(' '); srv_append_fixed6(out, other.pitch);
            out.push_back(' '); srv_append_fixed6(out, other.vx);
            out.push_back(' '); srv_append_fixed6(out, other.vy);
            out.push_back(' '); srv_append_fixed6(out, other.vz);
            out.push_back(' '); srv_append_int(out, out_flags);
        }
    }
    out.push_back('\n');
    return out;
}
struct SocialRoom {std::uint64_t sequence=0;std::deque<voxgie::SocialMessage> messages;};
std::string social_request(Client& client,const std::vector<Client>& clients,SocialRoom& room,const std::string& line) {
    if(!line.starts_with("SOCIAL_"))return {};
    std::istringstream in(line);std::string cmd,arg,extra;in>>cmd;
    if(cmd!="SOCIAL_NICK" && cmd!="SOCIAL_CHAT" && cmd!="SOCIAL_POLL")return {};
    if(!client.joined)return "ERR join\n";
    if(cmd=="SOCIAL_NICK") {
        std::string name;
        if(!(in>>arg) || (in>>extra) || !voxgie::social_unhex(arg,name,voxgie::social_nick_bytes) || !voxgie::valid_nickname(name))return "ERR nickname\n";
        if(!client.auth_identity.empty() && name!=client.auth_identity)return "ERR nickname_locked\n";
        for(const auto& c:clients)if(&c!=&client && visible_player(c) && voxgie::social_nickname_key(c.nickname)==voxgie::social_nickname_key(name))return "ERR nickname_taken\n";
        client.nickname=std::move(name);return "OK\n";
    }
    if(cmd=="SOCIAL_CHAT") {
        std::string text;
        if(!(in>>arg) || (in>>extra) || !voxgie::social_unhex(arg,text,voxgie::social_chat_bytes) || !voxgie::valid_chat(text))return "ERR chat\n";
        const auto now=std::chrono::steady_clock::now();
        if(client.last_chat!=std::chrono::steady_clock::time_point{} && now-client.last_chat<std::chrono::milliseconds(500))return "ERR rate\n";
        client.last_chat=now;
        room.messages.push_back({++room.sequence,client.id,client.nickname,std::move(text)});
        if(room.messages.size()>voxgie::social_history)room.messages.pop_front();
        return "OK " + std::to_string(room.sequence)+"\n";
    }
    std::string latency;std::uint64_t cursor=0;unsigned ping=0;
    if(!(in>>arg>>latency) || (in>>extra))return "ERR arguments\n";
    auto [p,e]=std::from_chars(arg.data(),arg.data()+arg.size(),cursor);
    if(e!=std::errc{} || p!=arg.data()+arg.size() || cursor>room.sequence)return "ERR range\n";
    if(latency=="-1")client.ping=-1;
    else {auto [q,ec]=std::from_chars(latency.data(),latency.data()+latency.size(),ping);if(ec!=std::errc{} || q!=latency.data()+latency.size() || ping>60000)return "ERR arguments\n";client.ping=client.fd==invalid_socket?0:static_cast<int>(ping);}
    bool reset=!room.messages.empty() && cursor<room.messages.front().sequence-1;
    std::string players,messages;unsigned pc=0,mc=0;
    for(const auto& c:clients)if(visible_player(c)) {++pc;players+=" "+std::to_string(c.id)+" "+voxgie::social_hex(c.nickname)+" "+std::to_string(c.ping);}
    for(const auto& m:room.messages)if(m.sequence>cursor) {++mc;messages+=" "+std::to_string(m.sequence)+" "+std::to_string(m.id)+" "+voxgie::social_hex(m.nickname)+" "+voxgie::social_hex(m.text);}
    return "OK "+std::to_string(room.sequence)+" "+(reset?"1":"0")+" "+std::to_string(pc)+players+" "+std::to_string(mc)+messages+"\n";
}
std::string entity_request(voxgie::Scene& scene,const std::string& line,bool enabled,bool angular=false,bool rigid6d=false,const Client* viewer=nullptr) {
    std::array<std::string_view, 8> t{};
    const std::size_t tc = srv_split_tokens(line, t);
    if(tc==0 || !t[0].starts_with("ENTITY_"))return {};
    if(!enabled)return "ERR protocol\n";
    auto parse=[](std::string_view s,auto& n) {auto [end,ec]=std::from_chars(s.data(),s.data()+s.size(),n);return ec==std::errc{} && end==s.data()+s.size();};
    if(t[0]=="ENTITY_LIST") {
        if(tc!=1)return "ERR arguments\n";
        if(scene.bodies().empty()) return "OK 0\n";
        const bool use_aoi = rigid6d && viewer && viewer->joined &&
                             viewer->last_state_tp != std::chrono::steady_clock::time_point{} &&
                             scene.bodies().size() > 32;
        constexpr double kAoiRadiusSq = 3072.0 * 3072.0; // 307.2 m = 192 chunks horizontal AOI for sleeping bodies
        struct CachedEntityList {
            const voxgie::Scene* scene_ptr = nullptr;
            std::uint64_t epoch = 0;
            bool phys = false;
            std::string payload;
        };
        const int slot_idx = rigid6d ? 2 : (angular ? 1 : 0);
        thread_local std::array<CachedEntityList, 3> list_cache{};
        auto& ce = list_cache[static_cast<std::size_t>(slot_idx)];
        if(!use_aoi && ce.scene_ptr == &scene && ce.epoch == scene.entity_list_epoch() && ce.phys == scene.physics_enabled() && !ce.payload.empty()) {
            return ce.payload;
        }
        if(rigid6d) {
            std::string body_tokens;
            body_tokens.reserve(scene.bodies().size() * 144);
            std::size_t emitted = 0;
            for(const auto& b:scene.bodies()) {
                if(use_aoi && b.rigid6d && b.rigid6d->sleeping) {
                    const double dx = b.rigid6d->com_pos.x - viewer->x;
                    const double dz = b.rigid6d->com_pos.z - viewer->z;
                    if(dx * dx + dz * dz > kAoiRadiusSq) continue;
                }
                auto g=scene.entity_geometry(b.id);if(!g)return "ERR entity\n";
                voxgie::RigidState6D st{};
                if(b.rigid6d) {
                    st=*b.rigid6d;
                } else {
                    const auto mp=voxgie::MassProps6D::compute(b.body.cells());
                    const auto orig=b.body.origin();
                    st.local_com=mp.local_com;
                    if(b.rotation) {
                        const auto piv=b.rotation->pivot();
                        const double ang=b.rotation->angle();
                        const voxgie::Vec3d pl{double(piv.pivot.x),double(piv.pivot.y),double(piv.pivot.z)};
                        st.orient=(piv.axis==0)?voxgie::Quatd::from_axis_angle({0,0,1},ang):voxgie::Quatd::from_axis_angle({1,0,0},-ang);
                        const voxgie::Vec3d rel=st.orient.rotate(mp.local_com-pl);
                        st.com_pos={double(orig.x)+pl.x+rel.x,double(orig.y)+pl.y+rel.y,double(orig.z)+pl.z+rel.z};
                    } else {
                        st.com_pos=voxgie::Vec3d{double(orig.x),double(orig.y)+b.body.offset_y(),double(orig.z)}+mp.local_com;
                        st.lin_vel={0.0,scene.physics_enabled()?b.body.velocity_y():0.0,0.0};
                    }
                }
                if(!scene.physics_enabled()) {st.lin_vel={};st.ang_vel={};}
                body_tokens.push_back(' '); srv_append_int(body_tokens, b.id);
                body_tokens.push_back(' '); srv_append_int(body_tokens, g->revision);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.com_pos.x, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.com_pos.y, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.com_pos.z, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.local_com.x, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.local_com.y, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.local_com.z, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.orient.w, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.orient.x, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.orient.y, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.orient.z, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.lin_vel.x, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.lin_vel.y, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.lin_vel.z, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.ang_vel.x, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.ang_vel.y, 12);
                body_tokens.push_back(' '); srv_append_double(body_tokens, st.ang_vel.z, 12);
                body_tokens.push_back(' '); srv_append_int(body_tokens, g->cells.size());
                ++emitted;
            }
            std::string out;
            out.reserve(16 + body_tokens.size());
            out.append("OK ");
            srv_append_int(out, emitted);
            out.append(body_tokens);
            out.push_back('\n');
            if(!use_aoi || emitted == scene.bodies().size()) {
                ce = {&scene, scene.entity_list_epoch(), scene.physics_enabled(), out};
            }
            return out;
        }
        std::string out;
        out.reserve(16 + scene.bodies().size() * 112);
        out.append("OK ");
        srv_append_int(out, scene.bodies().size());
        for(const auto& b:scene.bodies()) {
            auto g=scene.entity_geometry(b.id);if(!g)return "ERR entity\n";
            auto p=b.body.origin();
            out.push_back(' '); srv_append_int(out, b.id);
            out.push_back(' '); srv_append_int(out, g->revision);
            out.push_back(' '); srv_append_int(out, p.x);
            out.push_back(' '); srv_append_int(out, p.y);
            out.push_back(' '); srv_append_int(out, p.z);
            out.push_back(' '); srv_append_double(out, b.body.offset_y(), 17);
            out.push_back(' '); srv_append_double(out, scene.physics_enabled()?b.body.velocity_y():0.0, 17);
            out.push_back(' '); srv_append_int(out, g->cells.size());
            if(angular) {
                if(b.rotation) {
                    auto r=b.rotation->pivot();
                    out.push_back(' '); srv_append_int(out, r.axis);
                    out.push_back(' '); srv_append_int(out, r.sign);
                    out.push_back(' '); srv_append_int(out, r.pivot.x);
                    out.push_back(' '); srv_append_int(out, r.pivot.y);
                    out.push_back(' '); srv_append_int(out, r.pivot.z);
                    out.push_back(' '); srv_append_double(out, b.rotation->angle(), 17);
                } else {
                    out.append(" -1 0 0 0 0 0");
                }
            }
        }
        out.push_back('\n');
        ce = {&scene, scene.entity_list_epoch(), scene.physics_enabled(), out};
        return out;
    }
    if(t[0]=="ENTITY_PAGE") {
        std::uint64_t id=0,revision=0,start=0,limit=0;
        if(tc!=5 || !parse(t[1],id) || !parse(t[2],revision) || !parse(t[3],start) || !parse(t[4],limit))return "ERR arguments\n";
        auto g=scene.entity_geometry(id);if(!g)return "ERR entity\n";
        if(g->revision!=revision)return "ERR stale\n";
        const std::uint64_t max_lim=rigid6d?std::uint64_t(2048):std::uint64_t(128);
        if(start>g->cells.size() || limit==0 || limit>max_lim)return "ERR range\n";
        auto target_count=std::min<std::uint64_t>(limit,g->cells.size()-start);
        if(rigid6d && target_count>0) {
            std::string payload;
            payload.reserve(static_cast<std::size_t>(target_count)*16u);
            std::string item;
            item.reserve(64);
            std::uint64_t emitted=0;
            for(std::uint64_t i=start;i<start+target_count;++i) {
                const auto& c=g->cells[static_cast<std::size_t>(i)];
                item.clear();
                item.push_back(' '); srv_append_int(item, c.position.x);
                item.push_back(' '); srv_append_int(item, c.position.y);
                item.push_back(' '); srv_append_int(item, c.position.z);
                item.push_back(' '); srv_append_int(item, unsigned(c.material));
                if(emitted>0 && payload.size()+item.size()>54000u)break;
                payload.append(item);
                ++emitted;
            }
            std::string header;
            header.reserve(64 + payload.size());
            header.append("OK "); srv_append_int(header, id);
            header.push_back(' '); srv_append_int(header, revision);
            header.push_back(' '); srv_append_int(header, start);
            header.push_back(' '); srv_append_int(header, emitted);
            header.push_back(' '); srv_append_int(header, g->cells.size());
            header.append(payload);
            header.push_back('\n');
            return header;
        }
        std::string out;
        out.reserve(64 + static_cast<std::size_t>(target_count) * 16u);
        out.append("OK "); srv_append_int(out, id);
        out.push_back(' '); srv_append_int(out, revision);
        out.push_back(' '); srv_append_int(out, start);
        out.push_back(' '); srv_append_int(out, target_count);
        out.push_back(' '); srv_append_int(out, g->cells.size());
        for(std::uint64_t i=start;i<start+target_count;++i) {
            const auto& c=g->cells[static_cast<std::size_t>(i)];
            out.push_back(' '); srv_append_int(out, c.position.x);
            out.push_back(' '); srv_append_int(out, c.position.y);
            out.push_back(' '); srv_append_int(out, c.position.z);
            out.push_back(' '); srv_append_int(out, unsigned(c.material));
        }
        out.push_back('\n');
        return out;
    }
    if(t[0]=="ENTITY_BREAK") {
        std::uint64_t id=0,revision=0;std::int64_t x=0,y=0,z=0,radius=0;
        if(tc!=7 || !parse(t[1],id) || !parse(t[2],revision) || !parse(t[3],x) || !parse(t[4],y) || !parse(t[5],z) || !parse(t[6],radius))return "ERR arguments\n";
        if(radius<0 || radius>voxgie::max_brush_radius)return "ERR radius\n";
        return scene.break_entity(id,revision,{x,y,z},static_cast<int>(radius));
    }
    return "ERR command\n";
}
bool viewer_allowed(std::string_view command) {
    static const std::array<std::string_view,23> allowed={"HELLO","WORLD_INFO","GAME_MODE","VITALS_GET","VITALS_SET","JOIN","STATE","STATE_ENTITY","SOCIAL_NICK","SOCIAL_NICK_AUTO","SOCIAL_CHAT","SOCIAL_POLL","REVISION","CHANGES","GET","WATER","CHUNK","CHUNK_IF","CHUNK_PACK","CHUNK_ENTITY","CHUNK_SKY_ENTITY","ENTITY_LIST","ENTITY_PAGE"};
    if(command=="SKY" || command=="SKY2" || command=="STATS")return true;
    return std::find(allowed.begin(),allowed.end(),command)!=allowed.end();
}
double request_cost(const std::string& line) {
    std::array<std::string_view, 8> t{};
    if (srv_split_tokens(line, t) == 0) return 1;
    const std::string_view cmd = t[0];
    if(cmd=="SKY" || cmd=="SKY2" || cmd=="CHUNK_SKY_ENTITY")return 8;
    if(cmd=="ENTITY_PAGE" || cmd=="CHUNK_ENTITY" || cmd=="JOIN")return 2;
    return 1;
}
constexpr std::size_t max_clients = 32, max_line = 256, max_output = 4194304;
}
int voxgie::run_server(unsigned port, const std::filesystem::path& world_path,
                       const std::function<bool()>& should_run, std::promise<ServerStart>* ready, LanControl* lan, std::shared_ptr<LocalTransport> local, bool enable_log, std::shared_ptr<SecureConfig> secure, bool enable_physics, ServerPolicy policy) {
    const bool physics_enabled = enable_physics;
    const bool survival_world = read_world_game_mode(world_path)==WorldGameMode::survival_alpha;
    voxgie::SessionLog log("server",enable_log);
    if(enable_log && !log.active()) std::cerr << "Warning: cannot open server session log" << std::endl;
    log.write("session_start",{{"role","server"},{"privacy","contains IPs and player activity"}});
    struct CloseLocal { std::shared_ptr<LocalTransport> p; ~CloseLocal() { if(p) p->close(); } } close_local{local};
    auto fail = [&](const std::string& message) {
        std::cerr << message << std::endl;
        log.write("error",{{"message",message}});
        if (ready) { ready->set_value({0,message}); ready=nullptr; }
        return 1;
    };
    voxgie::World world;
    std::unique_ptr<voxgie::Storage> storage;
    std::unique_ptr<voxgie::Scene> scene;
    try {
        storage = std::make_unique<voxgie::Storage>(world_path);
        storage->load(world);
        scene=std::make_unique<voxgie::Scene>(world,*storage,physics_enabled);
    } catch (const std::exception& e) { return fail(std::string("World load failed: ")+e.what()); }
    NicknameRegistry nickname_registry(world_path);
    bool nickname_registry_loaded=false;
    if(policy.require_approval && !lan) return fail("Approval requires a server control queue");
    if(policy.nickname_ownership && (!secure || !(nickname_registry_loaded=nickname_registry.load())))
        return fail("Nickname ownership requires authenticated TLS and a readable nickname registry");
    NetRuntime net; if (!net.ok) return fail("Socket initialization failed");
    Socket listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener == invalid_socket) return fail("Socket creation failed");
#ifdef _WIN32
    // Unlike SO_REUSEADDR on Windows, exclusive binding prevents another
    // local process from attaching to the authenticated listener's port.
    int exclusive=1;
    if(setsockopt(listener,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&exclusive),sizeof(exclusive))!=0) {net_close(listener);return fail("Cannot secure listener binding");}
#else
    int yes=1;setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,reinterpret_cast<const char*>(&yes),sizeof(yes));
#endif
    sockaddr_in addr{}; addr.sin_family = AF_INET; addr.sin_port = htons(static_cast<uint16_t>(port));
    addr.sin_addr.s_addr = htonl(secure?INADDR_ANY:INADDR_LOOPBACK); // Internet exposure only in explicit authenticated mode.
    if (bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 || listen(listener, 32) < 0 || !net_nonblocking(listener)) {
        net_close(listener); return fail("Server bind/listen failed");
    }
    NetSockLen addrlen=sizeof(addr);
    if (getsockname(listener,reinterpret_cast<sockaddr*>(&addr),&addrlen)!=0) { net_close(listener); return fail("Server address query failed"); }
    port=ntohs(addr.sin_port);
    std::cout << "VoxGie server on " << (secure?"0.0.0.0":"127.0.0.1") << ":" << port << " world: " << storage->path() << std::endl;
    if (local) local->set_batch_supported(true);
    if (ready) { ready->set_value({port,{}}); ready=nullptr; }
    std::vector<Client> clients;
    if(local) {clients.push_back({invalid_socket, {}, {}, true, false});clients.back().peer="local";log.write("connect",{{"peer","local"}});}
    std::uint64_t next_id=0;
    SocialRoom social;
    PlayerPositionStore player_positions(world_path);
    auto player_key=[&](const Client& c) -> std::string {
        if (c.peer == "local" && c.fd == invalid_socket) return "local-host";
        if (c.nickname_profiles) return c.profile_ready ? c.profile_key : std::string{};
        if (!c.auth_identity.empty()) return "authenticated:" + social_nickname_key(c.auth_identity);
        return {}; // Unauthenticated LAN/group-PSK clients cannot claim someone else's profile.
    };
    auto save_player=[&](Client& c) {
        if (!c.joined || !c.position_dirty) return;
        const std::string key=player_key(c);
        if (key.empty()) return;
        if (player_positions.save(key, {c.x,c.y,c.z})) {
            c.position_dirty=false;
            c.position_saved_at=std::chrono::steady_clock::now();
        } else {
            std::cerr << "Player position save failed for " << c.peer << std::endl;
            c.position_saved_at=std::chrono::steady_clock::now();
        }
    };
    RateBucket global_edit_budget{120,120},global_request_budget{4096,4096};
    std::size_t next_client_start=0;
    int result=0;
    using SimClock=std::chrono::steady_clock;
    auto last_tick_tp=SimClock::now();
    auto next_tick=last_tick_tp+std::chrono::milliseconds(20),last_checkpoint=last_tick_tp;
    auto sync_rigid6d_state=[&]() {
        bool any_v12=false,any_non_v12=false;
        std::vector<voxgie::PlayerActor6D> actors;
        for(const auto& cl:clients) {
            if(!cl.alive || cl.read_closed)continue;
            if(cl.rigid6d_mode)any_v12=true;
            else if(cl.protocol_chosen)any_non_v12=true;
            if(visible_player(cl))actors.push_back({{cl.x,cl.y,cl.z},{cl.vx,cl.vy,cl.vz},3.0,18.0});
        }
        const bool use_6d=(!any_non_v12 && any_v12) || scene->has_rigid6d();
        storage->set_fast_io(physics_enabled && use_6d);
        scene->set_rigid6d_mode(physics_enabled && use_6d);
        scene->set_player_actors(std::move(actors));
    };
    auto dispatch_raw=[&](Client& c) -> std::string {
        // Legacy clients cannot represent a non-lattice or 6-DOF pose.
        // Refuse them before they can see or edit a false overlay.
        if((scene->has_rigid6d() && !c.rigid6d_mode && c.input!="HELLO 12") ||
           (scene->has_rotation() && !c.angular_mode && c.input!="HELLO 10" && c.input!="HELLO 11" && c.input!="HELLO 12") ||
           (scene->has_rotation_over(4096) && !c.large_angular && c.input!="HELLO 11" && c.input!="HELLO 12")) {
            c.read_closed=true;return std::string("ERR protocol\n");
        }
        if(c.approval_id) {
            int decision=lan->approvals.decision(c.approval_id);
            if(decision==0) return "ERR approval_pending\n";
            lan->approvals.remove(c.approval_id);c.approval_id=0;
            if(decision<0) {c.read_closed=true;return "ERR approval_denied\n";}
        }
        if(c.nickname_profiles && c.fd!=invalid_socket) {
            std::array<std::string_view,12> tokens{};
            const auto count=srv_split_tokens(c.input,tokens);
            const auto cmd=count?tokens[0]:std::string_view{};
            if(c.nickname_policy && c.auth_identity.empty()) return "ERR authenticated_identity_required\n";
            if(cmd=="SOCIAL_NICK" || cmd=="SOCIAL_NICK_AUTO") {
                if(!c.joined) return "ERR join\n";
                std::string name;
                if(cmd=="SOCIAL_NICK_AUTO") {
                    if(count!=1) return "ERR nickname\n";
                    if(c.auth_identity.empty()) return "ERR nickname_required\n";
                    name=c.auth_identity;
                } else if(count!=2 || !social_unhex(tokens[1],name,social_nick_bytes) || !valid_nickname(name)) return "ERR nickname\n";
                if(c.profile_ready) return social_nickname_key(c.nickname)==social_nickname_key(name) ? "OK\n" : "ERR nickname_session\n";
                for(const auto& other:clients)
                    if(&other!=&c && other.joined && other.alive && !other.read_closed &&
                       (other.profile_ready || other.fd==invalid_socket) &&
                       social_nickname_key(other.nickname)==social_nickname_key(name)) return "ERR nickname_taken\n";
                if(c.nickname_policy) {
                    auto error=nickname_registry.admit(c.auth_identity,name,c.allow_nickname_changes,c.allow_other_nicknames);
                    if(!error.empty()) return "ERR "+error+"\n";
                }
                c.nickname=std::move(name);
                c.profile_key="nickname:"+social_nickname_key(c.nickname);
                Point saved{};
                bool have_saved=player_positions.load(c.profile_key,saved);
                // Migrate an older identity-keyed profile only to its matching
                // nickname, never to a newly chosen or borrowed name.
                if(!have_saved && social_nickname_key(c.auth_identity)==social_nickname_key(c.nickname)) {
                    std::error_code ec;
                    const bool exists=player_positions.exists(c.profile_key,ec);
                    if(!ec && !exists && player_positions.load("authenticated:"+social_nickname_key(c.auth_identity),saved)) {
                        if(!player_positions.save(c.profile_key,saved)) return "ERR position_store\n";
                        have_saved=true;
                    }
                }
                if(have_saved) {c.x=saved.x;c.y=saved.y;c.z=saved.z;}
                c.profile_ready=true;
                std::ostringstream reply;
                reply<<std::setprecision(17)<<"OK "<<c.id<<' '<<c.x<<' '<<c.y<<' '<<c.z<<'\n';
                return reply.str();
            }
            if(!c.profile_ready && cmd!="HELLO" && cmd!="WORLD_INFO" && cmd!="GAME_MODE" && cmd!="JOIN") return "ERR nickname_required\n";
        }
        std::array<std::string_view,12> mode_tokens{};
        const auto mode_count=srv_split_tokens(c.input,mode_tokens);
        const auto mode_cmd=mode_count?mode_tokens[0]:std::string_view{};
        if(mode_cmd=="GAME_MODE") return mode_count==1 ? (survival_world?"OK 1\n":"OK 0\n") : "ERR arguments\n";
        if(survival_world && (mode_cmd=="SET" || mode_cmd=="PLACE" || mode_cmd=="BREAK" || mode_cmd=="ENTITY_BREAK")) return "ERR survival\n";
        if(mode_cmd=="VITALS_GET" || mode_cmd=="VITALS_SET") {
            if(!survival_world) return "ERR mode\n";
            if(!c.joined) return "ERR join\n";
            const auto key=player_key(c);
            const auto path=world_path/"players"/(social_hex(key)+".vitals");
            if(mode_cmd=="VITALS_GET") {
                if(mode_count!=1) return "ERR arguments\n";
                if(!c.vitals_loaded) {
                    std::error_code ec;
                    const bool exists=!key.empty() && std::filesystem::exists(path,ec);
                    if(ec) return "ERR vitals_store\n";
                    if(exists && !load_survival_state(path,c.vitals)) return "ERR vitals_store\n";
                    if(!exists && key=="local-host") (void)load_survival_state(world_path/"survival.cfg",c.vitals);
                    c.vitals_loaded=true;
                }
                std::ostringstream out;out<<std::setprecision(17)<<"OK "<<c.vitals.stats.hp<<' '<<c.vitals.stats.stamina<<' '<<c.vitals.stats.oxygen<<' '<<(c.vitals.stats.dead?1:0)<<'\n';
                return out.str();
            }
            if(!c.vitals_loaded || mode_count!=5) return "ERR arguments\n";
            std::istringstream input(c.input);std::string cmd,extra;double hp=0,stamina=0,oxygen=0;int dead=0;
            if(!(input>>cmd>>hp>>stamina>>oxygen>>dead) || (input>>extra) || !std::isfinite(hp) || !std::isfinite(stamina) || !std::isfinite(oxygen) ||
               hp<0 || hp>100 || stamina<0 || stamina>100 || oxygen<0 || oxygen>100 || (dead!=0 && dead!=1) || (dead==0 && hp==0)) return "ERR vitals\n";
            SurvivalState next=c.vitals;next.stats.hp=hp;next.stats.stamina=stamina;next.stats.oxygen=oxygen;next.stats.dead=dead!=0;
            if(!key.empty() && !save_survival_state(path,next,{},0,0,false)) return "ERR vitals_store\n";
            c.vitals=next;return "OK\n";
        }
        auto response=player_request(c, clients, c.input, next_id, world, scene.get());
        if (c.input == "JOIN" && c.joined && response.starts_with("OK ")) {
            Point saved{};
            const std::string key=player_key(c);
            if (!key.empty() && player_positions.load(key, saved)) {
                c.x=saved.x; c.y=saved.y; c.z=saved.z;
                std::ostringstream reply;
                reply << std::setprecision(17) << "OK " << c.id << ' ' << c.x << ' ' << c.y << ' ' << c.z << '\n';
                response=reply.str();
            }
            c.position_saved_at=std::chrono::steady_clock::now();
        }
        if(response.empty()) {
            std::istringstream hello(c.input);std::string cmd,version,extra;
            if((hello>>cmd>>version) && cmd=="HELLO" && (version=="9" || version=="10" || version=="11" || version=="12") && !(hello>>extra)) {
                if((version!="12" && scene->has_rigid6d()) ||
                   (version=="9" && scene->has_rotation()) ||
                   (version!="11" && version!="12" && scene->has_rotation_over(4096))) {
                    response="ERR protocol\n";
                } else {
                    if(version=="12" && !scene->has_rigid6d()) {
                        bool legacy_peer=false;
                        for(const auto& other:clients) {
                            if(&other!=&c && other.alive && !other.read_closed && other.protocol_chosen && !other.rigid6d_mode) {
                                legacy_peer=true;break;
                            }
                        }
                        if(legacy_peer)version="11";
                    }
                    c.entity_mode=true;
                    c.angular_mode=(version!="9");
                    c.large_angular=(version=="11" || version=="12");
                    c.rigid6d_mode=(version=="12");
                    c.protocol_chosen=true;
                    sync_rigid6d_state();
                    response="OK VOXGIE "+version+"\n";
                }
            } else if(c.rigid6d_mode && c.input=="HELLO") response="OK VOXGIE 12\n";
            else if(c.angular_mode && c.input=="HELLO") response=c.large_angular?"OK VOXGIE 11\n":"OK VOXGIE 10\n";
        }
        c.protocol_chosen=true;
        if(response.empty())response=social_request(c,clients,social,c.input);
        if(response.empty()) {
            if(c.input.starts_with("ENTITY_BREAK"))sync_rigid6d_state();
            response=entity_request(*scene,c.input,c.entity_mode,c.angular_mode,c.rigid6d_mode,&c);
        }
        std::array<std::string_view, 8> dtoks{};
        const std::size_t dtc = response.empty() ? srv_split_tokens(c.input, dtoks) : 0u;
        const std::string_view dcmd = dtc > 0 ? dtoks[0] : std::string_view{};
        if(response.empty() && !dcmd.empty()) {
            auto rest_after_cmd = [&]() -> std::string_view {
                const std::size_t off = static_cast<std::size_t>((dcmd.data() - c.input.data()) + dcmd.size());
                return std::string_view(c.input).substr(off);
            };
            if(dcmd=="STATE_ENTITY") {
                if(!c.entity_mode)response="ERR protocol\n";
                else {
                    std::string state_cmd;
                    const auto rest=rest_after_cmd();
                    state_cmd.reserve(5+rest.size());
                    state_cmd.append("STATE");
                    state_cmd.append(rest);
                    auto state=player_request(c,clients,state_cmd,next_id,world,scene.get());
                    if(state.starts_with("ERR "))response=state;
                    else if(state.empty() || state.back()!='\n')response="ERR internal\n";
                    else {
                        auto entities=entity_request(*scene,"ENTITY_LIST",true,c.angular_mode,c.rigid6d_mode,&c);
                        if(entities.starts_with("ERR "))response=entities;
                        else if(entities.empty() || entities.back()!='\n')response="ERR internal\n";
                        else {
                            state.pop_back();entities.pop_back();
                            response.reserve(state.size()+entities.size()+6);
                            response.append("P ");response.append(state);response.append(" | ");response.append(entities);response.push_back('\n');
                            if(response.size()>max_output)response="ERR capacity\n";
                        }
                    }
                }
            } else if(dcmd=="CHUNK_SKY_ENTITY") {
                if(!c.entity_mode)response="ERR protocol\n";
                else if(dtc!=5)response="ERR arguments\n";
                else {
                    std::string cp_cmd;
                    cp_cmd.reserve(16+dtoks[1].size()+dtoks[2].size()+dtoks[3].size()+dtoks[4].size());
                    cp_cmd.append("CHUNK_PACK ");cp_cmd.append(dtoks[1]);cp_cmd.push_back(' ');
                    cp_cmd.append(dtoks[2]);cp_cmd.push_back(' ');cp_cmd.append(dtoks[3]);cp_cmd.push_back(' ');cp_cmd.append(dtoks[4]);
                    auto chunk=voxgie::handle_request(world,cp_cmd,storage.get(),false);
                    if(chunk.starts_with("ERR "))response=std::move(chunk);
                    else {
                        std::string sky_cmd;
                        sky_cmd.reserve(8+dtoks[1].size()+dtoks[3].size());
                        sky_cmd.append("SKY2 ");sky_cmd.append(dtoks[1]);sky_cmd.push_back(' ');sky_cmd.append(dtoks[3]);
                        auto sky=voxgie::handle_request(world,sky_cmd,storage.get(),false);
                        if(sky.starts_with("ERR ")) {response=std::move(sky);return response;}
                        auto entities=entity_request(*scene,"ENTITY_LIST",true,c.angular_mode,c.rigid6d_mode,&c);
                        if(chunk.empty() || sky.empty() || entities.empty() || chunk.back()!='\n' || sky.back()!='\n' || entities.back()!='\n')response="ERR internal\n";
                        else {
                            chunk.pop_back();sky.pop_back();entities.pop_back();
                            response.reserve(chunk.size()+sky.size()+entities.size()+10);
                            response.append("B ");response.append(chunk);response.append(" | ");response.append(sky);response.append(" | ");response.append(entities);response.push_back('\n');
                            if(response.size()>max_output)response="ERR capacity\n";
                        }
                    }
                }
            } else if(dcmd=="CHUNK_ENTITY") {
                if(!c.entity_mode)response="ERR protocol\n";
                else {
                    const auto rest=rest_after_cmd();
                    std::string cp_cmd;
                    cp_cmd.reserve(10+rest.size());
                    cp_cmd.append("CHUNK_PACK");cp_cmd.append(rest);
                    auto chunk=voxgie::handle_request(world,cp_cmd,storage.get(),false);
                    auto entities=entity_request(*scene,"ENTITY_LIST",true,c.angular_mode,c.rigid6d_mode,&c);
                    if(chunk.empty() || entities.empty() || chunk.back()!='\n' || entities.back()!='\n')response="ERR internal\n";
                    else {
                        chunk.pop_back();entities.pop_back();
                        response.reserve(chunk.size()+entities.size()+6);
                        response.append("C ");response.append(chunk);response.append(" | ");response.append(entities);response.push_back('\n');
                    }
                }
            } else if(dcmd=="BREAK" && dtc==5) {
                auto parse_sv=[](std::string_view s,std::int64_t& value){auto [end,ec]=std::from_chars(s.data(),s.data()+s.size(),value);return ec==std::errc{} && end==s.data()+s.size();};
                std::int64_t x=0,y=0,z=0,r=0;
                if(parse_sv(dtoks[1],x) && parse_sv(dtoks[2],y) && parse_sv(dtoks[3],z) && parse_sv(dtoks[4],r)) {
                    if(r<0 || r>voxgie::max_brush_radius)response="ERR radius\n";
                    else {
                        sync_rigid6d_state();
                        response=scene->break_blocks({x,y,z},static_cast<int>(r),!c.entity_mode);
                    }
                }
            }
        }
        // Terrain writes must not be committed against an older
        // body snapshot (e.g. placing into its previous position).
        bool is_place=false;
        voxgie::Vec3 place_pos{};
        int place_radius=0;
        std::vector<voxgie::PlayerBlockBox> place_player_boxes;
        if(response.empty() && (dcmd=="SET" || dcmd=="PLACE")) {
            std::string error;if(!scene->checkpoint(error))response="ERR storage\n";
            if(dcmd=="PLACE" && (dtc==5 || dtc==6)) {
                auto p_i64=[](std::string_view s, std::int64_t& n){
                    auto [ep,ec]=std::from_chars(s.data(),s.data()+s.size(),n);
                    return ec==std::errc{} && ep==s.data()+s.size();
                };
                std::int64_t px=0,py=0,pz=0,pm=0,pr=0;
                if(p_i64(dtoks[1],px) && p_i64(dtoks[2],py) && p_i64(dtoks[3],pz) && p_i64(dtoks[4],pm) &&
                   (dtc==5 || p_i64(dtoks[5],pr))) {
                    is_place=true;
                    place_pos={px,py,pz};
                    place_radius=static_cast<int>(std::clamp<std::int64_t>(pr,0,voxgie::max_brush_radius));
                    if(place_radius > 0 && pm != voxgie::water) {
                        for(const auto& cl:clients) {
                            if(visible_player(cl)) {
                                place_player_boxes.push_back(voxgie::make_player_block_box(cl.x, cl.y, cl.z));
                            }
                        }
                    }
                }
            }
        }
        if(response.empty()) {
            response=voxgie::handle_request(world, c.input, storage.get(), !c.entity_mode,
                                            place_player_boxes.empty() ? nullptr : &place_player_boxes);
            if(is_place && response.starts_with("OK")) {
                sync_rigid6d_state();
                scene->notify_region_placed(place_pos, place_radius);
            }
        }
        return response;
    };
    auto dispatch=[&](Client& c) {
        std::string response;
        if(c.tls) {
            std::array<std::string_view, 2> ctoks{};
            const std::size_t ctc = srv_split_tokens(c.input, ctoks);
            const std::string_view command = ctc > 0 ? ctoks[0] : std::string_view{};
            if(!c.can_edit && !viewer_allowed(command))response="ERR forbidden\n";
            else if(command=="SET" || command=="PLACE" || command=="BREAK" || command=="ENTITY_BREAK") {
                auto now=std::chrono::steady_clock::now();
                if(!c.edit_budget.ready(now) || !global_edit_budget.ready(now))response="ERR rate\n";
                else {c.edit_budget.take();global_edit_budget.take();}
            }
        }
        if(response.empty())response=dispatch_raw(c);
        log.request("server",c.peer,c.input,response);
        return response;
    };
    // Capture the local client's chunk, sky and entity list on the server
    // thread in one step, without exposing mutable World to another thread.
    auto local_chunk=[&](Client& c,const LocalChunkRequest& request) {
        LocalChunkReply reply;
        if((scene->has_rigid6d() && !c.rigid6d_mode) || (scene->has_rotation() && !c.angular_mode) || (scene->has_rotation_over(4096) && !c.large_angular)) {
            c.read_closed=true;reply.error="ERR protocol";
        } else if(!c.entity_mode)reply.error="ERR protocol";
        else if(!valid_chunk_position(request.coord))reply.error="ERR range";
        else if(request.known < -1)reply.error="ERR arguments";
        else {
            auto revision=world.terrain_revision(request.coord);
            if(revision>static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))reply.error="ERR range";
            else {
                reply.revision=static_cast<std::int64_t>(revision);
                reply.entities=entity_request(*scene,"ENTITY_LIST",true,c.angular_mode,c.rigid6d_mode,&c);
                if(reply.entities.empty() || reply.entities.back()!='\n')reply.error="ERR internal";
                else if(reply.entities.starts_with("ERR ")) {reply.entities.pop_back();reply.error=std::move(reply.entities);}
                else {
                    reply.entities.pop_back();
                    if(request.sky) {
                        auto sky=world.sky_layers(request.coord.x,request.coord.z);
                        if(sky)reply.sky=std::make_shared<const SkyOccluders>(std::move(*sky));
                        else reply.error="ERR range";
                    }
                    reply.same=request.known>=0 && request.known==reply.revision;
                    if(reply.error.empty() && !reply.same) {
                        if(auto uniform=world.known_uniform_chunk(request.coord,false))reply.uniform=*uniform;
                        else {
                            auto blocks=world.chunk(request.coord);
                            if(world.has_chunk(request.coord))for(auto& voxel:blocks)voxel=material_of(voxel);
                            if(std::all_of(blocks.begin()+1,blocks.end(),[&](Voxel v){return v==blocks[0];}))reply.uniform=blocks[0];
                            else {
                                auto chunk=std::make_shared<CachedChunk>();chunk->blocks=std::move(blocks);
                                chunk->empty=false;chunk->index_lamps();reply.chunk=std::move(chunk);
                            }
                        }
                    }
                }
            }
        }
        if(log.active())log.local_chunk_snapshot("server",request.coord.x,request.coord.y,request.coord.z,request.known,reply.revision,reply.error.empty()?(reply.same?"same":"ok"):reply.error,request.sky);
        return reply;
    };
    std::unique_ptr<BatchGenPool> batch_gen_pool;
    if(local) {
        const int hw=static_cast<int>(std::thread::hardware_concurrency());
        batch_gen_pool=std::make_unique<BatchGenPool>(std::clamp(hw>1?hw-1:4,4,12));
    }
    auto local_chunk_batch=[&](Client& c,const LocalChunkBatchRequest& batch) {
        LocalChunkBatchReply out;
        if((scene->has_rigid6d() && !c.rigid6d_mode) || (scene->has_rotation() && !c.angular_mode) || (scene->has_rotation_over(4096) && !c.large_angular)) {
            c.read_closed=true;out.error="ERR protocol";return out;
        }
        if(!c.entity_mode) {out.error="ERR protocol";return out;}
        if(batch.items.empty() || batch.items.size()>256) {out.error="ERR arguments";return out;}
        out.entities=entity_request(*scene,"ENTITY_LIST",true,c.angular_mode,c.rigid6d_mode,&c);
        if(out.entities.empty() || out.entities.back()!='\n') {out.error="ERR internal";return out;}
        if(out.entities.starts_with("ERR ")) {out.entities.pop_back();out.error=std::move(out.entities);return out;}
        out.entities.pop_back();

        out.items.resize(batch.items.size());
        std::unordered_map<Vec3,std::shared_ptr<const SkyOccluders>,Vec3Hash> batch_sky;
        batch_sky.reserve(batch.items.size());
        std::unordered_map<Vec3,std::size_t,Vec3Hash> pending_sky_idx;
        pending_sky_idx.reserve(batch.items.size());
        std::vector<BatchGenPool::SkyJob> sky_jobs;
        sky_jobs.reserve(batch.items.size());
        std::vector<std::size_t> proc_indices;
        proc_indices.reserve(batch.items.size());

        for(std::size_t i=0;i<batch.items.size();++i) {
            const auto& req=batch.items[i];
            auto& rep=out.items[i];
            if(!valid_chunk_position(req.coord)) {rep.error="ERR range";}
            else if(req.known < -1) {rep.error="ERR arguments";}
            else {
                auto revision=world.terrain_revision(req.coord);
                if(revision>static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()))rep.error="ERR range";
                else {
                    rep.revision=static_cast<std::int64_t>(revision);
                    if(req.sky) {
                        const Vec3 skey{req.coord.x,0,req.coord.z};
                        if(auto sit=batch_sky.find(skey); sit!=batch_sky.end()) {
                            rep.sky=sit->second;
                        } else if(auto cached_sky=world.cached_sky_layers(req.coord.x,req.coord.z)) {
                            rep.sky=std::make_shared<const SkyOccluders>(std::move(*cached_sky));
                            batch_sky.emplace(skey,rep.sky);
                        } else if(!batch_gen_pool || world.has_sky_column_overrides(req.coord.x,req.coord.z)) {
                            if(auto sky=world.sky_layers(req.coord.x,req.coord.z)) {
                                rep.sky=std::make_shared<const SkyOccluders>(std::move(*sky));
                                batch_sky.emplace(skey,rep.sky);
                            } else {
                                rep.error="ERR range";
                            }
                        } else if(!valid_chunk_position(skey)) {
                            rep.error="ERR range";
                        } else if(auto pit=pending_sky_idx.find(skey); pit!=pending_sky_idx.end()) {
                            sky_jobs[pit->second].waiters.push_back(i);
                        } else {
                            pending_sky_idx.emplace(skey,sky_jobs.size());
                            sky_jobs.push_back(BatchGenPool::SkyJob{skey,{},{i}});
                        }
                    }
                    rep.same=req.known>=0 && req.known==rep.revision;
                    if(rep.error.empty() && !rep.same) {
                        if(auto uniform=world.known_uniform_chunk(req.coord,false))rep.uniform=*uniform;
                        else if(world.has_chunk(req.coord)) {
                            auto blocks=world.chunk(req.coord);
                            for(auto& voxel:blocks)voxel=material_of(voxel);
                            if(std::all_of(blocks.begin()+1,blocks.end(),[&](Voxel v){return v==blocks[0];}))rep.uniform=blocks[0];
                            else {
                                auto chunk=std::make_shared<CachedChunk>();chunk->blocks=std::move(blocks);
                                chunk->empty=false;chunk->index_lamps();rep.chunk=std::move(chunk);
                            }
                        } else {
                            proc_indices.push_back(i);
                        }
                    }
                }
            }
        }

        if(batch_gen_pool && (!sky_jobs.empty() || proc_indices.size()>=2)) {
            batch_gen_pool->run(world,batch.items,proc_indices,out.items,sky_jobs);
            for(const auto& sj:sky_jobs) {
                if(!sj.result) continue;
                world.store_sky_layers(sj.key.x,sj.key.z,*sj.result);
                for(std::size_t idx:sj.waiters) out.items[idx].sky=sj.result;
            }
        } else {
            for(std::size_t idx:proc_indices) {
                const auto& req=batch.items[idx];
                auto& rep=out.items[idx];
                auto blocks=world.chunk(req.coord);
                if(std::all_of(blocks.begin()+1,blocks.end(),[&](Voxel v){return v==blocks[0];}))rep.uniform=blocks[0];
                else {
                    auto chunk=std::make_shared<CachedChunk>();chunk->blocks=std::move(blocks);
                    chunk->empty=false;chunk->index_lamps();rep.chunk=std::move(chunk);
                }
            }
        }

        if(log.active()) {
            for(std::size_t i=0;i<batch.items.size();++i) {
                const auto& req=batch.items[i];
                const auto& rep=out.items[i];
                log.local_chunk_snapshot("server",req.coord.x,req.coord.y,req.coord.z,req.known,rep.revision,rep.error.empty()?(rep.same?"same":"ok"):rep.error,req.sky);
            }
        }
        return out;
    };
    Socket lan_listener=invalid_socket, discovery=invalid_socket;
    std::shared_ptr<SecureConfig> lan_tls;
    ServerPolicy lan_policy;
    std::string lan_name;
    auto close_lan=[&] { if(lan_listener!=invalid_socket) net_close(lan_listener); if(discovery!=invalid_socket) net_close(discovery); lan_listener=discovery=invalid_socket; };
    while (should_run()) {
        if(lan && lan->requested && lan_listener==invalid_socket) {
            if((lan->encryption && !lan->secure_config) || (lan->nickname_ownership && !lan->encryption) ||
               (lan->nickname_ownership && !nickname_registry_loaded && !(nickname_registry_loaded=nickname_registry.load()))) {
                lan->status=-1;lan->requested=false;
                std::cerr<<"LAN security configuration or nickname registry invalid"<<std::endl;
                continue;
            }
            lan_tls=lan->encryption ? lan->secure_config : std::shared_ptr<SecureConfig>{};
            lan_policy={lan->nickname_ownership.load(),lan->allow_nickname_changes.load(),lan->allow_other_nicknames.load(),lan->require_approval.load(),lan->untrusted_profiles.load()};
            {std::lock_guard lock(lan->name_mutex);lan_name=lan->name;}
            if(!valid_chat(lan_name) || lan_name.size()>48 || lan->tcp_port>65535) {
                lan->status=-1;lan->requested=false;std::cerr<<"Invalid LAN name or port"<<std::endl;continue;
            }
            lan_listener=socket(AF_INET,SOCK_STREAM,0); discovery=socket(AF_INET,SOCK_DGRAM,0);
            if(lan_listener!=invalid_socket) {
#ifdef _WIN32
                int exclusive=1;setsockopt(lan_listener,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&exclusive),sizeof(exclusive));
#else
                int reuse=1;setsockopt(lan_listener,SOL_SOCKET,SO_REUSEADDR,reinterpret_cast<const char*>(&reuse),sizeof(reuse));
#endif
            }
            sockaddr_in tcp{};tcp.sin_family=AF_INET;tcp.sin_addr.s_addr=htonl(INADDR_ANY);tcp.sin_port=htons(static_cast<uint16_t>(lan->tcp_port));
            sockaddr_in udp=tcp;udp.sin_port=htons(27021);
            bool ok=lan_listener!=invalid_socket && discovery!=invalid_socket &&
                bind(lan_listener,reinterpret_cast<sockaddr*>(&tcp),sizeof(tcp))==0 && listen(lan_listener,32)==0 && net_nonblocking(lan_listener) &&
                bind(discovery,reinterpret_cast<sockaddr*>(&udp),sizeof(udp))==0 && net_nonblocking(discovery);
            NetSockLen tcp_len=sizeof(tcp);
            if(ok && getsockname(lan_listener,reinterpret_cast<sockaddr*>(&tcp),&tcp_len)!=0) ok=false;
            if(ok) lan->bound_port=ntohs(tcp.sin_port);
            if(!ok) {log.write("error",{{"message","LAN bind failed"}});close_lan();lan->status=-1;lan->requested=false;std::cerr<<"LAN bind failed: TCP "<<lan->tcp_port<<" or UDP 27021 unavailable"<<std::endl;}
            else {lan->status=1;log.write("lan_open",{{"security",lan_tls?"TLS":"unencrypted and unauthenticated"}});std::cout<<"LAN OPEN TCP "<<lan->bound_port<<" UDP 27021 "<<(lan_tls?"(TLS)":"(NO AUTHENTICATION)")<<std::endl;}
        } else if(lan && !lan->requested && lan_listener!=invalid_socket) {
            close_lan();lan->bound_port=0;lan->status=0;log.write("lan_closed");
            for(auto& c:clients) if(c.lan_peer) c.alive=false;
        }
        std::vector<NetPoll> fds{{listener, POLLIN, 0}};
        if(lan_listener!=invalid_socket) {fds.push_back({lan_listener,POLLIN,0});fds.push_back({discovery,POLLIN,0});}
        bool buffered_tls=false,buffered_work=false,throttled_work=false;
        std::vector<std::size_t> poll_index(clients.size(),std::size_t(-1));
        const auto budget_time=std::chrono::steady_clock::now();
        for (std::size_t i=0;i<clients.size();++i) if(clients[i].fd!=invalid_socket) {
            auto& c=clients[i];short events=0;
            const bool has_output=!c.output.empty() || bool(c.tls_pending_write);
            if(!has_output && c.pending_command) {
                auto cost=request_cost(c.input);
                if(c.request_budget.ready(budget_time,cost) && global_request_budget.ready(budget_time,cost))buffered_work=true;
                else throttled_work=true;
            } else if(!has_output && !c.inbound.empty())buffered_work=true;
            if(c.tls) {
                const bool writing=c.tls_pending_write || !c.output.empty();
                int wait=!c.tls_ready?c.tls_wait:writing?c.tls_write_wait:c.tls_read_wait;
                if(writing || (!c.read_closed && c.inbound.empty() && !c.pending_command))events=static_cast<short>(wait==secure_want_write?POLLOUT:POLLIN);
                if(c.tls_ready && !writing && !c.pending_command && c.inbound.empty() && c.tls_check_pending && c.tls->pending())buffered_tls=true;
            } else events=static_cast<short>((!c.read_closed && c.inbound.empty() && !c.pending_command && !has_output ? POLLIN : 0) | (has_output ? POLLOUT : 0));
            poll_index[i]=fds.size();fds.push_back({c.fd,events,0});
        }
        if(local && !clients.empty() && clients[0].fd==invalid_socket) {
            auto& c=clients[0];
            if(local->closed()) c.alive=false;
            else {
                for(int local_burst=0; local_burst<16 && c.alive; ++local_burst) {
                    if(local_burst>0 && physics_enabled && scene->has_activity() && SimClock::now()>=next_tick) break;
                    LocalRequest command;
                    if(!local->take(command)) break;
                    if(auto text=std::get_if<std::string>(&command)) {
                        c.input=std::move(*text);
                        auto reply=c.input.size()>max_line ? std::string("ERR arguments\n") : dispatch(c);
                        c.input.clear();
                        if(!reply.empty() && reply.back()=='\n') reply.pop_back();
                        local->respond(std::move(reply));
                    } else if(auto single=std::get_if<LocalChunkRequest>(&command)) {
                        local->respond(local_chunk(c,*single));
                    } else if(auto batch=std::get_if<LocalChunkBatchRequest>(&command)) {
                        local->respond(local_chunk_batch(c,*batch));
                    }
                    if(storage->poisoned()) result=1;
                    if(c.read_closed || storage->poisoned()) {c.alive=false;local->close();break;}
                }
            }
        }
        const bool local_active=local && !clients.empty() && clients[0].fd==invalid_socket && clients[0].alive;
        const bool local_pending=local_active && local->has_pending();
        const bool tick_due=physics_enabled && scene->has_activity() && SimClock::now()>=next_tick;
        if(local_active && !local_pending && !buffered_tls && !buffered_work && !tick_due && fds.size()<=1) {
            local->wait_for_request(std::chrono::milliseconds(throttled_work?1:2));
        }
        const int poll_ms = (local_pending || buffered_tls || buffered_work || tick_due) ? 0
                          : local_active ? 1
                          : throttled_work ? 10
                          : (physics_enabled && scene->has_activity()) ? ((scene->rigid6d_mode() || scene->has_rigid6d()) ? 10 : 50)
                          : 250;
        int ready = net_poll(fds.data(), fds.size(), poll_ms);
        if (ready < 0) { if (net_retry(net_error())) continue; log.write("error",{{"message","poll failed"},{"code",std::to_string(net_error())}}); std::perror("poll"); result=1; break; }
        const auto existing = clients.size();
        // Rotate the starting peer to avoid a busy first connection monopolizing
        // the shared request budget while all peers have queued work.
        for (std::size_t j = 0; j < existing; ++j) {
            const std::size_t i=(next_client_start+j)%existing;
            auto& c = clients[i]; if(c.fd==invalid_socket) continue;
            auto events = fds[poll_index[i]].revents;
            if (events & (POLLERR | POLLNVAL)) { c.alive = false; continue; }
            if(c.tls && !c.tls_ready) {
                if(std::chrono::steady_clock::now()>=c.tls_deadline || (events & POLLHUP)) {c.alive=false;continue;}
                if(events & (c.tls_wait==secure_want_write?POLLOUT:POLLIN)) {
                    int result=c.tls->handshake();
                    if(result==1) {
                        auto identity=c.tls->identity();bool duplicate=false;
                        if(!identity.empty())for(const auto& other:clients)if(&other!=&c && other.alive && other.tls_ready && other.auth_identity==identity) {duplicate=true;break;}
                        if(duplicate) {log.write("secure_rejected",{{"peer",c.peer},{"reason","identity_in_use"}});c.alive=false;}
                        else {c.tls_ready=true;c.tls_read_wait=secure_want_read;c.auth_identity=std::move(identity);c.can_edit=c.tls->can_edit();
                            if(c.approval_required) {
                                c.approval_id=lan->approvals.add(c.peer,c.auth_identity);c.approval_deadline=SimClock::now()+std::chrono::seconds(90);
                                std::cout<<"APPROVAL "<<c.approval_id<<" "<<c.peer<<" "<<c.auth_identity<<std::endl;
                            }
                            log.write("secure_connected",{{"peer",c.peer},{"identity",c.auth_identity},{"protocol",c.tls->protocol()}});}
                    }
                    else if(result==secure_want_read || result==secure_want_write)c.tls_wait=result;
                    else {log.write("secure_rejected",{{"peer",c.peer}});c.alive=false;}
                }
                continue;
            }
            if(c.tls) {
                const auto now=std::chrono::steady_clock::now();
                const bool writing=c.tls_pending_write || !c.output.empty();
                const bool stalled=now-c.last_progress >= (writing?std::chrono::seconds(30):std::chrono::seconds(120));
                const bool partial=c.partial_since!=std::chrono::steady_clock::time_point{} && now-c.partial_since>=std::chrono::seconds(15);
                if(stalled || partial) {log.write("secure_timeout",{{"peer",c.peer}});c.alive=false;continue;}
            }
            // A TLS peer that hangs up while its output is pending cannot drain it.
            // POLLHUP may arrive without the POLLOUT we were waiting for.
            if(c.tls && (events & POLLHUP) && (c.tls_pending_write || !c.output.empty())) {c.alive=false;continue;}
            const bool read_event=!c.pending_command && c.inbound.empty() && c.output.empty() && !c.tls_pending_write &&
                (c.tls ? ((events & (c.tls_read_wait==secure_want_write?POLLOUT:POLLIN)) || (c.tls_check_pending && c.tls->pending()) || (events & POLLHUP)) : (events & (POLLIN | POLLHUP)));
            if (!c.read_closed && read_event) {
                char buf[16384];int n=c.tls?c.tls->read(buf,sizeof(buf)):static_cast<int>(recv(c.fd,buf,sizeof(buf),0));
                if(c.tls && (n==secure_want_read || n==secure_want_write)) {c.tls_read_wait=n;c.tls_check_pending=false;}
                else if (n == 0) c.read_closed = true;
                else if (n < 0 && (c.tls || !net_retry(net_error()))) c.alive = false;
                else if (n > 0) {
                    if(c.tls){c.tls_read_wait=secure_want_read;c.tls_check_pending=true;c.last_progress=std::chrono::steady_clock::now();}
                    c.inbound.assign(buf,static_cast<std::size_t>(n));
                }
            }
            if(c.alive && !c.read_closed && c.output.empty() && !c.tls_pending_write && (c.pending_command || !c.inbound.empty())) {
                std::size_t consumed=0;unsigned commands=0;
                const unsigned cmd_limit = c.tls ? 8u : 16u;
                while(c.alive) {
                    if(!c.pending_command) {
                        if(consumed>=c.inbound.size())break;
                        const auto nl=c.inbound.find('\n',consumed);
                        if(nl==std::string::npos) {
                            const std::size_t rem=c.inbound.size()-consumed;
                            if(c.tls && c.input.empty() && rem>0)c.partial_since=std::chrono::steady_clock::now();
                            if(c.input.size()+rem>max_line) {c.alive=false;break;}
                            c.input.append(c.inbound,consumed,rem);
                            consumed=c.inbound.size();
                            break;
                        }
                        const std::size_t seg_len=nl-consumed;
                        if(c.input.size()+seg_len>max_line) {c.alive=false;break;}
                        c.input.append(c.inbound,consumed,seg_len);
                        consumed=nl+1;
                        if(!c.input.empty() && c.input.back()=='\r')c.input.pop_back();
                        c.partial_since={};c.pending_command=true;
                    }
                    // A large edit can take far longer than ordinary requests.
                    // Drain earlier pipelined replies before executing it, while
                    // retaining the parsed command and its exact stream order.
                    if(!c.output.empty()) {
                        std::array<std::string_view,1> token{};
                        if(srv_split_tokens(c.input,token) && (token[0]=="BREAK" || token[0]=="ENTITY_BREAK"))break;
                    }
                    if(c.tls) {
                        const auto now=std::chrono::steady_clock::now();const double cost=request_cost(c.input);
                        if(!c.request_budget.ready(now,cost) || !global_request_budget.ready(now,cost))break;
                        c.request_budget.take(cost);global_request_budget.take(cost);
                    }
                    c.output+=dispatch(c);c.input.clear();c.pending_command=false;++commands;
                    if(storage->poisoned()) {result=1;c.alive=false;break;}
                    if(c.output.size()>max_output) {c.alive=false;break;}
                    if(c.read_closed || commands>=cmd_limit || c.output.size()>=32768)break;
                }
                c.inbound.erase(0,consumed);
                if(c.read_closed)c.inbound.clear();
            }
            const bool write_event=c.tls ? (events & (c.tls_write_wait==secure_want_read?POLLIN:POLLOUT)) : ((events & POLLOUT) || !c.output.empty());
            if (c.alive && write_event && (!c.output.empty() || c.tls_pending_write)) {
                if(c.tls && !c.tls_pending_write) {
                    auto len=std::min<std::size_t>(c.output.size(),16384);
                    c.tls_pending_write=std::make_unique<std::string>(c.output.data(),len);
                    c.output.erase(0,len);
                }
                int n=c.tls?c.tls->write(c.tls_pending_write->data(),c.tls_pending_write->size()):static_cast<int>(send(c.fd,c.output.data(),c.output.size(),0));
                if(c.tls && (n==secure_want_read || n==secure_want_write))c.tls_write_wait=n;
                else if (n > 0) {
                    if(c.tls) {
                        c.tls_pending_write->erase(0,static_cast<std::size_t>(n));
                        if(c.tls_pending_write->empty())c.tls_pending_write.reset();
                        c.tls_write_wait=secure_want_write;c.tls_check_pending=true;c.last_progress=std::chrono::steady_clock::now();
                    } else c.output.erase(0,static_cast<std::size_t>(n));
                } else if (n<=0 && (c.tls || !net_retry(net_error()))) c.alive = false;
            }
            if (c.read_closed && c.output.empty() && !c.tls_pending_write) c.alive = false;
        }
        if(existing)next_client_start=(next_client_start+1)%existing;
        else next_client_start=0;
        if(storage->poisoned()) {log.write("error",{{"message","transaction recovery required"}});std::cerr<<"Stopping server; transaction recovery required"<<std::endl;break;}
        auto now=SimClock::now();
        const bool fast_tick=(scene->rigid6d_mode() || scene->has_rigid6d());
        const auto tick_period=std::chrono::milliseconds(fast_tick?20:50);
        if(physics_enabled && scene->has_activity() && now>=next_tick) {
          try {
            sync_rigid6d_state();
            const double raw_dt=std::chrono::duration<double>(now-last_tick_tp).count();
            last_tick_tp=now;
            const double step_dt=fast_tick?std::clamp(raw_dt,0.005,0.05):0.05;
            bool any_modern=false,any_legacy=false,small_angular_only=false;
            for(const auto& c:clients)if(c.alive && !c.read_closed) {if(c.angular_mode){any_modern=true;if(!c.large_angular)small_angular_only=true;}else any_legacy=true;}
            const bool angular_enabled=!any_legacy && (any_modern || scene->has_rotation());
            scene->tick(step_dt,[&](voxgie::Vec3 p) {
                for(const auto& player:clients) if(visible_player(player) &&
                    p.x+1.0>player.x-3 && p.x<player.x+3 && p.y+1.0>player.y && p.y<player.y+18 && p.z+1.0>player.z-3 && p.z<player.z+3)return true;
                return false;
            },angular_enabled,small_angular_only?4096:voxgie::VoxelBody::max_rotating_voxels);
          } catch(const std::exception& e) {log.write("error",{{"message","scene tick failed"},{"detail",e.what()}});std::cerr<<"Scene tick failed: "<<e.what()<<std::endl;result=1;break;}
            const auto after_tick=SimClock::now();
            next_tick=std::max(now+tick_period,after_tick+std::chrono::milliseconds(2));
            if(!scene->has_activity() || after_tick-last_checkpoint>=std::chrono::seconds(1)) {
                std::string error;if(!scene->checkpoint(error)){log.write("error",{{"message","body checkpoint failed"},{"detail",error}});std::cerr<<"Body checkpoint failed: "<<error<<std::endl;result=1;break;}
                last_checkpoint=SimClock::now();
            }
        } else if(!scene->has_activity()) {
            last_tick_tp=now;
            next_tick=now+tick_period;
            if(storage->has_deferred() || now-last_checkpoint>=std::chrono::seconds(1)) {
                std::string error;if(!scene->checkpoint(error)){log.write("error",{{"message","body checkpoint failed"},{"detail",error}});std::cerr<<"Body checkpoint failed: "<<error<<std::endl;result=1;break;}
                last_checkpoint=now;
            }
        }
        for (auto& c : clients) {
            if(c.approval_id && lan && !lan->approval_directory.empty() && SimClock::now()>=c.next_approval_file_check) {
                // Avoid polling the filesystem at the network loop's sub-ms rate.
                c.next_approval_file_check=SimClock::now()+std::chrono::milliseconds(250);
                std::error_code ec;
                auto base=lan->approval_directory/std::to_string(c.approval_id);
                auto deny=base;deny += ".deny";
                auto allow=base;allow += ".allow";
                if(std::filesystem::is_regular_file(deny,ec) && !ec) {
                    lan->approvals.decide(c.approval_id,false);std::filesystem::remove(deny,ec);
                } else {
                    ec.clear();
                    if(std::filesystem::is_regular_file(allow,ec) && !ec) {
                        lan->approvals.decide(c.approval_id,true);std::filesystem::remove(allow,ec);
                    }
                }
            }
            if(c.approval_id && SimClock::now()>=c.approval_deadline) c.alive=false;
            if (c.alive && c.position_dirty && SimClock::now()-c.position_saved_at >= std::chrono::seconds(10)) save_player(c);
        }
        for (auto it = clients.begin(); it != clients.end();) {
            if (!it->alive) { if(it->approval_id && lan) lan->approvals.remove(it->approval_id); save_player(*it); log.write("disconnect",{{"peer",it->peer}}); if(it->fd!=invalid_socket) net_close(it->fd); it = clients.erase(it); } else ++it;
        }
        if(lan_listener!=invalid_socket && (fds[2].revents & POLLIN)) {
            char query[64];sockaddr_in peer{};NetSockLen size=sizeof(peer);
            auto n=recvfrom(discovery,query,sizeof(query),0,reinterpret_cast<sockaddr*>(&peer),&size);
            const std::string_view message(query,n>0?static_cast<std::size_t>(n):0);
            if(message=="VOXGIE_DISCOVER_8" || message=="VOXGIE_DISCOVER_9") {
                std::string response;
                if(message=="VOXGIE_DISCOVER_8") response="VOXGIE_SERVER_8 "+std::to_string(lan->bound_port.load());
                else {
                    response="VOXGIE_SERVER_9 "+std::to_string(lan->bound_port.load())+" "+social_hex(lan_name)+" "+(lan_tls?"1":"0");
                }
                sendto(discovery,response.data(),static_cast<int>(response.size()),0,reinterpret_cast<sockaddr*>(&peer),size);
            }
        }
        // Network readiness may have produced output or an incoming connection.
        // Poll it again immediately instead of imposing a mailbox wait on every
        // read/write step. The local request is still checked on every loop.
        if(local_active && ready==0 && !buffered_work && !buffered_tls && !(physics_enabled && scene->has_activity())) local->wait_for_request(std::chrono::milliseconds(2));
        for(std::size_t k=0;k<(lan_listener==invalid_socket?1u:2u);++k) if (fds[k].revents & POLLIN) {
            sockaddr_in peer{};NetSockLen peer_size=sizeof(peer);
            Socket fd = accept(k==0?listener:lan_listener, reinterpret_cast<sockaddr*>(&peer), &peer_size);
            if (fd != invalid_socket) {
                auto handshakes=std::count_if(clients.begin(),clients.end(),[](const Client& c){return c.alive && c.tls && !c.tls_ready;});
                auto same_ip=std::count_if(clients.begin(),clients.end(),[&](const Client& c){return c.alive && c.tls && !c.tls_ready && c.remote_ip==peer.sin_addr.s_addr;});
                // A single source must not occupy all pending handshake slots.
                // This is a partial mitigation, not protection against distributed DoS.
                auto client_tls=k==0?secure:lan_tls;
                if (clients.size() >= max_clients || (client_tls && (handshakes>=8 || same_ip>=4)) || !net_nonblocking(fd)) net_close(fd);
                else { (void)net_low_latency(fd); clients.push_back({fd, {}, {}, true, false}); clients.back().lan_peer=(k==1);clients.back().remote_ip=peer.sin_addr.s_addr;
                    auto& accepted=clients.back();
                    accepted.nickname_policy=k==0?policy.nickname_ownership:lan_policy.nickname_ownership;
                    accepted.nickname_profiles=accepted.nickname_policy || (k==0?policy.untrusted_profiles:lan_policy.untrusted_profiles);
                    accepted.allow_nickname_changes=k==0?policy.allow_nickname_changes:lan_policy.allow_nickname_changes;
                    accepted.allow_other_nicknames=k==0?policy.allow_other_nicknames:lan_policy.allow_other_nicknames;
                    accepted.approval_required=k==0?policy.require_approval:lan_policy.require_approval;
                    if(client_tls) {clients.back().last_progress=std::chrono::steady_clock::now();clients.back().tls=std::make_unique<SecureStream>(client_tls,fd);clients.back().tls_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);if(!clients.back().tls->valid())clients.back().alive=false;}
                    char ip[INET_ADDRSTRLEN]{};if(inet_ntop(AF_INET,&peer.sin_addr,ip,sizeof(ip)))clients.back().peer=ip;else clients.back().peer="unknown";
                    if(accepted.approval_required && !client_tls) {
                        accepted.approval_id=lan->approvals.add(accepted.peer,{});accepted.approval_deadline=SimClock::now()+std::chrono::seconds(90);
                        std::cout<<"APPROVAL "<<accepted.approval_id<<" "<<accepted.peer<<" UNAUTHENTICATED"<<std::endl;
                    }
                    log.write("connect",{{"peer",clients.back().peer}}); }
            }
        }
    }
    if(result==0) {
        storage->set_fast_io(false);
        std::string error;
        if(!scene->checkpoint(error)) {
            log.write("error",{{"message","final body checkpoint failed"},{"detail",error}});
            std::cerr<<"Final body checkpoint failed: "<<error<<std::endl;
            result=1;
        }
        storage->flush_durable();
    }
    for (auto& c : clients) { if(c.approval_id && lan) lan->approvals.remove(c.approval_id); save_player(c); if(c.fd!=invalid_socket) net_close(c.fd); }
    close_lan(); if(lan) {lan->bound_port=0;lan->status=0;}
    net_close(listener);
    log.write("server_stop",{{"result",std::to_string(result)}});
    return result;
}
