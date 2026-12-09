// Client-side copy-on-write chunk, sky-occluder, and light cache.
using Clock = std::chrono::steady_clock;
struct SkyColumn {
    inline static std::atomic<std::uint64_t> serial{0};
    const std::uint64_t identity=++serial;
    std::array<std::int64_t,256> heights{},solid{};
    bool filtered=false; // false for a legacy SKY-only server
    mutable std::atomic<std::int64_t> cached_min_eff_solid_{0x7fffffffffffffffLL};
    SkyColumn()=default;
    SkyColumn(const SkyColumn& other):heights(other.heights),solid(other.solid),filtered(other.filtered) {}
    std::int64_t min_effective_solid() const noexcept {
        const auto cur=cached_min_eff_solid_.load(std::memory_order_relaxed);
        if(cur!=0x7fffffffffffffffLL)return cur;
        const auto& arr=filtered?solid:heights;
        std::int64_t mn=arr[0];
        for(std::size_t i=1;i<256;++i)if(arr[i]<mn)mn=arr[i];
        cached_min_eff_solid_.store(mn,std::memory_order_relaxed);
        return mn;
    }
};
using EntitySnapshot = std::vector<std::shared_ptr<const EntityReplica>>;
struct NetworkStats { std::uint64_t revision_checks=0, full_chunks=0, unchanged_chunks=0; };
class Cache {
    // A copied cache is an immutable snapshot until it is explicitly modified.
    // Only the original writer continues its lineage; a modified copy forks.
    // This lets renderers prove that a later snapshot has not lost any
    // non-empty chunks, without trusting unrelated or diverging snapshots.
    struct MeshLineage {
        struct Token {
            static constexpr std::size_t ring_size=32768;
            mutable std::mutex mutex;
            std::vector<Vec3> lost;
            std::uint64_t total_losses=0;
            std::vector<Vec3> changed;
            std::uint64_t total_changed=0;
        };
        std::shared_ptr<Token> token=std::make_shared<Token>();
        std::uint64_t version=0,losses=0,changed_seq=0;
        bool writer=true;
        MeshLineage()=default;
        MeshLineage(const MeshLineage& other):token(other.token),version(other.version),losses(other.losses),changed_seq(other.changed_seq),writer(false) {}
        MeshLineage& operator=(const MeshLineage& other) {
            if(this!=&other) {token=other.token;version=other.version;losses=other.losses;changed_seq=other.changed_seq;writer=false;}
            return *this;
        }
        // A moved-from Cache has unspecified container contents. It must not
        // retain the old writer identity or compare equal to another moved-from
        // cache; its next change starts a fresh lineage.
        MeshLineage(MeshLineage&& other) noexcept :token(std::move(other.token)),version(other.version),losses(other.losses),changed_seq(other.changed_seq),writer(other.writer) {
            other.version=other.losses=other.changed_seq=0;other.writer=false;
        }
        MeshLineage& operator=(MeshLineage&& other) noexcept {
            if(this!=&other) {token=std::move(other.token);version=other.version;losses=other.losses;changed_seq=other.changed_seq;writer=other.writer;other.version=other.losses=other.changed_seq=0;other.writer=false;}
            else {token.reset();version=losses=changed_seq=0;writer=false;}
            return *this;
        }
        void change(bool loss,Vec3 coord={}) {
            if(!writer || version==std::numeric_limits<std::uint64_t>::max() ||
               changed_seq==std::numeric_limits<std::uint64_t>::max() ||
               (loss && losses==std::numeric_limits<std::uint64_t>::max())) {
                token=std::make_shared<Token>();version=0;losses=0;changed_seq=0;writer=true;
            }
            ++version;
            std::lock_guard lock(token->mutex);
            if(token->changed.size()<Token::ring_size)token->changed.push_back(coord);
            else token->changed[static_cast<std::size_t>(token->total_changed%Token::ring_size)]=coord;
            changed_seq=++token->total_changed;
            if(loss) {
                if(token->lost.size()<Token::ring_size)token->lost.push_back(coord);
                else token->lost[static_cast<std::size_t>(token->total_losses%Token::ring_size)]=coord;
                losses=++token->total_losses;
            }
        }
        bool retains(const MeshLineage& old) const {
            return token && token==old.token && version>=old.version && losses==old.losses;
        }
        bool lost_since(const MeshLineage& old,std::vector<Vec3>& out,std::size_t max_count) const {
            out.clear();
            if(!token || token!=old.token || version<old.version || losses<old.losses)return false;
            const auto delta=losses-old.losses;
            if(delta==0)return true;
            if(delta>Token::ring_size || delta>max_count)return false;
            std::lock_guard lock(token->mutex);
            if(token->total_losses-old.losses>Token::ring_size)return false;
            out.reserve(static_cast<std::size_t>(delta));
            for(std::uint64_t i=old.losses;i<losses;++i)
                out.push_back(token->lost[static_cast<std::size_t>(i%Token::ring_size)]);
            return true;
        }
        bool changed_since(const MeshLineage& old,std::vector<Vec3>& out,std::size_t max_count) const {
            out.clear();
            if(!token || token!=old.token || version<old.version || changed_seq<old.changed_seq)return false;
            const auto delta=changed_seq-old.changed_seq;
            if(delta==0)return true;
            if(delta>Token::ring_size || delta>max_count)return false;
            std::lock_guard lock(token->mutex);
            if(token->total_changed-old.changed_seq>Token::ring_size)return false;
            out.reserve(static_cast<std::size_t>(delta));
            for(std::uint64_t i=old.changed_seq;i<changed_seq;++i)
                out.push_back(token->changed[static_cast<std::size_t>(i%Token::ring_size)]);
            return true;
        }
    } mesh_lineage_;
    // Separate lineage for SkyColumn mutations so set_sky on a copied snapshot
    // preserves mesh_lineage_.retains(...) while still reporting sky deltas.
    struct SkyLineage {
        struct Token {
            static constexpr std::size_t ring_size=8192;
            mutable std::mutex mutex;
            std::vector<Vec3> changed;
            std::uint64_t total_changed=0;
        };
        std::shared_ptr<Token> token=std::make_shared<Token>();
        std::uint64_t seq=0;
        bool writer=true;
        SkyLineage()=default;
        SkyLineage(const SkyLineage& other):token(other.token),seq(other.seq),writer(false) {}
        SkyLineage& operator=(const SkyLineage& other) {
            if(this!=&other) {token=other.token;seq=other.seq;writer=false;}
            return *this;
        }
        SkyLineage(SkyLineage&& other) noexcept :token(std::move(other.token)),seq(other.seq),writer(other.writer) {
            other.seq=0;other.writer=false;
        }
        SkyLineage& operator=(SkyLineage&& other) noexcept {
            if(this!=&other) {token=std::move(other.token);seq=other.seq;writer=other.writer;other.seq=0;other.writer=false;}
            else {token.reset();seq=0;writer=false;}
            return *this;
        }
        void change(Vec3 col) {
            if(!writer || seq==std::numeric_limits<std::uint64_t>::max()) {
                token=std::make_shared<Token>();seq=0;writer=true;
            }
            std::lock_guard lock(token->mutex);
            if(token->changed.size()<Token::ring_size)token->changed.push_back(col);
            else token->changed[static_cast<std::size_t>(token->total_changed%Token::ring_size)]=col;
            seq=++token->total_changed;
        }
        bool changed_since(const SkyLineage& old,std::vector<Vec3>& out,std::size_t max_count) const {
            out.clear();
            if(!token || token!=old.token || seq<old.seq)return false;
            const auto delta=seq-old.seq;
            if(delta==0)return true;
            if(delta>Token::ring_size || delta>max_count)return false;
            std::lock_guard lock(token->mutex);
            if(token->total_changed-old.seq>Token::ring_size)return false;
            out.reserve(static_cast<std::size_t>(delta));
            for(std::uint64_t i=old.seq;i<seq;++i)
                out.push_back(token->changed[static_cast<std::size_t>(i%Token::ring_size)]);
            return true;
        }
    } sky_lineage_;
    struct LightEntry {std::array<std::uint64_t,27> signature{};std::shared_ptr<const LightCells> value;};
    struct LightMemo {std::mutex mutex;std::unordered_map<Vec3,LightEntry,Vec3Hash> chunks;};
    std::shared_ptr<LightMemo> light_memo_=std::make_shared<LightMemo>();
    using SkyColumns=std::unordered_map<Vec3,std::shared_ptr<const SkyColumn>,Vec3Hash>;
    static constexpr std::size_t sky_shards=64,sky_limit=4096;
    std::array<std::shared_ptr<SkyColumns>,sky_shards> sky_columns_{};
    std::size_t sky_size_=0,sky_evict_=0;
    static void cow_unique_acquire() noexcept {
#if defined(__SANITIZE_THREAD__)
#elif defined(__has_feature)
#if !__has_feature(thread_sanitizer)
        std::atomic_thread_fence(std::memory_order_acquire);
#endif
#else
        std::atomic_thread_fence(std::memory_order_acquire);
#endif
    }
    static std::size_t sky_shard(Vec3 c) {return Vec3Hash{}(c)%sky_shards;}
    SkyColumns& writable_sky(std::size_t shard) {
        auto& p=sky_columns_[shard];
        if(!p)p=std::make_shared<SkyColumns>();
        else if(p.use_count()!=1)p=std::make_shared<SkyColumns>(*p);
        else cow_unique_acquire();
        return *p;
    }
    struct SkyEntry {std::array<std::uint64_t,36> signature{};std::shared_ptr<const SkyField> value;};
    struct SkyMemo {std::mutex mutex;std::condition_variable cv;std::unordered_set<Vec3,Vec3Hash> inflight;std::unordered_map<Vec3,SkyEntry,Vec3Hash> chunks;};
    std::shared_ptr<SkyMemo> sky_memo_=std::make_shared<SkyMemo>();
    static constexpr int page_edge=8;
    struct Page { std::array<std::shared_ptr<const CachedChunk>,page_edge*page_edge> chunks{}; std::size_t used=0; };
    using Pages=std::unordered_map<Vec3,std::shared_ptr<Page>,Vec3Hash>;
    static constexpr std::size_t page_shards=64;
    struct Slice {std::array<std::shared_ptr<Pages>,page_shards> shards{};std::size_t pages=0;};
    std::unordered_map<std::int64_t,std::shared_ptr<Slice>> slices_;
    using EmptyCounts=std::unordered_map<Vec3,unsigned short,Vec3Hash>;
    static constexpr std::size_t empty_shards=64;
    std::array<std::shared_ptr<EmptyCounts>,empty_shards> empty_counts_{};
    EmptyCounts& writable_empty_counts(std::size_t shard) {
        auto& p=empty_counts_[shard];
        if(!p)p=std::make_shared<EmptyCounts>();
        else if(p.use_count()!=1)p=std::make_shared<EmptyCounts>(*p);
        else cow_unique_acquire();
        return *p;
    }
    std::size_t count_=0;
    static std::int64_t divide8(std::int64_t v) {auto q=v/8,r=v%8;return q-(r<0);}
    static Vec3 page_key(Vec3 c) {return {divide8(c.x),0,divide8(c.z)};}
    static std::size_t slot(Vec3 c) {return std::size_t(c.x-divide8(c.x)*8)+8*std::size_t(c.z-divide8(c.z)*8);}
    static Vec3 group(Vec3 c) {return {divide8(c.x),divide8(c.y),divide8(c.z)};}
public:
    Cache()=default;
    // Stack-local page-memoized reader for immutable Cache snapshots (eliminates ~96% of hash lookups during 3D scans/BFS).
    struct FastReader {
        const Cache* cache=nullptr;
        std::int64_t cached_y=std::numeric_limits<std::int64_t>::max();
        const Slice* slice_ptr=nullptr;
        Vec3 cached_pkey{std::numeric_limits<std::int64_t>::max(),0,0};
        const Page* page_ptr=nullptr;
        explicit FastReader(const Cache& c) noexcept :cache(&c) {}
        const CachedChunk* get(Vec3 c) noexcept {
            if(!valid_chunk_position(c)) return nullptr;
            if(c.y!=cached_y) {
                cached_y=c.y;
                auto yit=cache->slices_.find(c.y);
                slice_ptr=(yit!=cache->slices_.end())?yit->second.get():nullptr;
                cached_pkey={std::numeric_limits<std::int64_t>::max(),0,0};
                page_ptr=nullptr;
            }
            if(!slice_ptr) return nullptr;
            const Vec3 key=page_key(c);
            if(!(key==cached_pkey)) {
                cached_pkey=key;
                const auto& shard=slice_ptr->shards[Vec3Hash{}(key)%page_shards];
                if(!shard) {page_ptr=nullptr;return nullptr;}
                auto pit=shard->find(key);
                page_ptr=(pit!=shard->end())?pit->second.get():nullptr;
            }
            return page_ptr ? page_ptr->chunks[slot(c)].get() : nullptr;
        }
    };
    const CachedChunk* get(Vec3 c) const {
        if(!valid_chunk_position(c)) return nullptr;
        auto y=slices_.find(c.y);if(y==slices_.end()) return nullptr;
        auto key=page_key(c);const auto& shard=y->second->shards[Vec3Hash{}(key)%page_shards];if(!shard)return nullptr;
        auto page=shard->find(key);if(page==shard->end())return nullptr;
        return page->second->chunks[slot(c)].get();
    }
    bool empty_group(Vec3 c) const {
        if(!valid_chunk_position(c)) return false;
        auto g=group(c);const auto& shard=empty_counts_[Vec3Hash{}(g)%empty_shards];
        if(!shard)return false;auto it=shard->find(g);return it!=shard->end() && it->second==512;
    }
    void set(Vec3 c,std::shared_ptr<const CachedChunk> p) {
        if(!valid_chunk_position(c)) return;
        auto y=slices_.find(c.y);
        if(y==slices_.end()) {if(!p)return;y=slices_.emplace(c.y,std::make_shared<Slice>()).first;}
        else if(y->second.use_count()!=1) y->second=std::make_shared<Slice>(*y->second);
        else cow_unique_acquire();
        auto key=page_key(c);auto& shard=y->second->shards[Vec3Hash{}(key)%page_shards];
        if(!shard) {if(!p)return;shard=std::make_shared<Pages>();}
        else if(shard.use_count()!=1)shard=std::make_shared<Pages>(*shard);
        else cow_unique_acquire();
        auto page=shard->find(key);
        if(page==shard->end()) {if(!p)return;page=shard->emplace(key,std::make_shared<Page>()).first;++y->second->pages;}
        else if(page->second.use_count()!=1)page->second=std::make_shared<Page>(*page->second);
        else cow_unique_acquire();
        auto& entry=page->second->chunks[slot(c)];
        mesh_lineage_.change(entry && !entry->empty && (!p || p->empty),c);
        if(!entry && p) {++count_;++page->second->used;} else if(entry && !p) {--count_;--page->second->used;}
        const bool was_empty=entry && entry->empty, is_empty=p && p->empty;
        if(was_empty!=is_empty) {
            auto g=group(c);auto& counts=writable_empty_counts(Vec3Hash{}(g)%empty_shards);
            if(was_empty) {auto n=counts.find(g);if(--n->second==0)counts.erase(n);}
            else ++counts[g];
        }
        entry=std::move(p);
        if(!page->second->used) {shard->erase(page);--y->second->pages;if(shard->empty())shard.reset();if(!y->second->pages)slices_.erase(y);}
    }
    std::size_t size() const {return count_;}
    bool empty() const {return count_==0;}
    // A true result proves every non-empty chunk in old remains non-empty;
    // false only means a full sweep is required, not that a chunk was lost.
    bool retains_mesh_chunks(const Cache& old) const {return mesh_lineage_.retains(old.mesh_lineage_);}
    // Enumerate coordinates that transitioned out of the non-empty state along
    // a single writer lineage since old. Returns false if old is unrelated,
    // forked, newer, or separated by more losses than the bounded ring/caller
    // limit, in which case the caller must fall back to a full sweep.
    bool lost_mesh_chunks_since(const Cache& old,std::vector<Vec3>& out,std::size_t max_count=MeshLineage::Token::ring_size) const {
        return mesh_lineage_.lost_since(old.mesh_lineage_,out,max_count);
    }
    bool changes_since(const Cache& old,std::vector<Vec3>& out_chunks,std::vector<Vec3>& out_sky,
                       std::size_t max_chunks=4096,std::size_t max_sky=1024) const {
        return mesh_lineage_.changed_since(old.mesh_lineage_,out_chunks,max_chunks) &&
               sky_lineage_.changed_since(old.sky_lineage_,out_sky,max_sky);
    }
    const SkyColumn* sky_column(Vec3 c) const {
        c.y=0;const auto& shard=sky_columns_[sky_shard(c)];if(!shard)return nullptr;
        auto it=shard->find(c);return it==shard->end()?nullptr:it->second.get();
    }
    // Direct daylight is stylized to darken narrow shafts with depth. This
    // is not a physical solar shadow: an open-sided column stays fully lit.
    std::uint8_t direct_sky_level(Vec3 p) const {
        if(!valid_voxel_position(p))return 0;
        auto height=[&](Vec3 q,std::int64_t fallback) {
            if(!valid_voxel_position(q))return fallback;
            auto a=address_of(q);auto col=sky_column(a.chunk);
            return col?(col->filtered?col->solid:col->heights)[std::size_t(a.x+16*a.z)]:fallback;
        };
        auto top=height(p,-vertical_coordinate_limit-1);
        if(p.y<=top)return 0;
        auto a=address_of(p);auto col=sky_column(a.chunk);
        const auto filtered=col && col->filtered && p.y<=col->heights[std::size_t(a.x+16*a.z)];
        auto rim=std::min({height({p.x-1,p.y,p.z},p.y),height({p.x+1,p.y,p.z},p.y),
                           height({p.x,p.y,p.z-1},p.y),height({p.x,p.y,p.z+1},p.y)});
        auto depth=std::clamp<std::int64_t>(rim-p.y,0,26);
        return std::min<std::uint8_t>(filtered?9:15,std::uint8_t(15-depth/2));
    }
    bool direct_sky(Vec3 p) const {return direct_sky_level(p)>0;}
    void set_sky(Vec3 c,std::shared_ptr<const SkyColumn> column) {
        c.y=0;const auto index=sky_shard(c);const auto* old=sky_column(c);
        if(old && column && old->heights==column->heights && old->solid==column->solid && old->filtered==column->filtered)return;
        if(!old && !column)return;
        if(column && !old && sky_size_>=sky_limit) {
            // Eviction remains bounded and deliberately unspecified, like the
            // old unordered_map policy. Clone only the affected shard.
            while(!sky_columns_[sky_evict_] || sky_columns_[sky_evict_]->empty())sky_evict_=(sky_evict_+1)%sky_shards;
            auto& victim=writable_sky(sky_evict_);victim.erase(victim.begin());--sky_size_;
            sky_evict_=(sky_evict_+1)%sky_shards;
        }
        auto& shard=writable_sky(index);
        sky_lineage_.change(c);
        if(column) {if(!old)++sky_size_;shard[c]=std::move(column);}
        else {shard.erase(c);--sky_size_;}
    }
    std::vector<Vec3> sky_keys() const {
        std::vector<Vec3> keys;keys.reserve(sky_size_);
        for(const auto& shard:sky_columns_)if(shard)for(const auto& [c,v]:*shard){(void)v;keys.push_back(c);}
        return keys;
    }
    struct MeshNeighborhood {
        std::array<const CachedChunk*,27> chunks{};
        std::array<const SkyColumn*,9> sky{};
    };
    MeshNeighborhood neighborhood(Vec3 c) const {
        MeshNeighborhood out{};
        // Three adjacent positions cross at most two 8-wide pages per axis.
        // Resolve each page once per Y slice instead of repeating all three
        // hash lookups for each of the 27 neighbours. Invalid coordinates have
        // no entries because set() rejects them, just as get() returns null.
        const auto px=divide8(c.x-1),pz=divide8(c.z-1);
        int xpage[3],zpage[3],xslot[3],zslot[3];
        for(int n=0;n<3;++n) {
            const auto x=c.x+n-1,z=c.z+n-1;
            const auto xkey=divide8(x),zkey=divide8(z);
            xpage[n]=int(xkey-px);zpage[n]=int(zkey-pz);
            xslot[n]=int(x-xkey*page_edge);zslot[n]=int(z-zkey*page_edge);
        }
        const int nx=xpage[2]+1,nz=zpage[2]+1;
        int i=0;
        for(int y=-1;y<=1;++y) {
            auto slice=slices_.find(c.y+y);
            const Page* pages[2][2]{};
            if(slice!=slices_.end())for(int z=0;z<nz;++z)for(int x=0;x<nx;++x) {
                Vec3 key{px+x,0,pz+z};const auto& shard=slice->second->shards[Vec3Hash{}(key)%page_shards];
                if(shard) {auto found=shard->find(key);if(found!=shard->end())pages[z][x]=found->second.get();}
            }
            for(int z=0;z<3;++z)for(int x=0;x<3;++x,++i) {
                auto page=pages[zpage[z]][xpage[x]];
                if(page)out.chunks[i]=page->chunks[std::size_t(xslot[x]+page_edge*zslot[z])].get();
            }
        }
        i=0;
        for(int z=-1;z<=1;++z)for(int x=-1;x<=1;++x,++i)
            out.sky[i]=sky_column({c.x+x,0,c.z+z});
        return out;
    }
    static std::array<std::uint64_t,36> mesh_signature_from(const MeshNeighborhood& n) {
        std::array<std::uint64_t,36> s{};std::size_t i=0;
        for(auto* p:n.chunks)s[i++]=p?p->identity:0;
        for(auto* p:n.sky)s[i++]=p?p->identity:0;
        return s;
    }
    std::array<std::uint64_t,36> mesh_signature(Vec3 c) const {return mesh_signature_from(neighborhood(c));}
    // Missing column data retains the old bright rendering until it arrives;
    // unloaded voxel chunks still block propagation, preventing light leaks.
    std::shared_ptr<const SkyField> sky_chunk(Vec3 c,const MeshNeighborhood* precomputed=nullptr) const {
        if(!valid_chunk_position(c))return {};
        const auto local=precomputed?*precomputed:neighborhood(c);
        if(!local.sky[4])return {};
        auto sig=mesh_signature_from(local);
        // Deduplicate concurrent requests for the exact same chunk while allowing
        // distinct chunks on worker threads to propagate sky light in parallel.
        {
            std::unique_lock sky_lock(sky_memo_->mutex);
            for(;;) {
                auto cached=sky_memo_->chunks.find(c);
                if(cached!=sky_memo_->chunks.end() && cached->second.signature==sig)return cached->second.value;
                if(!sky_memo_->inflight.contains(c)) {
                    sky_memo_->inflight.insert(c);
                    break;
                }
                sky_memo_->cv.wait(sky_lock);
            }
        }
        struct InflightGuard {
            SkyMemo* memo; Vec3 coord;
            ~InflightGuard() {
                if(memo) {
                    {std::lock_guard g(memo->mutex); memo->inflight.erase(coord);}
                    memo->cv.notify_all();
                }
            }
        } guard{sky_memo_.get(),c};
        Vec3 base{c.x*16,c.y*16,c.z*16};
        Vec3 lo{std::max(-coordinate_limit,base.x-15),std::max(-vertical_coordinate_limit,base.y-15),std::max(-coordinate_limit,base.z-15)};
        Vec3 hi{std::min(coordinate_limit-1,base.x+30),std::min(vertical_coordinate_limit-1,base.y+30),std::min(coordinate_limit-1,base.z+30)};
        const int width=int(hi.x-lo.x+1),height=int(hi.y-lo.y+1),depth=int(hi.z-lo.z+1);

        // Fast underground early-out: if every loaded sky column in the 3x3 neighborhood has
        // min_effective_solid >= hi.y, zero direct skylight can enter the 46^3 volume!
        bool any_possible_sky=false;
        for(const SkyColumn* sc : local.sky) {
            if(sc && hi.y > sc->min_effective_solid()) { any_possible_sky=true; break; }
        }
        std::optional<SkyField> field;
        if(!any_possible_sky) {
            if(width>0 && height>0 && depth>0 && valid_voxel_position(lo) && valid_voxel_position(hi)) {
                const std::size_t total=std::size_t(width)*std::size_t(height)*std::size_t(depth);
                field.emplace(SkyField{lo,width,height,depth,std::vector<std::uint8_t>(total,0)});
            }
        } else {
            struct Column {std::int64_t top{},solid{},rim{};bool known=false,filtered=false,rim_known=false;};
            std::array<Column,48*48> columns{};
            auto lookup=[&](std::int64_t x,std::int64_t z)->std::optional<std::pair<std::int64_t,std::int64_t>> {
                if(x<-coordinate_limit || x>=coordinate_limit || z<-coordinate_limit || z>=coordinate_limit)return std::nullopt;
                const int dx=int(x-base.x)+16,dz=int(z-base.z)+16;
                auto col=local.sky[(dz>>4)*3+(dx>>4)];if(!col)return std::nullopt;
                auto i=std::size_t((dx&15)+16*(dz&15));return std::pair{col->heights[i],col->filtered?col->solid[i]:col->heights[i]};
            };
            bool any_col_open=false;
            for(int z=0;z<depth;++z)for(int x=0;x<width;++x) {
                auto wx=lo.x+x,wz=lo.z+z;auto& col=columns[std::size_t(x)+std::size_t(width)*z];
                auto centre=lookup(wx,wz);if(!centre)continue;
                col.known=true;col.top=centre->first;col.solid=centre->second;col.filtered=col.top>col.solid;
                if(hi.y > col.solid) any_col_open=true;
                auto left=lookup(wx-1,wz),right=lookup(wx+1,wz),back=lookup(wx,wz-1),front=lookup(wx,wz+1);
                if(left && right && back && front) {col.rim_known=true;col.rim=std::min({left->second,right->second,back->second,front->second});}
            }
            if(!any_col_open) {
                const std::size_t total=std::size_t(width)*std::size_t(height)*std::size_t(depth);
                field.emplace(SkyField{lo,width,height,depth,std::vector<std::uint8_t>(total,0)});
            } else {
                field=propagate_sky_levels_fast(lo,width,height,depth,
                    [&](Vec3 p) {
                        const int dx=int(p.x-base.x)+16,dy=int(p.y-base.y)+16,dz=int(p.z-base.z)+16;
                        auto chunk=local.chunks[(dx>>4)+3*((dz>>4)+3*(dy>>4))];if(!chunk)return true;
                        if(chunk->empty)return false;
                        if(chunk->is_fully_opaque_solid())return true;
                        auto v=chunk->blocks[index(dx&15,dy&15,dz&15)];return v!=air && !is_sky_translucent(v);
                    },
                    [&](Vec3 p) {
                        const auto& col=columns[std::size_t(p.x-lo.x)+std::size_t(width)*std::size_t(p.z-lo.z)];
                        if(!col.known || p.y<=col.solid)return std::uint8_t(0);
                        auto d=col.rim_known?std::clamp<std::int64_t>(col.rim-p.y,0,26):0;
                        return std::min<std::uint8_t>(col.filtered && p.y<=col.top?9:15,std::uint8_t(15-d/2));
                    });
            }
        }
        if(!field)return {};
        auto result=std::make_shared<const SkyField>(std::move(*field));
        {
            std::lock_guard sky_lock(sky_memo_->mutex);
            if(sky_memo_->chunks.size()>=2048 && !sky_memo_->chunks.contains(c))sky_memo_->chunks.erase(sky_memo_->chunks.begin());
            sky_memo_->chunks[c]={sig,result};
            sky_memo_->inflight.erase(c);
        }
        guard.memo=nullptr;
        sky_memo_->cv.notify_all();
        return result;
    }
    // Cache per-surface-chunk colored light. All emitters and blockers which
    // can affect one of its faces fit within the 3x3x3 neighbouring chunks:
    // a level-15 source reaches at most 14 face-connected steps.
    std::shared_ptr<const LightCells> light_chunk(Vec3 c,const std::array<const CachedChunk*,27>* precomputed=nullptr) const {
        static const auto no_light=std::make_shared<const LightCells>();
        if(!valid_chunk_position(c))return no_light;
        std::array<std::uint64_t,27> signature{};
        std::array<const CachedChunk*,27> loaded{};
        const auto& chunks=precomputed?*precomputed:loaded;
        bool any=false;int i=0;
        for(int y=-1;y<=1;++y) for(int z=-1;z<=1;++z) for(int x=-1;x<=1;++x) {
            if(!precomputed)loaded[i]=get({c.x+x,c.y+y,c.z+z});
            if(chunks[i]) {signature[i]=chunks[i]->identity;any=any || !chunks[i]->lamps.empty();}
            ++i;
        }
        if(!any)return no_light;
        {
            std::lock_guard lock(light_memo_->mutex);auto it=light_memo_->chunks.find(c);
            if(it!=light_memo_->chunks.end() && it->second.signature==signature)return it->second.value;
        }
        const Vec3 base{c.x*16,c.y*16,c.z*16};
        auto within=[&](Vec3 p,int margin){return p.x>=base.x-margin && p.x<=base.x+15+margin && p.y>=base.y-margin && p.y<=base.y+15+margin && p.z>=base.z-margin && p.z<=base.z+15+margin;};
        std::vector<LightSource> sources;i=0;
        for(int y=-1;y<=1;++y) for(int z=-1;z<=1;++z) for(int x=-1;x<=1;++x,++i) if(chunks[i]) {
            Vec3 corner{(c.x+x)*16,(c.y+y)*16,(c.z+z)*16};
            for(auto [n,v]:chunks[i]->lamps) {
                Vec3 p{corner.x+std::int64_t(n%16),corner.y+std::int64_t(n/256),corner.z+std::int64_t((n/16)%16)};
                if(!within(p,15))continue;
                RgbLight color=v==red_lamp?RgbLight{15,0,0}:v==green_lamp?RgbLight{0,15,0}:RgbLight{0,0,15};
                sources.push_back({p,color});
            }
        }
        if(sources.empty())return no_light;
        auto values=propagate_rgb(sources,[&](Vec3 p) {
            if(!within(p,15))return true;
            const int dx=int(p.x-base.x)+16,dy=int(p.y-base.y)+16,dz=int(p.z-base.z)+16;
            auto chunk=chunks[(dx>>4)+3*((dz>>4)+3*(dy>>4))];
            if(!chunk)return true;
            auto v=chunk->blocks[index(dx&15,dy&15,dz&15)];
            return v!=air && v!=water;
        });
        for(auto it=values.begin();it!=values.end();) if(!within(it->first,1))it=values.erase(it);else ++it;
        auto result=std::make_shared<const LightCells>(std::move(values));
        {
            std::lock_guard lock(light_memo_->mutex);
            if(light_memo_->chunks.size()>=512 && light_memo_->chunks.find(c)==light_memo_->chunks.end())light_memo_->chunks.erase(light_memo_->chunks.begin());
            light_memo_->chunks[c]={signature,result};
        }
        return result;
    }
};
RgbLight light_sample(const LightCells& cells,Vec3 p) {
    if(cells.empty())return {};
    auto it=cells.find(p);return it==cells.end()?RgbLight{}:it->second;
}
// Sample the outside cell. Merged faces are guaranteed to share the same
// sunlight and RGB key across their entire area.
std::uint8_t face_sky(const SkyField* field,const MeshQuad& face,Vec3 chunk) {
    if(!field)return 15;
    auto p=face.corners[0];Vec3 world{chunk.x*16+p.x,chunk.y*16+p.y,chunk.z*16+p.z};
    if(face.direction<0) {if(face.axis==0)--world.x;else if(face.axis==1)--world.y;else --world.z;}
    return field->at(world);
}
RgbLight face_light(const LightCells& cells,const MeshQuad& face,Vec3 chunk) {
    auto p=face.corners[0];Vec3 world{chunk.x*16+p.x,chunk.y*16+p.y,chunk.z*16+p.z};
    if(face.direction<0) {if(face.axis==0)--world.x;else if(face.axis==1)--world.y;else --world.z;}
    return light_sample(cells,world);
}
// Packed equality key: never merge faces with different RGB or skylight.
std::uint32_t mesh_light_key(const LightCells& cells,const SkyField* sky,Vec3 chunk,Vec3 p) {
    Vec3 world{chunk.x*16+p.x,chunk.y*16+p.y,chunk.z*16+p.z};
    auto rgb=light_sample(cells,world);auto sun=sky?sky->at(world):std::uint8_t(15);
    return std::uint32_t(sun)|(std::uint32_t(rgb.r)<<4)|(std::uint32_t(rgb.g)<<8)|(std::uint32_t(rgb.b)<<12);
}

// Delay the expensive 46-cubed sky flood until a face actually needs indirect
// light. Direct level 15 is final whenever its chunk/sky column is loaded.
class MeshLighting {
    const Cache& cache_;Vec3 chunk_;const LightCells& rgb_;
    Cache::MeshNeighborhood neighborhood_;
    std::shared_ptr<const SkyField> sky_;bool attempted_=false,has_column_,underground_zero_=false;
public:
    MeshLighting(const Cache& cache,Vec3 chunk,const LightCells& rgb,const Cache::MeshNeighborhood& neighborhood)
        :cache_(cache),chunk_(chunk),rgb_(rgb),neighborhood_(neighborhood),has_column_(neighborhood_.sky[4]!=nullptr) {
        if(has_column_) {
            const std::int64_t hi_y=std::min(vertical_coordinate_limit-1,chunk_.y*16+30);
            bool any_sky=false;
            for(const SkyColumn* sc : neighborhood_.sky) {
                if(sc && hi_y > sc->min_effective_solid()) { any_sky=true; break; }
            }
            underground_zero_=!any_sky;
        }
    }
    MeshLighting(const Cache& cache,Vec3 chunk,const LightCells& rgb)
        :MeshLighting(cache,chunk,rgb,cache.neighborhood(chunk)) {}
    std::uint8_t sun(Vec3 p) {
        if(!has_column_)return 15; // same bright fallback as a missing SkyField
        if(underground_zero_)return 0;
        Vec3 world{chunk_.x*16+p.x,chunk_.y*16+p.y,chunk_.z*16+p.z};
        if(attempted_)return sky_?sky_->at(world):std::uint8_t(15);
        if(valid_voxel_position(world)) {
            if(p.x>=-15 && p.x<=30 && p.y>=-16 && p.y<=31 && p.z>=-15 && p.z<=30) {
                const int lx=int(p.x)+16,ly=int(p.y)+16,lz=int(p.z)+16;
                auto* chunk=neighborhood_.chunks[(lx>>4)+3*((lz>>4)+3*(ly>>4))];
                auto* col=neighborhood_.sky[(lx>>4)+3*(lz>>4)];
                if(chunk && col) {
                    auto block=chunk->blocks[index(lx&15,ly&15,lz&15)];
                    if(block==air || is_sky_translucent(block)) {
                        const auto cell=std::size_t((lx&15)+16*(lz&15));
                        const auto top=(col->filtered?col->solid:col->heights)[cell];
                        if(world.y>top && (!col->filtered || world.y>col->heights[cell])) {
                            const auto limit=world.y+1;
                            auto rim_open=[&](int qx,int qz,bool valid) {
                                if(!valid)return true;
                                const int rx=qx+16,rz=qz+16;
                                auto* rcol=neighborhood_.sky[(rz>>4)*3+(rx>>4)];
                                return !rcol || (rcol->filtered?rcol->solid:rcol->heights)[std::size_t((rx&15)+16*(rz&15))]<=limit;
                            };
                            if(rim_open(int(p.x)-1,int(p.z),world.x>-coordinate_limit) ||
                               rim_open(int(p.x)+1,int(p.z),world.x+1<coordinate_limit) ||
                               rim_open(int(p.x),int(p.z)-1,world.z>-coordinate_limit) ||
                               rim_open(int(p.x),int(p.z)+1,world.z+1<coordinate_limit))return 15;
                        }
                    }
                }
            } else {
                auto a=address_of(world);auto chunk=cache_.get(a.chunk);
                if(chunk && cache_.sky_column(a.chunk)) {
                    auto block=chunk->blocks[index(a.x,a.y,a.z)];
                    if((block==air || is_sky_translucent(block)) && cache_.direct_sky_level(world)==15)return 15;
                }
            }
        }
        if(!attempted_) {sky_=cache_.sky_chunk(chunk_,&neighborhood_);attempted_=true;}
        return sky_?sky_->at(world):std::uint8_t(15);
    }
    std::uint32_t key(Vec3 p) {
        const auto s=std::uint32_t(sun(p));
        if(rgb_.empty())return s;
        Vec3 world{chunk_.x*16+p.x,chunk_.y*16+p.y,chunk_.z*16+p.z};auto rgb=light_sample(rgb_,world);
        return s|(std::uint32_t(rgb.r)<<4)|(std::uint32_t(rgb.g)<<8)|(std::uint32_t(rgb.b)<<12);
    }
    bool used_field() const {return attempted_;}
};
