// Asynchronous client network thread, chunk/entity streaming, and social state.
struct Vector { double x,y,z; };
Vector operator+(Vector a, Vector b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Vector operator*(Vector a, double k) { return {a.x*k,a.y*k,a.z*k}; }
Vector normalize(Vector a) { auto l=std::sqrt(a.x*a.x+a.y*a.y+a.z*a.z); return a*(1.0/l); }
Vector look(double yaw, double pitch) { return {std::sin(yaw)*std::cos(pitch),std::sin(pitch),std::cos(yaw)*std::cos(pitch)}; }
class Network {
    struct Entry { std::shared_ptr<const CachedChunk> chunk; Clock::time_point updated; std::int64_t revision; };
    struct ActiveOptimisticEdit { std::uint64_t seq; Vec3 min_c; Vec3 max_c; };
    std::mutex cache_mutex_;
    Cache live_cache_;
    std::uint64_t cache_generation_=0, snapshot_generation_=0;
    std::vector<ActiveOptimisticEdit> optimistic_edits_;

    std::mutex mutex_;
    std::condition_variable wake_cv_;
    std::shared_ptr<const ChunkOrderView> order_snapshot_;
    std::shared_ptr<const Cache> snapshot_ = std::make_shared<Cache>();
    std::uint64_t published_gen_=0;
    struct Edit { Vec3 position; int radius; Voxel material; std::uint64_t entity_id=0,entity_revision=0,seq=0; };
    std::deque<Edit> edits_;
    std::uint64_t next_edit_seq_=0;
    Vec3 centre_{0,2,0};
    int radius_=4;
    Point position_{8,40,8}, spawn_{};
    double yaw_=0.0, pitch_=0.0, vx_=0.0, vy_=0.0, vz_=0.0;
    std::uint32_t anim_flags_=0;
    bool spawn_ready_=false, mode_known_=false, survival_world_=false;
    SurvivalState initial_vitals_{}, pending_vitals_{};
    std::uint64_t vitals_sequence_=0, vitals_sent_=0;
    int terrain_version_=0; // zero means the server did not provide world metadata
    std::uint64_t world_seed_=0;
    std::shared_ptr<const LodEditSnapshot> lod_edits_;
    std::vector<RemotePlayer> players_;
    std::vector<SocialPlayer> social_players_;
    std::deque<SocialMessage> social_messages_;
    std::deque<std::string> outgoing_chat_;
    int social_status_=-1; // -1 detecting, 0 unsupported, 1 available
    std::string social_notice_;std::uint64_t player_id_=0;
    std::string nickname_;
    std::shared_ptr<const EntitySnapshot> entities_=std::make_shared<EntitySnapshot>();
    bool entities_ready_=false;
    NetworkStats stats_;
    std::atomic<std::uint64_t> optimistic_edit_epoch_{0};
    std::atomic<bool> running_{true}, connected_{false};
    std::thread thread_;
    unsigned port_;
    std::string host_;
    std::shared_ptr<LocalTransport> local_;
    std::shared_ptr<SecureConfig> secure_;
    SessionLog* log_;
    std::string message_ = "CONNECTING";
    void fail(const std::string& m) { if(log_)log_->write("network_error",{{"message",m}}); std::lock_guard lock(mutex_); message_=m; connected_=false; }

    static bool chunk_in_box(Vec3 c, Vec3 lo, Vec3 hi) noexcept {
        return c.x>=lo.x && c.x<=hi.x && c.y>=lo.y && c.y<=hi.y && c.z>=lo.z && c.z<=hi.z;
    }
    bool chunk_has_optimistic_edit_locked(Vec3 c) const noexcept {
        for(const auto& oe:optimistic_edits_) if(chunk_in_box(c,oe.min_c,oe.max_c)) return true;
        return false;
    }
    void apply_optimistic_edit(Vec3 p, int radius, Voxel material, std::uint64_t seq,
                               const std::vector<PlayerBlockBox>* player_boxes = nullptr) {
        const Vec3 lo_v{std::max<std::int64_t>(-coordinate_limit, p.x-radius),
                        std::max<std::int64_t>(-vertical_coordinate_limit, p.y-radius),
                        std::max<std::int64_t>(-coordinate_limit, p.z-radius)};
        const Vec3 hi_v{std::min<std::int64_t>(coordinate_limit-1, p.x+radius),
                        std::min<std::int64_t>(vertical_coordinate_limit-1, p.y+radius),
                        std::min<std::int64_t>(coordinate_limit-1, p.z+radius)};
        if(lo_v.x>hi_v.x || lo_v.y>hi_v.y || lo_v.z>hi_v.z) return;
        const Vec3 min_c=address_of(lo_v).chunk;
        const Vec3 max_c=address_of(hi_v).chunk;
        const std::int64_t r2=std::int64_t(radius)*std::int64_t(radius);

        std::shared_ptr<const Cache> immediate_snap;
        std::uint64_t snap_gen=0;
        {
            std::lock_guard clock_guard(cache_mutex_);
            bool any_changed=false;
            for(std::int64_t cy=min_c.y; cy<=max_c.y; ++cy) {
                for(std::int64_t cz=min_c.z; cz<=max_c.z; ++cz) {
                    for(std::int64_t cx=min_c.x; cx<=max_c.x; ++cx) {
                        const Vec3 cc{cx,cy,cz};
                        if(!valid_chunk_position(cc)) continue;
                        const CachedChunk* old_ch=live_cache_.get(cc);
                        if(!old_ch) continue;
                        if(material==air && old_ch->empty) continue;

                        auto next_ch=std::make_shared<CachedChunk>();
                        next_ch->blocks=old_ch->blocks;
                        bool chunk_modified=false;

                        const std::int64_t bx0=std::max<std::int64_t>(lo_v.x, cx*chunk_edge);
                        const std::int64_t bx1=std::min<std::int64_t>(hi_v.x, cx*chunk_edge+chunk_edge-1);
                        const std::int64_t by0=std::max<std::int64_t>(lo_v.y, cy*chunk_edge);
                        const std::int64_t by1=std::min<std::int64_t>(hi_v.y, cy*chunk_edge+chunk_edge-1);
                        const std::int64_t bz0=std::max<std::int64_t>(lo_v.z, cz*chunk_edge);
                        const std::int64_t bz1=std::min<std::int64_t>(hi_v.z, cz*chunk_edge+chunk_edge-1);

                        for(std::int64_t wy=by0; wy<=by1; ++wy) {
                            const std::int64_t dy=wy-p.y;
                            for(std::int64_t wz=bz0; wz<=bz1; ++wz) {
                                const std::int64_t dz=wz-p.z;
                                for(std::int64_t wx=bx0; wx<=bx1; ++wx) {
                                    const std::int64_t dx=wx-p.x;
                                    if(dx*dx+dy*dy+dz*dz>r2) continue;
                                    auto& cell=next_ch->blocks[index(int(wx-cx*chunk_edge),int(wy-cy*chunk_edge),int(wz-cz*chunk_edge))];
                                    if(material==air) {
                                        if(cell!=air && cell!=water) { cell=air; chunk_modified=true; }
                                    } else {
                                        if(cell!=air && cell!=water) continue;
                                        if(material!=water && player_boxes) {
                                            const Vec3 q{wx,wy,wz};
                                            bool hit_player=false;
                                            for(const auto& pb:*player_boxes) if(pb.contains(q)) { hit_player=true; break; }
                                            if(hit_player) continue;
                                        }
                                        if(cell!=material) { cell=material; chunk_modified=true; }
                                    }
                                }
                            }
                        }
                        if(!chunk_modified) continue;

                        const Voxel first_v=next_ch->blocks[0];
                        bool all_same=true;
                        bool any_nonzero=false;
                        for(Voxel v:next_ch->blocks) {
                            if(v!=first_v) all_same=false;
                            if(v!=air) any_nonzero=true;
                        }
                        next_ch->empty=!any_nonzero;
                        next_ch->uniform=all_same?int(first_v):-1;
                        if(any_nonzero) next_ch->index_lamps();
                        live_cache_.set(cc,std::move(next_ch));
                        any_changed=true;
                    }
                }
            }

            if(any_changed) {
                // Immediately update cached SkyColumns for affected (cx, cz) columns so daylight & shadows update on frame 0:
                for(std::int64_t cz=min_c.z; cz<=max_c.z; ++cz) {
                    for(std::int64_t cx=min_c.x; cx<=max_c.x; ++cx) {
                        const SkyColumn* old_sky=live_cache_.sky_column({cx,0,cz});
                        if(!old_sky) continue;
                        auto new_sky=std::make_shared<SkyColumn>(*old_sky);
                        bool sky_mod=false;
                        const std::int64_t sx0=std::max<std::int64_t>(lo_v.x, cx*chunk_edge);
                        const std::int64_t sx1=std::min<std::int64_t>(hi_v.x, cx*chunk_edge+chunk_edge-1);
                        const std::int64_t sz0=std::max<std::int64_t>(lo_v.z, cz*chunk_edge);
                        const std::int64_t sz1=std::min<std::int64_t>(hi_v.z, cz*chunk_edge+chunk_edge-1);
                        for(std::int64_t wz=sz0; wz<=sz1; ++wz) {
                            for(std::int64_t wx=sx0; wx<=sx1; ++wx) {
                                const int lx=int(wx-cx*chunk_edge), lz=int(wz-cz*chunk_edge);
                                const std::size_t col_i=std::size_t(lx+16*lz);
                                if(material!=air) {
                                    const std::int64_t dx=wx-p.x, dz=wz-p.z;
                                    const std::int64_t rem2=r2-dx*dx-dz*dz;
                                    if(rem2<0) continue;
                                    const std::int64_t col_top=std::min<std::int64_t>(hi_v.y, p.y+static_cast<std::int64_t>(std::sqrt(double(rem2))));
                                    if(col_top>new_sky->heights[col_i]) { new_sky->heights[col_i]=col_top; sky_mod=true; }
                                    if(new_sky->filtered && !is_sky_translucent(material) && col_top>new_sky->solid[col_i]) {
                                        new_sky->solid[col_i]=col_top; sky_mod=true;
                                    }
                                } else {
                                    if(hi_v.y>=new_sky->heights[col_i] || (new_sky->filtered && hi_v.y>=new_sky->solid[col_i])) {
                                        std::int64_t scan_top=std::max(new_sky->heights[col_i], hi_v.y);
                                        std::int64_t new_all=-vertical_coordinate_limit-1;
                                        std::int64_t new_sol=-vertical_coordinate_limit-1;
                                        const std::int64_t top_cy=address_of({wx,scan_top,wz}).chunk.y;
                                        for(std::int64_t scy=top_cy; scy>=top_cy-8; --scy) {
                                            const CachedChunk* sch=live_cache_.get({cx,scy,cz});
                                            if(!sch) break;
                                            if(sch->empty) continue;
                                            for(int ly=15; ly>=0; --ly) {
                                                const Voxel sv=sch->blocks[index(lx,ly,lz)];
                                                if(sv==air) continue;
                                                const std::int64_t wy_hit=scy*chunk_edge+ly;
                                                if(new_all==-vertical_coordinate_limit-1) new_all=wy_hit;
                                                if(!is_sky_translucent(sv)) { new_sol=wy_hit; break; }
                                            }
                                            if(new_sol!=-vertical_coordinate_limit-1) break;
                                        }
                                        if(new_sol!=-vertical_coordinate_limit-1) {
                                            if(new_all!=new_sky->heights[col_i]) { new_sky->heights[col_i]=new_all; sky_mod=true; }
                                            if(new_sky->filtered && new_sol!=new_sky->solid[col_i]) { new_sky->solid[col_i]=new_sol; sky_mod=true; }
                                        }
                                    }
                                }
                            }
                        }
                        if(sky_mod) live_cache_.set_sky({cx,0,cz},std::move(new_sky));
                    }
                }
                optimistic_edits_.push_back({seq,min_c,max_c});
                ++cache_generation_;
                immediate_snap=std::make_shared<const Cache>(live_cache_);
                snapshot_generation_=cache_generation_;
                snap_gen=snapshot_generation_;
            } else {
                optimistic_edits_.push_back({seq,min_c,max_c});
            }
        }
        if(immediate_snap) {
            std::lock_guard lock(mutex_);
            if(snap_gen>published_gen_) {
                published_gen_=snap_gen;
                snapshot_=std::move(immediate_snap);
            }
            optimistic_edit_epoch_.fetch_add(1,std::memory_order_release);
        }
    }
    void run() {
        try {
            run_body();
        } catch(const std::exception& e) {
            if(log_) log_->write("error",{{"source","network_thread"},{"detail",e.what()}});
            fail(std::string("NETWORK ERROR: ")+e.what());
        } catch(...) {
            if(log_) log_->write("error",{{"source","network_thread"},{"detail","unknown exception"}});
            fail("NETWORK ERROR");
        }
    }
    void run_body() {
        Socket fd=invalid_socket;
        if(!local_) {
            fd=socket(AF_INET,SOCK_STREAM,0);
            if (fd == invalid_socket) { fail("SOCKET ERROR"); return; }
            net_timeout(fd,2000);
            (void)net_low_latency(fd);
            sockaddr_in a{}; a.sin_family=AF_INET; a.sin_port=htons(static_cast<uint16_t>(port_));
            if(inet_pton(AF_INET,host_.c_str(),&a.sin_addr)!=1 || !net_nonblocking(fd)) {net_close(fd);fail("INVALID IPV4 ADDRESS");return;}
            int rc=connect(fd,reinterpret_cast<sockaddr*>(&a),sizeof(a));
            if(rc!=0 && net_connect_pending(net_error())) {
                auto deadline=Clock::now()+std::chrono::seconds(5); rc=-1;
                while(running_ && Clock::now()<deadline) {
                    NetPoll pollfd{fd,POLLOUT,0}; int n=net_poll(&pollfd,1,100);
                    if(n>0) {int error=0;NetSockLen len=sizeof(error); if(getsockopt(fd,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&error),&len)==0 && error==0) rc=0; break;}
                    if(n<0 && !net_retry(net_error())) break;
                }
            }
            if(rc!=0 || (!secure_ && !net_blocking(fd))) { net_close(fd); fail("SERVER UNAVAILABLE"); return; }
        }
        auto close_fd=[&] {if(local_) local_->close(); if(fd!=invalid_socket) {net_close(fd);fd=invalid_socket;}};
        std::unique_ptr<SecureStream> tls;
        if(secure_) {
            tls=std::make_unique<SecureStream>(secure_,fd);
            if(!tls->valid()) {close_fd();fail("SECURE SETUP FAILED");return;}
            auto deadline=Clock::now()+std::chrono::seconds(8);bool ready=false;
            while(running_ && Clock::now()<deadline) {
                int rc=tls->handshake();if(rc==1){ready=true;break;}
                if((rc!=secure_want_read && rc!=secure_want_write) || !secure_wait(fd,rc,100))break;
            }
            if(!ready) {close_fd();fail("SECURE HANDSHAKE FAILED");return;}
            if(log_)log_->write("secure_connected",{{"peer",host_},{"protocol",tls->protocol()}});
        }
        auto secure_io=[&](auto operation) {
            auto deadline=Clock::now()+std::chrono::seconds(5);
            while(running_ && Clock::now()<deadline) {
                int n=operation();if(n>=0)return n;
                if((n!=secure_want_read && n!=secure_want_write) || !secure_wait(fd,n,100))return secure_error;
            }
            return secure_error;
        };
        std::string pending;
        auto raw_request=[&](const std::string& cmd, std::string& response) {
            if(local_) return local_->request(cmd,response);
            std::string s=cmd+"\n"; std::size_t sent=0;
            while (sent<s.size()) { auto n=tls?secure_io([&]{return tls->write(s.data()+sent,s.size()-sent);}):static_cast<int>(send(fd,s.data()+sent,s.size()-sent,0)); if (n<=0) return false; sent+=static_cast<std::size_t>(n); }
            while (pending.find('\n')==std::string::npos) {
                char buf[4096]; auto n=tls?secure_io([&]{return tls->read(buf,sizeof(buf));}):static_cast<int>(recv(fd,buf,sizeof(buf),0)); if(n<=0) return false;
                pending.append(buf,static_cast<std::size_t>(n)); if (pending.size()>65536) return false;
            }
            auto end=pending.find('\n'); response=pending.substr(0,end); pending.erase(0,end+1); return true;
        };
        auto request=[&](const std::string& cmd,std::string& response) {
            response.clear();bool ok=raw_request(cmd,response);
            if(log_)log_->request("client",local_?"local":host_,cmd,ok?response:std::string{});
            return ok;
        };
        auto request_pipeline=[&](const std::vector<std::string>& cmds,std::vector<std::string>& responses) {
            responses.clear();
            if(cmds.empty() || local_ || tls) return false;
            std::string wire;
            wire.reserve(cmds.size()*40);
            for(const auto& cmd:cmds) {wire+=cmd;wire.push_back('\n');}
            std::size_t sent=0;
            while(sent<wire.size()) {
                auto n=static_cast<int>(send(fd,wire.data()+sent,wire.size()-sent,0));
                if(n<=0) return false;
                sent+=static_cast<std::size_t>(n);
            }
            responses.resize(cmds.size());
            for(std::size_t i=0;i<cmds.size();++i) {
                while(pending.find('\n')==std::string::npos) {
                    char buf[8192];
                    auto n=static_cast<int>(recv(fd,buf,sizeof(buf),0));
                    if(n<=0) {
                        if(log_)log_->request("client",host_,cmds[i],std::string{});
                        return false;
                    }
                    pending.append(buf,static_cast<std::size_t>(n));
                    if(pending.size()>4194304) return false;
                }
                auto end=pending.find('\n');
                responses[i]=pending.substr(0,end);
                pending.erase(0,end+1);
                if(log_)log_->request("client",host_,cmds[i],responses[i]);
            }
            return true;
        };
        std::string response;
        if (!request("HELLO 12",response)) { close_fd(); fail("PROTOCOL ERROR"); return; }
        if(response=="ERR approval_pending") {
            const auto approval_deadline=Clock::now()+std::chrono::seconds(85);
            {std::lock_guard lock(mutex_);message_="WAITING FOR HOST APPROVAL";}
            while(running_ && response=="ERR approval_pending" && Clock::now()<approval_deadline) {
                std::this_thread::sleep_for(std::chrono::milliseconds(350));
                if(!running_ || !request("HELLO 12",response)) {close_fd();fail("CONNECTION LOST");return;}
            }
            if(response=="ERR approval_pending" || response=="ERR approval_denied") {close_fd();fail("APPROVAL REJECTED OR TIMED OUT");return;}
        }
        if(response!="OK VOXGIE 12" && response!="OK VOXGIE 11" && response!="OK VOXGIE 10" && response!="OK VOXGIE 9" && response!="OK VOXGIE 8")
            if (!request("HELLO 11",response)) { close_fd(); fail("PROTOCOL ERROR"); return; }
        if(response!="OK VOXGIE 12" && response!="OK VOXGIE 11" && response!="OK VOXGIE 10" && response!="OK VOXGIE 9" && response!="OK VOXGIE 8")
            if(!request("HELLO 10",response)) { close_fd(); fail("PROTOCOL ERROR"); return; }
        const bool rigid6d_mode=(response=="OK VOXGIE 12");
        bool angular_mode=rigid6d_mode || response=="OK VOXGIE 11" || response=="OK VOXGIE 10";
        if(!angular_mode && response!="OK VOXGIE 9" && response!="OK VOXGIE 8")
            if(!request("HELLO 9",response)) {close_fd();fail("PROTOCOL ERROR");return;}
        const bool entity_mode=angular_mode || response=="OK VOXGIE 9";
        if(!entity_mode && response!="OK VOXGIE 8") {
            if(!request("HELLO",response) || response!="OK VOXGIE 8") { close_fd(); fail("PROTOCOL ERROR"); return; }
        }
        {std::lock_guard lock(mutex_); entities_ready_=!entity_mode;}
        if(!request("WORLD_INFO",response)) {close_fd();fail("WORLD INFO ERROR");return;}
        if(response.starts_with("OK ")) {
            int version=0;
            std::uint64_t parsed_seed=0;
            const char* end_buf=response.data()+response.size();
            auto [end,error]=std::from_chars(response.data()+3,end_buf,version);
            if(error!=std::errc{} || version<1 || version>max_terrain_version_id) {close_fd();fail("WORLD INFO ERROR");return;}
            if(end!=end_buf) {
                if(*end!=' ') {close_fd();fail("WORLD INFO ERROR");return;}
                auto [send,serror]=std::from_chars(end+1,end_buf,parsed_seed);
                if(serror!=std::errc{} || send!=end_buf) {close_fd();fail("WORLD INFO ERROR");return;}
            }
            std::lock_guard lock(mutex_);terrain_version_=version;world_seed_=parsed_seed;
        } else if(response!="ERR command") {close_fd();fail("WORLD INFO ERROR");return;}
        if(!request("GAME_MODE",response)) {close_fd();fail("WORLD INFO ERROR");return;}
        bool mode_known=false, survival_world=false;
        if(response=="OK 0" || response=="OK 1") {mode_known=true;survival_world=response=="OK 1";}
        else if(response!="ERR command") {close_fd();fail("WORLD INFO ERROR");return;}
        if (!request("JOIN",response)) { close_fd(); fail("JOIN FAILED"); return; }
        std::uint64_t id=0; Point spawn;
        if (!parse_player_join(response,id,spawn)) { close_fd(); fail("JOIN FAILED"); return; }
        bool social_available=true;
        {
            const std::string nick_command=nickname_.empty()?"SOCIAL_NICK_AUTO":"SOCIAL_NICK "+social_hex(nickname_);
            if(!request(nick_command,response)) {close_fd();fail("CONNECTION LOST");return;}
            if(response=="ERR command") { if(!nickname_.empty()) social_available=false; }
            else if(response=="ERR nickname_required") {close_fd();fail("NICKNAME REQUIRED");return;}
            else if(response!="OK") {
                // Policy-enabled servers return the selected profile's position.
                std::uint64_t nick_id=0; Point nick_spawn{};
                if(!parse_player_join(response,nick_id,nick_spawn) || nick_id!=id) {close_fd();fail("NICKNAME REJECTED");return;}
                spawn=nick_spawn;
            }
        }
        SurvivalState initial_vitals;
        if(survival_world) {
            if(!request("VITALS_GET",response)) {close_fd();fail("VITALS ERROR");return;}
            std::istringstream in(response);std::string tag,extra;double hp=0,stamina=0,oxygen=0;int dead=0;
            if(!(in>>tag>>hp>>stamina>>oxygen>>dead) || (in>>extra) || tag!="OK" || !std::isfinite(hp) || !std::isfinite(stamina) || !std::isfinite(oxygen) ||
               hp<0 || hp>100 || stamina<0 || stamina>100 || oxygen<0 || oxygen>100 || (dead!=0 && dead!=1) || (dead==0 && hp==0)) {close_fd();fail("VITALS ERROR");return;}
            initial_vitals.stats.hp=hp;initial_vitals.stats.stamina=stamina;initial_vitals.stats.oxygen=oxygen;
            initial_vitals.stats.dead=dead!=0;initial_vitals.stats.sprint_exhausted=stamina<=1.0;
        }
        { std::lock_guard lock(mutex_); spawn_=position_=spawn; player_id_=id; mode_known_=mode_known;survival_world_=survival_world;
          initial_vitals_=initial_vitals;pending_vitals_=initial_vitals;spawn_ready_=true; connected_=true; message_="CONNECTED"; }
        if(!social_available) {std::lock_guard lock(mutex_);social_status_=0;}
        std::uint64_t social_cursor=0;int social_ping=-1;std::vector<SocialPlayer> logged_social_players;
        auto last_social=Clock::time_point{},last_chat_send=Clock::time_point{};
        auto last_state=Clock::time_point{}, last_revision_check=Clock::time_point{},last_entities=Clock::time_point{};
        EntityStream entity_stream(rigid6d_mode ? EntityProtocolMode::v12_rigid6d
                                 : angular_mode ? EntityProtocolMode::v11_angular
                                                : EntityProtocolMode::v9_vertical);
        bool chunk_entity_supported=entity_mode,chunk_sky_supported=entity_mode,state_entity_supported=entity_mode;
        bool chunk_entity_confirmed=false;
        std::unordered_map<Vec3,Entry,Vec3Hash> chunks;
        std::unordered_map<Vec3,std::pair<std::shared_ptr<const CachedChunk>,std::uint64_t>,Vec3Hash> edited_chunks;
        bool lod_edits_dirty=false;
        auto build_lod_edits=[&]() -> std::shared_ptr<const LodEditSnapshot> {
            if(edited_chunks.empty())return {};
            std::vector<LodEditSnapshot::Entry> items;
            items.reserve(edited_chunks.size());
            for(const auto& [coord,val]:edited_chunks)items.push_back({coord,val.first,val.second});
            return std::make_shared<const LodEditSnapshot>(std::move(items));
        };
        {
            std::lock_guard clock_guard(cache_mutex_);
            live_cache_=Cache{};
            cache_generation_=0;
            snapshot_generation_=0;
            optimistic_edits_.clear();
        }
        Clock::time_point last_snapshot{};
        bool snapshot_published=false;
        auto has_cached_sky=[&](Vec3 c) {
            std::lock_guard clock_guard(cache_mutex_);
            return live_cache_.sky_column(c)!=nullptr;
        };
        auto cached_sky_keys=[&]() {
            std::lock_guard clock_guard(cache_mutex_);
            return live_cache_.sky_keys();
        };
        auto publish_cache_snapshot=[&](bool force) {
            const auto now=Clock::now();
            if(!force && snapshot_published && now-last_snapshot<std::chrono::milliseconds(4))return;
            std::shared_ptr<const Cache> next;
            std::uint64_t next_gen=0;
            {
                std::lock_guard clock_guard(cache_mutex_);
                if(cache_generation_==snapshot_generation_ && !lod_edits_dirty)return;
                if(cache_generation_!=snapshot_generation_) {
                    next=std::make_shared<const Cache>(live_cache_);
                    snapshot_generation_=cache_generation_;
                    next_gen=snapshot_generation_;
                    snapshot_published=!next->empty();
                }
            }
            std::shared_ptr<const LodEditSnapshot> next_edits;
            const bool update_edits=lod_edits_dirty;
            if(update_edits) {next_edits=build_lod_edits();lod_edits_dirty=false;}
            last_snapshot=now;
            std::lock_guard lock(mutex_);
            if(next && next_gen>published_gen_) {published_gen_=next_gen;snapshot_=std::move(next);}
            if(update_edits)lod_edits_=std::move(next_edits);
        };
        std::unordered_map<Vec3,std::shared_ptr<const CachedChunk>,Vec3Hash> pending_chunks;
        struct PendingSky {Vec3 chunk;std::shared_ptr<const SkyColumn> column;bool dirty=false;};
        std::unordered_map<Vec3,PendingSky,Vec3Hash> pending_sky;
        bool sky_supported=true,sky2_supported=true;
        std::deque<Vec3> sky_refresh;
        std::unordered_set<Vec3,Vec3Hash> sky_queued;
        auto queue_sky=[&](Vec3 c) {c.y=0;if(sky_queued.insert(c).second)sky_refresh.push_back(c);};
        auto parse_sky=[&](std::string_view data,bool filtered) -> std::shared_ptr<const SkyColumn> {
            const char* p=data.data();
            const char* const end=p+data.size();
            auto skip_ws=[&]() noexcept {
                while(p<end && (*p==' ' || *p=='\t' || *p=='\r' || *p=='\n'))++p;
            };
            skip_ws();
            if(end-p<2 || p[0]!='O' || p[1]!='K' || (end-p>2 && p[2]!=' ' && p[2]!='\t' && p[2]!='\r' && p[2]!='\n'))return {};
            p+=2;
            auto column=std::make_shared<SkyColumn>();
            auto read_heights=[&](auto& values) noexcept -> bool {
                for(auto& h:values) {
                    skip_ws();
                    if(p>=end)return false;
                    auto [next,ec]=std::from_chars(p,end,h);
                    if(ec!=std::errc{} || next==p || h < -vertical_coordinate_limit-1 || h>=vertical_coordinate_limit)return false;
                    p=next;
                }
                return true;
            };
            if(!read_heights(column->heights))return {};
            if(filtered) {
                if(!read_heights(column->solid))return {};
                for(std::size_t i=0;i<256;++i)if(column->solid[i]>column->heights[i])return {};
                column->filtered=true;
            }
            skip_ws();
            if(p!=end)return {};
            return column;
        };
        static constexpr auto kHexLut = []() constexpr {
            std::array<std::int8_t,256> lut{};
            for(auto& v:lut)v=-1;
            for(int c='0';c<='9';++c)lut[static_cast<std::size_t>(c)]=static_cast<std::int8_t>(c-'0');
            for(int c='a';c<='f';++c)lut[static_cast<std::size_t>(c)]=static_cast<std::int8_t>(c-'a'+10);
            return lut;
        }();
        auto valid_stream_voxel=[](int val) noexcept -> bool {
            if(val<0 || val>0xFFFF)return false;
            const Voxel v=static_cast<Voxel>(val);
            if(v==air || is_water(v))return true;
            const Voxel base=static_cast<Voxel>(v & ~grain_flag);
            return base>=1 && base<=runtime_max_material();
        };
        auto decode_dense_hex_chunk=[&](std::string_view payload) -> std::shared_ptr<CachedChunk> {
            if(payload.starts_with("W16 ")) {
                payload.remove_prefix(4);
                if(payload.size()!=chunk_volume*4)return {};
                auto dense=std::make_shared<CachedChunk>();
                const auto* raw=reinterpret_cast<const unsigned char*>(payload.data());
                Voxel* dst=dense->blocks.data();
                unsigned int non_zero=0;
                for(std::size_t i=0;i<chunk_volume;++i) {
                    const int d3=kHexLut[raw[i*4+0]];
                    const int d2=kHexLut[raw[i*4+1]];
                    const int d1=kHexLut[raw[i*4+2]];
                    const int d0=kHexLut[raw[i*4+3]];
                    if((d3|d2|d1|d0)<0)return {};
                    const int val=(d3<<12)|(d2<<8)|(d1<<4)|d0;
                    if(!valid_stream_voxel(val))return {};
                    dst[i]=static_cast<Voxel>(val);
                    non_zero|=static_cast<unsigned int>(val);
                }
                dense->empty=(non_zero==0u);
                if(!dense->empty)dense->index_lamps();
                return dense;
            }
            if(payload.size()!=chunk_volume*2)return {};
            auto dense=std::make_shared<CachedChunk>();
            const auto* raw=reinterpret_cast<const unsigned char*>(payload.data());
            Voxel* dst=dense->blocks.data();
            unsigned char non_zero=0;
            for(std::size_t i=0;i<chunk_volume;++i) {
                const int hi=kHexLut[raw[i*2]];
                const int lo=kHexLut[raw[i*2+1]];
                const int val=(hi<<4)|lo;
                if((hi|lo)<0 || !valid_stream_voxel(val))return {};
                dst[i]=static_cast<Voxel>(val);
                non_zero|=static_cast<unsigned char>(val);
            }
            dense->empty=(non_zero==0);
            if(!dense->empty)dense->index_lamps();
            return dense;
        };
        auto refresh_sky=[&](Vec3 c) {
            if(!sky_supported)return true;
            auto args=" "+std::to_string(c.x)+" "+std::to_string(c.z);
            if(!request(std::string(sky2_supported?"SKY2":"SKY")+args,response))return false;
            if(sky2_supported && response=="ERR command") {
                sky2_supported=false;if(!request("SKY"+args,response))return false;
            }
            if(response=="ERR command") {sky_supported=false;sky_refresh.clear();sky_queued.clear();return true;}
            auto column=parse_sky(response,sky2_supported);if(!column)return false;
            {
                std::lock_guard clock_guard(cache_mutex_);
                if(!chunk_has_optimistic_edit_locked({c.x,centre_.y,c.z})) {
                    live_cache_.set_sky(c,std::move(column));
                    ++cache_generation_;
                }
            }
            publish_cache_snapshot(false);
            return true;
        };
        static const auto empty_entities=std::make_shared<const EntitySnapshot>();
        std::shared_ptr<const EntitySnapshot> published_entities=empty_entities;
        auto publish_entities=[&](bool force_publish=false) {
            const bool complete=entity_stream.complete();
            if(!complete) {
                if(rigid6d_mode) {
                    auto partial=entity_stream.snapshot();
                    if(!partial.empty()) {
                        auto objects=std::make_shared<const EntitySnapshot>(std::move(partial));
                        published_entities=objects;
                        std::lock_guard lock(mutex_);
                        entities_ready_=false;
                        entities_=std::move(objects);
                        return;
                    }
                }
                std::lock_guard lock(mutex_);
                entities_ready_=false;
                return; // Retain the previous visible objects until replacement is complete.
            }
            auto snap=entity_stream.snapshot();
            std::shared_ptr<const EntitySnapshot> objects=snap.empty()?empty_entities:std::make_shared<const EntitySnapshot>(std::move(snap));
            bool geometry_changed=objects->size()!=published_entities->size();
            if(!geometry_changed)for(std::size_t i=0;i<objects->size();++i) {
                if((*objects)[i]->id()!=(*published_entities)[i]->id() || (*objects)[i]->revision()!=(*published_entities)[i]->revision()) {geometry_changed=true;break;}
            }
            if(geometry_changed && sky_supported)for(auto c:cached_sky_keys())queue_sky(c);
            const bool had_pending=!pending_chunks.empty() || !pending_sky.empty();
            const auto now=Clock::now();
            const bool due=force_publish || (had_pending && geometry_changed) || !snapshot_published || now-last_snapshot>=std::chrono::milliseconds(8);
            std::shared_ptr<const Cache> next_cache;
            std::uint64_t next_gen=0;
            {
                std::lock_guard clock_guard(cache_mutex_);
                for(const auto& [coord,chunk]:pending_chunks) {
                    if(chunks.contains(coord) && (force_publish || !chunk_has_optimistic_edit_locked(coord))) {
                        live_cache_.set(coord,chunk);
                        ++cache_generation_;
                    }
                }
                for(const auto& [coord,sky]:pending_sky) {
                    if(chunks.contains(sky.chunk)) {
                        if(force_publish || !chunk_has_optimistic_edit_locked(sky.chunk)) {
                            live_cache_.set_sky(coord,sky.column);
                            ++cache_generation_;
                        }
                        if(sky_supported && (geometry_changed || sky.dirty))queue_sky(coord);
                    }
                }
                if(cache_generation_!=snapshot_generation_ && due) {
                    next_cache=std::make_shared<const Cache>(live_cache_);
                    snapshot_generation_=cache_generation_;
                    next_gen=snapshot_generation_;
                    last_snapshot=now;
                    snapshot_published=!next_cache->empty();
                }
            }
            if(had_pending) {pending_chunks.clear();pending_sky.clear();}
            std::shared_ptr<const LodEditSnapshot> next_edits;
            const bool update_edits=(lod_edits_dirty && due);
            if(update_edits) {next_edits=build_lod_edits();lod_edits_dirty=false;last_snapshot=now;}
            published_entities=objects;
            std::lock_guard lock(mutex_);
            entities_ready_=true;
            if(next_cache && next_gen>published_gen_) {published_gen_=next_gen;snapshot_=std::move(next_cache);}
            if(update_edits)lod_edits_=std::move(next_edits);
            entities_=std::move(objects);
        };
        std::uint64_t world_revision=0; bool revision_seen=false;
        constexpr std::int64_t kUnsetCoord=std::numeric_limits<std::int64_t>::max();
        Vec3 scan_centre{kUnsetCoord,kUnsetCoord,kUnsetCoord}; int scan_radius=-1; std::shared_ptr<const ChunkOrderView> order;
        std::size_t cursor=0, near_cursor=0, frontier_cursor=0;
        std::deque<Vec3> refresh;
        std::vector<Vec3> frontier;
        std::vector<std::shared_ptr<const CachedChunk>> uniform_vec(max_material+1u);
        std::unordered_map<int,std::shared_ptr<const CachedChunk>> uniform_extra;
        auto get_uniform=[&](int mv) -> std::shared_ptr<const CachedChunk> {
            if(mv>=0 && mv<=int(max_voxel_id_limit)) {
                if(static_cast<std::size_t>(mv)>=uniform_vec.size()) uniform_vec.resize(static_cast<std::size_t>(mv)+1u);
                auto& slot=uniform_vec[static_cast<std::size_t>(mv)];
                if(!slot) {
                    auto c=std::make_shared<CachedChunk>();
                    c->blocks.fill(static_cast<Voxel>(mv));
                    c->empty=(mv==0);
                    c->uniform=mv;
                    if(mv>=int(red_lamp) && mv<=int(blue_lamp)) c->index_lamps();
                    slot=std::move(c);
                }
                return slot;
            }
            auto& slot=uniform_extra[mv];
            if(!slot) {
                auto c=std::make_shared<CachedChunk>();
                c->blocks.fill(static_cast<Voxel>(mv));
                c->empty=(mv==0);
                c->uniform=mv;
                const Voxel base=material_of(static_cast<Voxel>(mv));
                if(base>=red_lamp && base<=blue_lamp) c->index_lamps();
                slot=std::move(c);
            }
            return slot;
        };
        for (int i=0;i<=max_material;++i) (void)get_uniform(i);
        auto last_vitals=Clock::time_point{};
        while (running_) {
            if(survival_world && Clock::now()-last_vitals>=std::chrono::seconds(1)) {
                SurvivalState current;std::uint64_t sequence=0;bool needs_send=false;
                {
                    std::lock_guard lock(mutex_);
                    current=pending_vitals_;sequence=vitals_sequence_;needs_send=sequence>vitals_sent_;
                }
                if(needs_send) {
                    std::ostringstream out;out<<std::setprecision(17)<<"VITALS_SET "<<current.stats.hp<<' '<<current.stats.stamina<<' '<<current.stats.oxygen<<' '<<(current.stats.dead?1:0);
                    if(!request(out.str(),response) || response!="OK") {fail("VITALS ERROR");break;}
                    {std::lock_guard lock(mutex_);vitals_sent_=std::max(vitals_sent_,sequence);}
                    wake_cv_.notify_all();
                }
                last_vitals=Clock::now();
            }
            publish_cache_snapshot(false);
            if(social_available && Clock::now()-last_social>=std::chrono::milliseconds(500)) {
                auto begin=Clock::now();
                if(!request("SOCIAL_POLL "+std::to_string(social_cursor)+" "+std::to_string(social_ping),response)) {fail("CONNECTION LOST");break;}
                if(response=="ERR command") {social_available=false;std::lock_guard lock(mutex_);social_status_=0;outgoing_chat_.clear();}
                else {
                    SocialSnapshot social;
                    if(!parse_social_poll(response,social_cursor,social)) {fail("SOCIAL PROTOCOL ERROR");break;}
                    bool list_changed=logged_social_players.size()!=social.players.size();
                    if(!list_changed)for(std::size_t i=0;i<social.players.size();++i)if(logged_social_players[i].id!=social.players[i].id || logged_social_players[i].nickname!=social.players[i].nickname) {list_changed=true;break;}
                    if(list_changed && log_) {
                        log_->write("player_list_changed",{{"count",std::to_string(social.players.size())}});
                        for(const auto& p:social.players)log_->write("player_present",{{"id",std::to_string(p.id)},{"nickname",p.nickname},{"ping_ms",std::to_string(p.ping)}});
                    }
                    logged_social_players=social.players;
                    if(log_)for(const auto& msg:social.messages)log_->write("chat_received",{{"player_id",std::to_string(msg.id)},{"nickname",msg.nickname},{"text",msg.text},{"sequence",std::to_string(msg.sequence)}});
                    social_cursor=social.cursor;
                    social_ping=local_?0:static_cast<int>(std::clamp<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-begin).count(),0,60000));
                    std::lock_guard lock(mutex_);social_status_=1;social_players_=std::move(social.players);
                    if(social.reset) {social_messages_.clear();message_="CHAT HISTORY MISSED MESSAGES";}
                    for(auto& msg:social.messages) {social_messages_.push_back(std::move(msg));if(social_messages_.size()>social_history)social_messages_.pop_front();}
                }
                last_social=Clock::now();
            }
            if(social_available && Clock::now()-last_chat_send>=std::chrono::milliseconds(550)) {
                std::string text;{std::lock_guard lock(mutex_);if(!outgoing_chat_.empty()) {text=std::move(outgoing_chat_.front());outgoing_chat_.pop_front();}}
                if(!text.empty()) {
                    if(!request("SOCIAL_CHAT "+social_hex(text),response)) {fail("CONNECTION LOST");break;}
                    if(!response.starts_with("OK ")) {std::lock_guard lock(mutex_);message_="CHAT SEND FAILED";}
                    last_chat_send=Clock::now();last_social=Clock::time_point{};
                }
            }
            // Align staggered periodic polls without waiting: one may run up to
            // 50 ms early, but neither an entity refresh nor a page is delayed.
            auto format_state_args=[&]() {
                Point pos; double yaw=0,pitch=0,vx=0,vy=0,vz=0; std::uint32_t flags=0;
                {
                    std::lock_guard lock(mutex_);
                    pos=position_; yaw=yaw_; pitch=pitch_;
                    vx=vx_; vy=vy_; vz=vz_; flags=anim_flags_;
                }
                char buf[384];
                char* p=buf;
                auto push_d=[&](double val,int prec) {
                    *p++=' ';
                    auto [next,ec]=std::to_chars(p,buf+sizeof(buf),val,std::chars_format::general,prec);
                    if(ec==std::errc{}) p=next;
                    else *p++='0';
                };
                if(!rigid6d_mode) {
                    push_d(pos.x,9); push_d(pos.y,9); push_d(pos.z,9);
                    return std::string(buf,static_cast<std::size_t>(p-buf));
                }
                push_d(pos.x,9); push_d(pos.y,9); push_d(pos.z,9);
                push_d(yaw,9); push_d(pitch,9);
                push_d(vx,9); push_d(vy,9); push_d(vz,9);
                *p++=' ';
                p=std::to_chars(p,buf+sizeof(buf),flags).ptr;
                return std::string(buf,static_cast<std::size_t>(p-buf));
            };
            const auto entity_period=rigid6d_mode?std::chrono::milliseconds(20):std::chrono::milliseconds(100);
            const auto state_period=rigid6d_mode?std::chrono::milliseconds(20):std::chrono::milliseconds(100);
            const auto now=Clock::now();
            const bool entity_due=entity_stream.refresh_needed() || now-last_entities>=entity_period;
            const bool state_due=now-last_state>=state_period;
            if(state_entity_supported && (state_due || (entity_due && now-last_state>=(rigid6d_mode?std::chrono::milliseconds(16):std::chrono::milliseconds(50))))) {
                auto args=format_state_args();
                if(!request("STATE_ENTITY"+args,response)) {fail("CONNECTION LOST");break;}
                if(response=="ERR command" || response=="ERR capacity")state_entity_supported=false;
                else {
                    auto separator=response.find(" | ");std::vector<RemotePlayer> others;
                    if(!response.starts_with("P ") || separator==std::string::npos || response.find(" | ",separator+3)!=std::string::npos ||
                       !parse_player_state(response.substr(2,separator-2),id,others) ||
                       !entity_stream.apply_list(response.substr(separator+3))) {fail("STATE ENTITY ERROR");break;}
                    {std::lock_guard lock(mutex_);players_=std::move(others);}
                    publish_entities();last_state=last_entities=Clock::now();
                }
            }
            if(entity_mode && (entity_stream.refresh_needed() || Clock::now()-last_entities>=entity_period)) {
                if(!request("ENTITY_LIST",response) || !entity_stream.apply_list(response)) {fail("ENTITY LIST ERROR");break;}
                publish_entities();last_entities=Clock::now();
            }
            if(entity_mode) {
                bool page_failed=false;
                const int page_burst=rigid6d_mode?16:4;
                for(int pi=0;pi<page_burst;++pi) {
                    if(pi>0 && Clock::now()-last_state>=state_period)break;
                    auto cmd=entity_stream.next_page();
                    if(!cmd)break;
                    if(!request(*cmd,response) || !entity_stream.apply_page(response)) {page_failed=true;break;}
                    publish_entities();
                }
                if(page_failed) {fail("ENTITY PAGE ERROR");break;}
            }
            if (Clock::now()-last_revision_check >= std::chrono::milliseconds(500)) {
                if (!revision_seen) {
                    if (!request("REVISION",response) || !response.starts_with("OK ")) { fail("REVISION ERROR"); break; }
                    auto [end,ec]=std::from_chars(response.data()+3,response.data()+response.size(),world_revision);
                    if(ec!=std::errc{} || end!=response.data()+response.size()) { fail("REVISION ERROR"); break; }
                    revision_seen=true;
                } else {
                    if (!request("CHANGES "+std::to_string(world_revision),response)) { fail("REVISION ERROR"); break; }
                    std::istringstream changes(response); std::string tag,extra; std::uint64_t next=0;
                    if (!(changes>>tag>>next) || next<world_revision) { fail("REVISION ERROR"); break; }
                    if(tag=="RESET") {
                        if(changes>>extra) { fail("REVISION ERROR"); break; }
                        if(sky_supported)for(auto c:cached_sky_keys())queue_sky(c);
                        for(auto& [coord,sky]:pending_sky)sky.dirty=true;
                        std::vector<Vec3> reset_list;
                        reset_list.reserve(chunks.size());
                        for(auto& [coord,entry]:chunks) if(entry.updated!=Clock::time_point{}) { entry.updated=Clock::time_point{}; reset_list.push_back(coord); }
                        std::sort(reset_list.begin(),reset_list.end(),[&](Vec3 a,Vec3 b){
                            const auto ax=a.x-scan_centre.x,ay=a.y-scan_centre.y,az=a.z-scan_centre.z;
                            const auto bx=b.x-scan_centre.x,by=b.y-scan_centre.y,bz=b.z-scan_centre.z;
                            return (ax*ax+ay*ay*3+az*az)<(bx*bx+by*by*3+bz*bz);
                        });
                        for(auto c:reset_list) refresh.push_back(c);
                    } else if(tag=="OK") {
                        unsigned count=0; if(!(changes>>count) || count>change_history_limit) { fail("REVISION ERROR"); break; }
                        std::vector<Vec3> changed; changed.reserve(count); bool valid=true;
                        for(unsigned i=0;i<count;++i) { Vec3 c; if(!(changes>>c.x>>c.y>>c.z) || !valid_chunk_position(c)) { valid=false; break; } changed.push_back(c); }
                        if(!valid || (changes>>extra)) { fail("REVISION ERROR"); break; }
                        for(auto c:changed) { if(sky_supported && has_cached_sky(c))queue_sky(c); auto sky=pending_sky.find({c.x,0,c.z});if(sky!=pending_sky.end())sky->second.dirty=true; auto it=chunks.find(c); if(it!=chunks.end() && it->second.updated!=Clock::time_point{}) { it->second.updated=Clock::time_point{}; refresh.push_back(c); } }
                    } else { fail("REVISION ERROR"); break; }
                    world_revision=next;
                }
                last_revision_check=Clock::now();
                { std::lock_guard lock(mutex_); ++stats_.revision_checks; }
            }
            if (Clock::now()-last_state >= state_period) {
                auto state="STATE"+format_state_args();
                if (!request(state,response)) { fail("CONNECTION LOST"); break; }
                std::vector<RemotePlayer> others;
                if(!parse_player_state(response,id,others)) {fail("STATE ERROR");break;}
                { std::lock_guard lock(mutex_); players_=std::move(others); }
                last_state=Clock::now();
            }
            if(!sky_refresh.empty()) {
                auto c=sky_refresh.front();sky_refresh.pop_front();sky_queued.erase(c);
                if(!refresh_sky(c)) {fail("SKY ERROR");break;}
            }
            Vec3 current_centre; int current_radius;
            { std::lock_guard lock(mutex_); current_centre=centre_; current_radius=radius_; }
            if (!(scan_centre==current_centre) || scan_radius!=current_radius) {
                auto old_centre=scan_centre; int old_radius=scan_radius;
                const bool prev_scan_complete=(order && cursor>=order->size());
                scan_centre=current_centre; scan_radius=current_radius;
                order=std::make_shared<const ChunkOrderView>(scan_centre,scan_radius,true);
                near_cursor=0;
                const auto step_manhattan = std::abs(scan_centre.x-old_centre.x) +
                                            std::abs(scan_centre.y-old_centre.y) +
                                            std::abs(scan_centre.z-old_centre.z);
                if(old_radius==scan_radius && step_manhattan>0 && step_manhattan<=4 && prev_scan_complete) {
                    // Compact any remaining frontier items and append only the newly entered
                    // boundary slab sorted near-first, so crossing a chunk boundary streams
                    // the outer native ring immediately without re-scanning 30k loaded chunks!
                    std::vector<Vec3> next_frontier;
                    next_frontier.reserve(std::size_t(scan_radius*2+1)*std::size_t(scan_radius*2+1)*2u);
                    for(std::size_t fi=frontier_cursor;fi<frontier.size();++fi) {
                        const Vec3 fc=frontier[fi];
                        if(std::abs(fc.x-scan_centre.x)<=scan_radius &&
                           std::abs(fc.y-scan_centre.y)<=scan_radius &&
                           std::abs(fc.z-scan_centre.z)<=scan_radius) {
                            auto it=chunks.find(fc);
                            if(it==chunks.end() || it->second.updated==Clock::time_point{}) next_frontier.push_back(fc);
                        }
                    }
                    const std::int64_t x0=std::max<std::int64_t>(-world_chunks/2, scan_centre.x-scan_radius);
                    const std::int64_t x1=std::min<std::int64_t>(world_chunks/2-1, scan_centre.x+scan_radius);
                    const std::int64_t y0=std::max<std::int64_t>(-vertical_chunk_limit, scan_centre.y-scan_radius);
                    const std::int64_t y1=std::min<std::int64_t>(vertical_chunk_limit-1, scan_centre.y+scan_radius);
                    const std::int64_t z0=std::max<std::int64_t>(-world_chunks/2, scan_centre.z-scan_radius);
                    const std::int64_t z1=std::min<std::int64_t>(world_chunks/2-1, scan_centre.z+scan_radius);
                    const std::size_t sort_start=next_frontier.size();
                    for(std::int64_t cy=y0;cy<=y1;++cy) {
                        const bool y_old=(std::abs(cy-old_centre.y)<=old_radius);
                        for(std::int64_t cz=z0;cz<=z1;++cz) {
                            const bool yz_old=y_old && (std::abs(cz-old_centre.z)<=old_radius);
                            for(std::int64_t cx=x0;cx<=x1;++cx) {
                                if(yz_old && std::abs(cx-old_centre.x)<=old_radius) continue;
                                const Vec3 nc{cx,cy,cz};
                                auto it=chunks.find(nc);
                                if(it==chunks.end() || it->second.updated==Clock::time_point{}) next_frontier.push_back(nc);
                            }
                        }
                    }
                    std::sort(next_frontier.begin()+static_cast<std::ptrdiff_t>(sort_start),next_frontier.end(),
                        [&](Vec3 a,Vec3 b) {
                            const auto ax=a.x-scan_centre.x, ay=a.y-scan_centre.y, az=a.z-scan_centre.z;
                            const auto bx=b.x-scan_centre.x, by=b.y-scan_centre.y, bz=b.z-scan_centre.z;
                            const auto da=ax*ax+ay*ay*3+az*az;
                            const auto db=bx*bx+by*by*3+bz*bz;
                            if(da!=db) return da<db;
                            return std::tie(a.x,a.y,a.z)<std::tie(b.x,b.y,b.z);
                        });
                    frontier=std::move(next_frontier);
                    frontier_cursor=0;
                    cursor=order->size();
                } else {
                    frontier.clear();
                    frontier_cursor=0;
                    cursor=0;
                }
                { std::lock_guard lock(mutex_); order_snapshot_=order; }
                // Drop out-of-range refresh & sky_refresh items so flying away after heavy destruction
                // never stalls streaming of newly entered terrain chunks!
                std::erase_if(refresh,[&](Vec3 c){
                    return std::abs(c.x-scan_centre.x)>scan_radius ||
                           std::abs(c.y-scan_centre.y)>scan_radius ||
                           std::abs(c.z-scan_centre.z)>scan_radius;
                });
                {
                    std::lock_guard clock_guard(cache_mutex_);
                    prune_cached_chunks(chunks,old_centre,old_radius,scan_centre,scan_radius,[&](Vec3 c) {
                        live_cache_.set(c,{});
                        pending_chunks.erase(c);
                        auto sky=pending_sky.find({c.x,0,c.z});
                        if(sky!=pending_sky.end() && sky->second.chunk==c)pending_sky.erase(sky);
                        ++cache_generation_;
                    });
                }
                publish_cache_snapshot(false);
            }
            const int scan_budget = local_ ? 32768 : 4096;
            const std::size_t near_core_window = 256u;
            const std::size_t near_window = 1536u;
            auto pull_next_missing = [&](Vec3& out_t) -> bool {
                int scanned=0;
                // 1) Immediate core around the player (radius ~3 chunks) ALWAYS streams first when flying fast!
                const std::size_t core_limit=std::min<std::size_t>(order->size(),near_core_window);
                while (near_cursor<core_limit && scanned++<scan_budget) {
                    out_t=(*order)[near_cursor++];
                    auto it=chunks.find(out_t);
                    if(it==chunks.end() || it->second.updated==Clock::time_point{}) return true;
                }
                // 2) Server-reported dirty chunks (`CHANGES`), pruned to active view
                while (!refresh.empty()) {
                    out_t=refresh.front(); refresh.pop_front();
                    if(std::abs(out_t.x-scan_centre.x)>scan_radius ||
                       std::abs(out_t.y-scan_centre.y)>scan_radius ||
                       std::abs(out_t.z-scan_centre.z)>scan_radius) continue;
                    auto it=chunks.find(out_t);
                    if(it!=chunks.end() && it->second.updated==Clock::time_point{}) return true;
                }
                const std::size_t near_limit=std::min<std::size_t>(order->size(),near_window);
                while (near_cursor<near_limit && scanned++<scan_budget) {
                    out_t=(*order)[near_cursor++];
                    auto it=chunks.find(out_t);
                    if(it==chunks.end() || it->second.updated==Clock::time_point{}) return true;
                }
                while (frontier_cursor<frontier.size() && scanned++<scan_budget) {
                    out_t=frontier[frontier_cursor++];
                    if(std::abs(out_t.x-scan_centre.x)>scan_radius ||
                       std::abs(out_t.y-scan_centre.y)>scan_radius ||
                       std::abs(out_t.z-scan_centre.z)>scan_radius) continue;
                    auto it=chunks.find(out_t);
                    if(it==chunks.end() || it->second.updated==Clock::time_point{}) return true;
                }
                if(frontier_cursor>=frontier.size() && !frontier.empty()) { frontier.clear(); frontier_cursor=0; }
                if(cursor<near_cursor) cursor=near_cursor;
                while (cursor<order->size() && scanned++<scan_budget) {
                    out_t=(*order)[cursor++];
                    auto it=chunks.find(out_t);
                    if(it==chunks.end() || it->second.updated==Clock::time_point{}) return true;
                }
                return false;
            };
            Vec3 target{}; int edit_radius=0; Voxel edit_material=air; std::uint64_t edit_entity=0,edit_revision=0,edit_seq=0; bool have=false, editing=false, scan_pending=false;
            {
                std::lock_guard lock(mutex_);
                if (!edits_.empty()) {
                    target=edits_.front().position; edit_radius=edits_.front().radius; edit_material=edits_.front().material;
                    edit_entity=edits_.front().entity_id; edit_revision=edits_.front().entity_revision; edit_seq=edits_.front().seq;
                    edits_.pop_front(); have=true; editing=true;
                }
            }
            if (!editing) {
                have=pull_next_missing(target);
                scan_pending=(near_cursor<std::min<std::size_t>(order->size(),near_window)) ||
                             (frontier_cursor<frontier.size()) ||
                             (cursor<order->size());
            }
            if (!have) {
                publish_cache_snapshot(!scan_pending);
                const bool entity_pages_pending=entity_mode && !entity_stream.complete();
                if(!scan_pending && !entity_pages_pending) {
                    auto wait=rigid6d_mode?std::chrono::milliseconds(8):std::chrono::milliseconds(15);
                    {
                        std::lock_guard clock_guard(cache_mutex_);
                        if(cache_generation_!=snapshot_generation_) {
                            auto rem=std::chrono::duration_cast<std::chrono::milliseconds>(last_snapshot+std::chrono::milliseconds(8)-Clock::now());
                            if(rem<wait)wait=std::max(std::chrono::milliseconds(1),rem);
                        }
                    }
                    std::unique_lock lock(mutex_);
                    wake_cv_.wait_for(lock,wait,[&] {
                        return !running_ || !edits_.empty() || !(centre_==scan_centre) || radius_!=scan_radius || !outgoing_chat_.empty();
                    });
                }
                continue;
            }
            std::vector<Vec3> edit_sync_chunks;
            if (editing) {
                const int clamped_er = std::clamp(edit_radius, 0, max_brush_radius);
                auto cmd = edit_entity
                    ? "ENTITY_BREAK " + std::to_string(edit_entity) + " " + std::to_string(edit_revision) + " " +
                          std::to_string(target.x) + " " + std::to_string(target.y) + " " + std::to_string(target.z) + " " +
                          std::to_string(clamped_er)
                    : (edit_material == air
                          ? ("BREAK " + std::to_string(target.x) + " " + std::to_string(target.y) + " " +
                             std::to_string(target.z) + " " + std::to_string(clamped_er))
                          : ("PLACE " + std::to_string(target.x) + " " + std::to_string(target.y) + " " +
                             std::to_string(target.z) + " " + std::to_string(int(edit_material)) +
                             (clamped_er > 0 ? (" " + std::to_string(clamped_er)) : "")));
                if (!request(cmd,response)) { fail("CONNECTION LOST"); break; }
                if(entity_mode) last_entities=Clock::time_point{};
                if(!edit_entity) {
                    {
                        std::lock_guard clock_guard(cache_mutex_);
                        std::erase_if(optimistic_edits_,[&](const ActiveOptimisticEdit& oe){return oe.seq==edit_seq;});
                    }
                    const int er = clamped_er;
                    const Vec3 lo_v{std::max<std::int64_t>(-coordinate_limit, target.x-er),
                                    std::max<std::int64_t>(-vertical_coordinate_limit, target.y-er),
                                    std::max<std::int64_t>(-coordinate_limit, target.z-er)};
                    const Vec3 hi_v{std::min<std::int64_t>(coordinate_limit-1, target.x+er),
                                    std::min<std::int64_t>(vertical_coordinate_limit-1, target.y+er),
                                    std::min<std::int64_t>(coordinate_limit-1, target.z+er)};
                    if(lo_v.x<=hi_v.x && lo_v.y<=hi_v.y && lo_v.z<=hi_v.z) {
                        const Vec3 min_c=address_of(lo_v).chunk, max_c=address_of(hi_v).chunk;
                        for(std::int64_t cy=min_c.y; cy<=max_c.y; ++cy)
                            for(std::int64_t cz=min_c.z; cz<=max_c.z; ++cz)
                                for(std::int64_t cx=min_c.x; cx<=max_c.x; ++cx)
                                    if(valid_chunk_position({cx,cy,cz})) edit_sync_chunks.push_back({cx,cy,cz});
                    }
                }
                const bool edit_ok=(response=="OK" || response.starts_with("OK "));
                if (!edit_ok) {
                    std::lock_guard lock(mutex_);
                    if(response=="ERR forbidden") message_="READ ONLY - EDIT DENIED";
                    else if(response=="ERR rate") message_="EDIT RATE LIMITED - TRY AGAIN";
                    else if(response=="ERR capacity") message_="EDIT BLOCKED - WORLD OR BODY LIMIT";
                    else if(response=="ERR moving") message_="EDIT BLOCKED - ROTATED BODY";
                    else message_="EDIT FAILED - SERVER ERROR";
                    if(edit_entity || edit_sync_chunks.empty()) continue;
                } else {
                    { std::lock_guard lock(mutex_); message_="CONNECTED"; }
                    if(edit_entity) continue;
                }
                if(edit_sync_chunks.empty()) edit_sync_chunks.push_back(address_of(target).chunk);
                target=edit_sync_chunks.front();
            }

            // Fast batched in-process chunk streaming & immediate multi-chunk edit reconciliation:
            if (local_ && entity_mode && local_->batch_supported()) {
                const std::size_t target_batch_cap = (chunks.size() < 128) ? 96u : ((chunks.size() < 1024) ? 160u : 256u);
                LocalChunkBatchRequest batch_req;
                batch_req.items.reserve(editing ? edit_sync_chunks.size() : target_batch_cap);
                std::unordered_set<Vec3,Vec3Hash> batch_sky_cols;
                batch_sky_cols.reserve(editing ? edit_sync_chunks.size() : target_batch_cap);
                if (editing) {
                    for(Vec3 ec:edit_sync_chunks) {
                        const Vec3 skey{ec.x,0,ec.z};
                        const bool need_sky=sky_supported && batch_sky_cols.insert(skey).second;
                        batch_req.items.push_back({ec,-1,need_sky});
                    }
                } else {
                    std::vector<Vec3> batch_coords;
                    batch_coords.reserve(target_batch_cap);
                    batch_coords.push_back(target);
                    while(batch_coords.size()<target_batch_cap) {
                        if((batch_coords.size()&31u)==0u) {
                            bool urgent_interrupt=false;
                            {
                                std::lock_guard lock(mutex_);
                                const auto jump = std::abs(centre_.x-scan_centre.x) +
                                                  std::abs(centre_.y-scan_centre.y) +
                                                  std::abs(centre_.z-scan_centre.z);
                                urgent_interrupt=!edits_.empty() || radius_!=scan_radius || jump>4;
                            }
                            if(urgent_interrupt) break;
                        }
                        Vec3 next_t{};
                        if(!pull_next_missing(next_t)) break;
                        batch_coords.push_back(next_t);
                    }
                    {
                        // Single cache_mutex_ lock for all 128 chunks instead of 128 separate lock/unlock cycles!
                        std::lock_guard clock_guard(cache_mutex_);
                        for(Vec3 t:batch_coords) {
                            const Vec3 skey{t.x,0,t.z};
                            const bool need_sky=sky_supported && live_cache_.sky_column(t)==nullptr &&
                                                !pending_sky.contains(skey) && batch_sky_cols.insert(skey).second;
                            std::int64_t kn=-1;
                            if(auto it=chunks.find(t); it!=chunks.end()) kn=it->second.revision;
                            batch_req.items.push_back({t,kn,need_sky});
                        }
                    }
                }

                LocalChunkBatchReply batch_rep;
                if(!local_->request_chunks_batch(batch_req,batch_rep)) {fail("CHUNK ERROR");break;}
                if(!batch_rep.error.empty() || batch_rep.items.size()!=batch_req.items.size() ||
                   !entity_stream.apply_list(batch_rep.entities)) {fail("CHUNK ERROR");break;}
                last_entities=Clock::now();

                const auto batch_now=Clock::now();
                std::size_t batch_same=0, batch_full=0;
                bool batch_bad=false;
                for(std::size_t bi=0; bi<batch_req.items.size(); ++bi) {
                    const auto& req_i=batch_req.items[bi];
                    auto& rep_i=batch_rep.items[bi];
                    if(log_ && log_->active()) {
                        log_->local_chunk_snapshot("client",req_i.coord.x,req_i.coord.y,req_i.coord.z,
                            req_i.known,rep_i.revision,
                            rep_i.error.empty()?(rep_i.same?"same":"ok"):rep_i.error,req_i.sky);
                    }
                    if(!rep_i.error.empty() || rep_i.revision<0 ||
                       (rep_i.same && (req_i.known<0 || rep_i.revision!=req_i.known)) ||
                       (!rep_i.same && ((rep_i.uniform<0 && !rep_i.chunk) || (rep_i.uniform>=0 && !valid_stream_voxel(rep_i.uniform)) || (rep_i.uniform>=0 && rep_i.chunk))) ||
                       (req_i.sky && !rep_i.sky)) {
                        batch_bad=true; break;
                    }
                    if(rep_i.sky) {
                        auto column=std::make_shared<SkyColumn>();
                        column->heights=rep_i.sky->all; column->solid=rep_i.sky->solid; column->filtered=true;
                        pending_sky[{req_i.coord.x,0,req_i.coord.z}]={req_i.coord,std::move(column)};
                    }
                    if(rep_i.same) {
                        if(auto it=chunks.find(req_i.coord); it!=chunks.end()) it->second.updated=batch_now;
                        ++batch_same;
                        continue;
                    }
                    std::shared_ptr<const CachedChunk> cptr = rep_i.uniform>=0
                        ? get_uniform(rep_i.uniform)
                        : std::move(rep_i.chunk);
                    if(rep_i.revision>0) {
                        auto& slot=edited_chunks[req_i.coord];
                        if(slot.second!=static_cast<std::uint64_t>(rep_i.revision) || slot.first!=cptr) {
                            slot={cptr,static_cast<std::uint64_t>(rep_i.revision)};
                            lod_edits_dirty=true;
                        }
                        if(edited_chunks.size()>4096) {
                            auto farthest=edited_chunks.begin();
                            double best_d2=-1.0;
                            for(auto it=edited_chunks.begin();it!=edited_chunks.end();++it) {
                                const double dx=double(it->first.x-scan_centre.x),dy=double(it->first.y-scan_centre.y),dz=double(it->first.z-scan_centre.z);
                                const double d2=dx*dx+dy*dy+dz*dz;
                                if(d2>best_d2) {best_d2=d2;farthest=it;}
                            }
                            edited_chunks.erase(farthest);
                        }
                    } else if(edited_chunks.erase(req_i.coord)>0) {
                        lod_edits_dirty=true;
                    }
                    chunks[req_i.coord]={cptr,batch_now,rep_i.revision};
                    pending_chunks[req_i.coord]=std::move(cptr);
                    ++batch_full;
                }
                if(batch_bad) {fail("CHUNK ERROR");break;}
                if(batch_same || batch_full) {
                    std::lock_guard lock(mutex_);
                    stats_.unchanged_chunks += batch_same;
                    stats_.full_chunks += batch_full;
                }
                publish_entities(editing);
                continue;
            }

            if(editing && edit_sync_chunks.size()>1) {
                for(std::size_t ei=1; ei<edit_sync_chunks.size(); ++ei) {
                    const Vec3 ec=edit_sync_chunks[ei];
                    if(auto it=chunks.find(ec); it!=chunks.end()) it->second.updated=Clock::time_point{};
                    refresh.push_front(ec);
                    if(sky_supported) queue_sky(ec);
                }
            }
            const bool missing_sky=sky_supported && (editing || !has_cached_sky(target));

            // Fast 8-way TCP pipelining for non-TLS remote streaming:
            // Commands 0..N-2 use compact CHUNK_PACK and the final command N-1 uses CHUNK_ENTITY
            // so ENTITY_LIST is serialized & transmitted once per burst AFTER all chunk reads!
            if (!editing && !local_ && !tls && entity_mode && chunk_entity_confirmed && !missing_sky) {
                struct PipeItem { Vec3 coord; std::int64_t known; };
                std::vector<PipeItem> pipe_items;
                pipe_items.reserve(8);
                auto add_pipe=[&](Vec3 t) {
                    std::int64_t kn=-1;
                    if(auto it=chunks.find(t); it!=chunks.end()) kn=it->second.revision;
                    pipe_items.push_back({t,kn});
                };
                add_pipe(target);
                {
                    bool edits_waiting=false;
                    {
                        std::lock_guard lock(mutex_);
                        edits_waiting=!edits_.empty() || !(centre_==scan_centre) || radius_!=scan_radius;
                    }
                    if(!edits_waiting && refresh.empty() && Clock::now()-last_state<state_period) {
                        std::lock_guard clock_guard(cache_mutex_);
                        while(pipe_items.size()<8 && cursor<order->size()) {
                            const Vec3 cand=(*order)[cursor];
                            if(sky_supported && live_cache_.sky_column(cand)==nullptr) break;
                            ++cursor;
                            auto it=chunks.find(cand);
                            if(it!=chunks.end() && it->second.updated!=Clock::time_point{}) continue;
                            add_pipe(cand);
                        }
                    }
                }
                if(pipe_items.size()>=2) {
                    std::vector<std::string> pipe_cmds;
                    pipe_cmds.reserve(pipe_items.size());
                    for(std::size_t pi=0; pi<pipe_items.size(); ++pi) {
                        const auto& it=pipe_items[pi];
                        const bool with_ent=(pi+1==pipe_items.size());
                        pipe_cmds.push_back(std::string(with_ent?"CHUNK_ENTITY ":"CHUNK_PACK ")+
                            std::to_string(it.coord.x)+" "+std::to_string(it.coord.y)+" "+
                            std::to_string(it.coord.z)+" "+std::to_string(it.known));
                    }
                    std::vector<std::string> pipe_reps;
                    if(!request_pipeline(pipe_cmds,pipe_reps)) {fail("CHUNK ERROR");break;}
                    const auto pipe_now=Clock::now();
                    std::size_t pipe_same=0, pipe_full=0;
                    bool pipe_bad=false;
                    for(std::size_t pi=0; pi<pipe_items.size(); ++pi) {
                        const auto& pitem=pipe_items[pi];
                        const std::string& rep_line=pipe_reps[pi];
                        const bool with_ent=(pi+1==pipe_items.size());
                        std::string_view body=rep_line;
                        if(with_ent) {
                            auto separator=rep_line.find(" | ");
                            if(!rep_line.starts_with("C ") || separator==std::string::npos ||
                               !entity_stream.apply_list(rep_line.substr(separator+3))) {
                                pipe_bad=true; break;
                            }
                            last_entities=pipe_now;
                            body=std::string_view(rep_line).substr(2,separator-2);
                        }
                        if(body=="SAME") {
                            if(pitem.known<0) {pipe_bad=true;break;}
                            if(auto it=chunks.find(pitem.coord); it!=chunks.end()) it->second.updated=pipe_now;
                            ++pipe_same;
                            continue;
                        }
                        auto sep=body.find(' ',3);
                        std::int64_t rev=-1;
                        if(body.substr(0,3)!="OK " || sep==std::string_view::npos) {pipe_bad=true;break;}
                        auto [end,ec]=std::from_chars(body.data()+3,body.data()+sep,rev);
                        if(ec!=std::errc{} || end!=body.data()+sep || rev<0) {pipe_bad=true;break;}
                        std::string_view payload=body.substr(sep+1);
                        std::shared_ptr<const CachedChunk> cptr;
                        if(payload.starts_with("U ")) {
                            int mat=-1;
                            auto [em,err]=std::from_chars(payload.data()+2,payload.data()+payload.size(),mat);
                            if(err!=std::errc{} || em!=payload.data()+payload.size() || !valid_stream_voxel(mat)) {pipe_bad=true;break;}
                            cptr=get_uniform(mat);
                        } else {
                            auto dense=decode_dense_hex_chunk(payload);
                            if(!dense) {pipe_bad=true;break;}
                            cptr=std::move(dense);
                        }
                        if(rev>0) {
                            auto& slot=edited_chunks[pitem.coord];
                            if(slot.second!=static_cast<std::uint64_t>(rev) || slot.first!=cptr) {
                                slot={cptr,static_cast<std::uint64_t>(rev)};
                                lod_edits_dirty=true;
                            }
                        } else if(edited_chunks.erase(pitem.coord)>0) {
                            lod_edits_dirty=true;
                        }
                        chunks[pitem.coord]={cptr,pipe_now,rev};
                        pending_chunks[pitem.coord]=std::move(cptr);
                        ++pipe_full;
                    }
                    if(pipe_bad) {fail("CHUNK ERROR");break;}
                    if(pipe_same || pipe_full) {
                        std::lock_guard lock(mutex_);
                        stats_.unchanged_chunks += pipe_same;
                        stats_.full_chunks += pipe_full;
                    }
                    publish_entities();
                    continue;
                }
            }

            std::int64_t known=-1;
            if (auto it=chunks.find(target); it!=chunks.end()) known=it->second.revision;
            std::string args;
            if(!local_ || !entity_mode)args=" "+std::to_string(target.x)+" "+std::to_string(target.y)+" "+std::to_string(target.z)+" "+std::to_string(known);
            bool bundled=false,direct=false;std::shared_ptr<const SkyColumn> bundled_sky;
            LocalChunkReply local_reply;
            if(local_ && entity_mode) {
                if(!local_->request_chunk({target,known,missing_sky},local_reply)) {fail("CHUNK ERROR");break;}
                if(log_ && log_->active())log_->local_chunk_snapshot("client",target.x,target.y,target.z,known,local_reply.revision,local_reply.error.empty()?(local_reply.same?"same":"ok"):local_reply.error,missing_sky);
                if(!local_reply.error.empty() || local_reply.revision<0 || (local_reply.same && (known<0 || local_reply.revision!=known)) ||
                   (!local_reply.same && ((local_reply.uniform<0 && !local_reply.chunk) || (local_reply.uniform>=0 && !valid_stream_voxel(local_reply.uniform)) || (local_reply.uniform>=0 && local_reply.chunk))) ||
                   (missing_sky && !local_reply.sky) || !entity_stream.apply_list(local_reply.entities)) {fail("CHUNK ERROR");break;}
                if(local_reply.sky) {
                    auto column=std::make_shared<SkyColumn>();column->heights=local_reply.sky->all;column->solid=local_reply.sky->solid;column->filtered=true;bundled_sky=std::move(column);
                }
                response=local_reply.same?"SAME":"";last_entities=Clock::now();bundled=true;direct=true;
            }
            if(!direct && missing_sky && sky2_supported && chunk_sky_supported && chunk_entity_supported) {
                if(!request("CHUNK_SKY_ENTITY"+args,response)) {fail("CHUNK ERROR");break;}
                if(response=="ERR command" || response=="ERR capacity")chunk_sky_supported=false;
                else {
                    auto first=response.find(" | ");auto second=first==std::string::npos?std::string::npos:response.find(" | ",first+3);
                    if(!response.starts_with("B ") || first==std::string::npos || second==std::string::npos || response.find(" | ",second+3)!=std::string::npos) {fail("CHUNK BUNDLE ERROR");break;}
                    bundled_sky=parse_sky(std::string_view(response).substr(first+3,second-first-3),true);
                    if(!bundled_sky || !entity_stream.apply_list(response.substr(second+3))) {fail("CHUNK BUNDLE ERROR");break;}
                    response=response.substr(2,first-2);last_entities=Clock::now();bundled=true;
                }
            }
            if(!bundled) {
                if(missing_sky && !refresh_sky(target)) {fail("SKY ERROR");break;}
                if(!request(std::string(chunk_entity_supported?"CHUNK_ENTITY":"CHUNK_PACK")+args,response)) {fail("CHUNK ERROR");break;}
                if(chunk_entity_supported && response=="ERR command") {
                    chunk_entity_supported=false;
                    chunk_entity_confirmed=false;
                    if(!request("CHUNK_PACK"+args,response)) {fail("CHUNK ERROR");break;}
                }
                if(chunk_entity_supported) {
                    auto separator=response.find(" | ");
                    if(!response.starts_with("C ") || separator==std::string::npos || !entity_stream.apply_list(response.substr(separator+3))) {fail("ENTITY LIST ERROR");break;}
                    response=response.substr(2,separator-2);last_entities=Clock::now();
                    chunk_entity_confirmed=true;
                }
            }
            if (response=="SAME") {
                if(known<0) {fail("CHUNK ERROR");break;}
                if(bundled_sky)pending_sky[{target.x,0,target.z}]={target,bundled_sky};
                if (auto it=chunks.find(target); it!=chunks.end()) it->second.updated=Clock::now();
                {std::lock_guard lock(mutex_); ++stats_.unchanged_chunks;}
                if(chunk_entity_supported)publish_entities();
                continue;
            }
            std::int64_t revision=-1;
            std::shared_ptr<const CachedChunk> chunk;
            if(direct) {
                revision=local_reply.revision;
                chunk=local_reply.uniform>=0?get_uniform(local_reply.uniform):std::move(local_reply.chunk);
            } else {
                auto sep=response.find(' ',3);
                if (response.substr(0,3)!="OK " || sep==std::string::npos) { fail("CHUNK ERROR"); break; }
                auto [end,ec]=std::from_chars(response.data()+3,response.data()+sep,revision);
                if(ec!=std::errc{} || end!=response.data()+sep || revision<0) { fail("CHUNK ERROR"); break; }
                auto payload=response.substr(sep+1);
                if(payload.starts_with("U ")) {
                    int material=-1;
                    auto [end_material,error]=std::from_chars(payload.data()+2,payload.data()+payload.size(),material);
                    if(error!=std::errc{} || end_material!=payload.data()+payload.size() || !valid_stream_voxel(material)) {fail("INVALID CHUNK");break;}
                    chunk=get_uniform(material);
                } else {
                    auto dense=decode_dense_hex_chunk(payload);
                    if(!dense) { fail("CHUNK ERROR"); break; }
                    chunk=std::move(dense);
                }
            }
            if(revision>0) {
                auto& slot=edited_chunks[target];
                if(slot.second!=static_cast<std::uint64_t>(revision) || slot.first!=chunk) {
                    slot={chunk,static_cast<std::uint64_t>(revision)};
                    lod_edits_dirty=true;
                }
                if(edited_chunks.size()>4096) {
                    auto farthest=edited_chunks.begin();
                    double best_d2=-1.0;
                    for(auto it=edited_chunks.begin();it!=edited_chunks.end();++it) {
                        const double dx=double(it->first.x-scan_centre.x),dy=double(it->first.y-scan_centre.y),dz=double(it->first.z-scan_centre.z);
                        const double d2=dx*dx+dy*dy+dz*dz;
                        if(d2>best_d2) {best_d2=d2;farthest=it;}
                    }
                    edited_chunks.erase(farthest);
                }
            } else if(edited_chunks.erase(target)>0) {
                lod_edits_dirty=true;
            }
            // CHUNK_ENTITY reads both in one server operation; on older v9
            // servers, query the list after the chunk. A tree may detach between
            // the previous list and this read. Retain old terrain until all
            // corresponding geometry is ready, then publish both under one lock.
            if(entity_mode) {
                if(!chunk_entity_supported) {
                    if(!request("ENTITY_LIST",response) || !entity_stream.apply_list(response)) {fail("ENTITY LIST ERROR");break;}
                    last_entities=Clock::now();
                }
                if(bundled_sky)pending_sky[{target.x,0,target.z}]={target,bundled_sky};
                chunks[target]={chunk,Clock::now(),revision};
                pending_chunks[target]=chunk;
                {std::lock_guard lock(mutex_); ++stats_.full_chunks;}
                publish_entities(editing);
            } else {
                chunks[target]={chunk,Clock::now(),revision};
                {
                    std::lock_guard clock_guard(cache_mutex_);
                    live_cache_.set(target,chunk);
                    ++cache_generation_;
                }
                {std::lock_guard lock(mutex_); ++stats_.full_chunks;}
                publish_cache_snapshot(editing);
            }
        }
        close_fd(); connected_=false;
    }
public:
    explicit Network(unsigned port,std::string host="127.0.0.1",std::shared_ptr<LocalTransport> local={},SessionLog* log=nullptr,std::string nickname={},std::shared_ptr<SecureConfig> secure={}) : nickname_(std::move(nickname)),port_(port),host_(std::move(host)),local_(std::move(local)),secure_(std::move(secure)),log_(log) { thread_=std::thread(&Network::run,this); }
    ~Network() { running_=false; wake_cv_.notify_all(); if(local_) local_->close(); if (thread_.joinable()) thread_.join(); }
    void update(Vec3 c, Point p, int radius) {
        bool moved=false;
        {
            std::lock_guard lock(mutex_);
            moved=!(centre_==c) || radius_!=radius;
            centre_=c; position_=p; radius_=radius;
        }
        if(moved) wake_cv_.notify_one();
    }
    void update(Vec3 c, Point p, int radius, double yaw, double pitch, double vx, double vy, double vz, std::uint32_t anim_flags) {
        bool moved=false;
        {
            std::lock_guard lock(mutex_);
            moved=!(centre_==c) || radius_!=radius;
            centre_=c; position_=p; radius_=radius;
            yaw_=yaw; pitch_=pitch;
            vx_=vx; vy_=vy; vz_=vz;
            anim_flags_=anim_flags;
        }
        if(moved) wake_cv_.notify_one();
    }
    bool take_spawn(Point& p,bool& known,bool& survival,SurvivalState& vitals) {
        std::lock_guard lock(mutex_); if(!spawn_ready_) return false;
        p=spawn_;known=mode_known_;survival=survival_world_;vitals=initial_vitals_;spawn_ready_=false;return true;
    }
    static bool same_persisted_vitals(const SurvivalState& a,const SurvivalState& b) noexcept {
        return a.stats.hp==b.stats.hp && a.stats.stamina==b.stats.stamina &&
               a.stats.oxygen==b.stats.oxygen && a.stats.dead==b.stats.dead;
    }
    void update_vitals(const SurvivalState& vitals) {
        std::lock_guard lock(mutex_);
        if(!same_persisted_vitals(pending_vitals_,vitals)) {pending_vitals_=vitals;++vitals_sequence_;}
    }
    bool flush_vitals(const SurvivalState& vitals) {
        std::unique_lock lock(mutex_);
        if(!connected_ || !survival_world_)return false;
        if(!vitals_sequence_ || !same_persisted_vitals(pending_vitals_,vitals)) {pending_vitals_=vitals;++vitals_sequence_;}
        const auto sequence=vitals_sequence_;
        wake_cv_.notify_all();
        return wake_cv_.wait_for(lock,std::chrono::seconds(3),[&]{return vitals_sent_>=sequence || !connected_;}) && vitals_sent_>=sequence;
    }
    std::shared_ptr<const Cache> snapshot(std::string& message, std::vector<RemotePlayer>* players=nullptr, NetworkStats* stats=nullptr, std::shared_ptr<const EntitySnapshot>* entities=nullptr, bool* ready=nullptr) {
        std::lock_guard lock(mutex_);
        message=message_; if(players) *players=players_; if(stats) *stats=stats_; if(entities)*entities=entities_;if(ready)*ready=entities_ready_;return snapshot_;
    }
    std::shared_ptr<const EntitySnapshot> entity_snapshot(bool& ready) {std::lock_guard lock(mutex_);ready=entities_ready_;return entities_;}
    void remove_entity(std::uint64_t id,std::uint64_t revision,Vec3 p,int radius) {
        bool queued=false;
        {
            std::lock_guard lock(mutex_);
            if(edits_.size()<32) { edits_.push_back({p,radius,air,id,revision,++next_edit_seq_}); queued=true; }
            else message_="EDIT QUEUE FULL";
        }
        if(queued) wake_cv_.notify_one();
    }
    std::shared_ptr<const ChunkOrderView> order_snapshot() { std::lock_guard lock(mutex_); return order_snapshot_; }
    void remove(Vec3 p, int radius) {
        std::uint64_t seq=0;
        bool predict=false, queued=false;
        {
            std::lock_guard lock(mutex_);
            if(edits_.size()<32) {
                seq=++next_edit_seq_;
                edits_.push_back({p,radius,air,0,0,seq});
                queued=true;
                predict=connected_;
            } else {
                message_="EDIT QUEUE FULL";
            }
        }
        if(predict) apply_optimistic_edit(p,radius,air,seq);
        if(queued) wake_cv_.notify_one();
    }
    void place(Vec3 p,Voxel material,int radius=0) {
        radius=std::clamp(radius,0,max_brush_radius);
        std::uint64_t seq=0;
        bool predict=false, queued=false;
        std::vector<PlayerBlockBox> pboxes;
        {
            std::lock_guard lock(mutex_);
            if(edits_.size()<32) {
                seq=++next_edit_seq_;
                edits_.push_back({p,radius,material,0,0,seq});
                queued=true;
                predict=connected_;
                if(predict && material!=water) {
                    pboxes.push_back(make_player_block_box(position_.x, position_.y, position_.z));
                    for(const auto& rp:players_) {
                        pboxes.push_back(make_player_block_box(rp.position.x, rp.position.y, rp.position.z));
                    }
                }
            } else {
                message_="EDIT QUEUE FULL";
            }
        }
        if(predict) apply_optimistic_edit(p,radius,material,seq,pboxes.empty()?nullptr:&pboxes);
        if(queued) wake_cv_.notify_one();
    }
    int terrain_version() {std::lock_guard lock(mutex_);return terrain_version_;}
    std::uint64_t world_seed() {std::lock_guard lock(mutex_);return world_seed_;}
    void lod_state(TerrainVersion& version,std::shared_ptr<const LodEditSnapshot>& edits,std::uint64_t* out_seed=nullptr) {
        std::lock_guard lock(mutex_);
        version=(terrain_version_>=1 && terrain_version_<=max_terrain_version_id)?static_cast<TerrainVersion>(terrain_version_):TerrainVersion::biomes;
        edits=lod_edits_;
        if(out_seed)*out_seed=world_seed_;
    }
    void social_snapshot(std::vector<SocialPlayer>& players,std::vector<SocialMessage>& messages,int& status,std::uint64_t* self=nullptr,std::string* notice=nullptr) {std::lock_guard lock(mutex_);players=social_players_;messages.assign(social_messages_.begin(),social_messages_.end());status=social_status_;if(self)*self=player_id_;if(notice)*notice=social_notice_;}
    bool send_chat(std::string text) {
        {
            std::lock_guard lock(mutex_);
            if(social_status_!=1 || !valid_chat(text) || outgoing_chat_.size()>=8)return false;
            outgoing_chat_.push_back(std::move(text));
        }
        wake_cv_.notify_one();
        return true;
    }
    bool connected() const { return connected_; }
    std::uint64_t optimistic_edit_epoch() const noexcept { return optimistic_edit_epoch_.load(std::memory_order_acquire); }
};

