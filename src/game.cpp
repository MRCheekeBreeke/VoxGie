#include "voxgie/world.hpp"
#include "voxgie/player.hpp"
#include "voxgie/player_interpolation.hpp"
#include "voxgie/server.hpp"
#include "voxgie/local_transport.hpp"
#include "voxgie/secure_transport.hpp"
#include "voxgie/session_log.hpp"
#include "voxgie/social.hpp"
#include "voxgie/settings.hpp"
#include "voxgie/lod.hpp"
#include "voxgie/chunk_order.hpp"
#include "voxgie/cache_prune.hpp"
#include "voxgie/mesh.hpp"
#include "voxgie/mesh_arena.hpp"
#include "voxgie/mesh_eviction.hpp"
#include "voxgie/mesh_lookup.hpp"
#include "voxgie/drawable_meshes.hpp"
#include "voxgie/scan_budget.hpp"
#include "voxgie/frustum.hpp"
#include "voxgie/entity_stream.hpp"
#include "voxgie/entity_interpolation.hpp"
#include "voxgie/entity_mesh.hpp"
#include "voxgie/ambient.hpp"
#include "voxgie/light.hpp"
#include "voxgie/storage.hpp"
#include "materials.hpp"
#include <SDL.h>
#include <SDL_opengl.h>
#ifdef VOXGIE_VULKAN_FIXTURE
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#endif
#include "voxgie/net.hpp"
#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstring>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <exception>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <iostream>
#include <memory>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace voxgie;
using Clock = std::chrono::steady_clock;
struct SkyColumn {
    inline static std::atomic<std::uint64_t> serial{0};
    const std::uint64_t identity=++serial;
    std::array<std::int64_t,256> heights{},solid{};
    bool filtered=false; // false for a legacy SKY-only server
    SkyColumn()=default;
    SkyColumn(const SkyColumn& other):heights(other.heights),solid(other.solid),filtered(other.filtered) {}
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
        };
        std::shared_ptr<Token> token=std::make_shared<Token>();
        std::uint64_t version=0,losses=0;
        bool writer=true;
        MeshLineage()=default;
        MeshLineage(const MeshLineage& other):token(other.token),version(other.version),losses(other.losses),writer(false) {}
        MeshLineage& operator=(const MeshLineage& other) {
            if(this!=&other) {token=other.token;version=other.version;losses=other.losses;writer=false;}
            return *this;
        }
        // A moved-from Cache has unspecified container contents. It must not
        // retain the old writer identity or compare equal to another moved-from
        // cache; its next change starts a fresh lineage.
        MeshLineage(MeshLineage&& other) noexcept :token(std::move(other.token)),version(other.version),losses(other.losses),writer(other.writer) {
            other.version=other.losses=0;other.writer=false;
        }
        MeshLineage& operator=(MeshLineage&& other) noexcept {
            if(this!=&other) {token=std::move(other.token);version=other.version;losses=other.losses;writer=other.writer;other.version=other.losses=0;other.writer=false;}
            else {token.reset();version=losses=0;writer=false;}
            return *this;
        }
        void change(bool loss,Vec3 coord={}) {
            if(!writer || version==std::numeric_limits<std::uint64_t>::max() || (loss && losses==std::numeric_limits<std::uint64_t>::max())) {
                token=std::make_shared<Token>();version=0;losses=0;writer=true;
            }
            ++version;
            if(loss) {
                std::lock_guard lock(token->mutex);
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
    } mesh_lineage_;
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
        struct Column {std::int64_t top{},solid{},rim{};bool known=false,filtered=false,rim_known=false;};
        std::vector<Column> columns(std::size_t(width)*depth);
        // All queried X/Z positions lie within [base-16, base+31], so every
        // column resolves directly inside the 3x3 preloaded sky neighborhood.
        auto lookup=[&](std::int64_t x,std::int64_t z)->std::optional<std::pair<std::int64_t,std::int64_t>> {
            if(x<-coordinate_limit || x>=coordinate_limit || z<-coordinate_limit || z>=coordinate_limit)return std::nullopt;
            const int dx=int(x-base.x)+16,dz=int(z-base.z)+16;
            auto col=local.sky[(dz>>4)*3+(dx>>4)];if(!col)return std::nullopt;
            auto i=std::size_t((dx&15)+16*(dz&15));return std::pair{col->heights[i],col->filtered?col->solid[i]:col->heights[i]};
        };
        for(int z=0;z<depth;++z)for(int x=0;x<width;++x) {
            auto wx=lo.x+x,wz=lo.z+z;auto& col=columns[std::size_t(x)+std::size_t(width)*z];
            auto centre=lookup(wx,wz);if(!centre)continue;
            col.known=true;col.top=centre->first;col.solid=centre->second;col.filtered=col.top>col.solid;
            auto left=lookup(wx-1,wz),right=lookup(wx+1,wz),back=lookup(wx,wz-1),front=lookup(wx,wz+1);
            if(left && right && back && front) {col.rim_known=true;col.rim=std::min({left->second,right->second,back->second,front->second});}
        }
        auto field=propagate_sky_levels(lo,width,height,depth,
            [&](Vec3 p) {
                const int dx=int(p.x-base.x)+16,dy=int(p.y-base.y)+16,dz=int(p.z-base.z)+16;
                auto chunk=local.chunks[(dx>>4)+3*((dz>>4)+3*(dy>>4))];if(!chunk)return true;
                auto v=chunk->blocks[index(dx&15,dy&15,dz&15)];return v!=air && !is_sky_translucent(v);
            },
            [&](Vec3 p) {
                const auto& col=columns[std::size_t(p.x-lo.x)+std::size_t(width)*std::size_t(p.z-lo.z)];
                if(!col.known || p.y<=col.solid)return std::uint8_t(0);
                auto d=col.rim_known?std::clamp<std::int64_t>(col.rim-p.y,0,26):0;
                return std::min<std::uint8_t>(col.filtered && p.y<=col.top?9:15,std::uint8_t(15-d/2));
            });
        if(!field)return {};
        auto result=std::make_shared<const SkyField>(std::move(*field));
        {
            std::lock_guard sky_lock(sky_memo_->mutex);
            if(sky_memo_->chunks.size()>=256 && !sky_memo_->chunks.contains(c))sky_memo_->chunks.erase(sky_memo_->chunks.begin());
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
            if(light_memo_->chunks.size()>=128 && light_memo_->chunks.find(c)==light_memo_->chunks.end())light_memo_->chunks.erase(light_memo_->chunks.begin());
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
    std::shared_ptr<const SkyField> sky_;bool attempted_=false,has_column_;
public:
    MeshLighting(const Cache& cache,Vec3 chunk,const LightCells& rgb,const Cache::MeshNeighborhood& neighborhood)
        :cache_(cache),chunk_(chunk),rgb_(rgb),neighborhood_(neighborhood),has_column_(neighborhood_.sky[4]!=nullptr) {}
    MeshLighting(const Cache& cache,Vec3 chunk,const LightCells& rgb)
        :MeshLighting(cache,chunk,rgb,cache.neighborhood(chunk)) {}
    std::uint8_t sun(Vec3 p) {
        if(!has_column_)return 15; // same bright fallback as a missing SkyField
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

namespace {
struct Vector { double x,y,z; };
Vector operator+(Vector a, Vector b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Vector operator*(Vector a, double k) { return {a.x*k,a.y*k,a.z*k}; }
Vector normalize(Vector a) { auto l=std::sqrt(a.x*a.x+a.y*a.y+a.z*a.z); return a*(1.0/l); }
Vector look(double yaw, double pitch) { return {std::sin(yaw)*std::cos(pitch),std::sin(pitch),std::cos(yaw)*std::cos(pitch)}; }
class Network {
    struct Entry { std::shared_ptr<const CachedChunk> chunk; Clock::time_point updated; std::int64_t revision; };
    std::mutex mutex_;
    std::shared_ptr<const ChunkOrderView> order_snapshot_;
    std::shared_ptr<const Cache> snapshot_ = std::make_shared<Cache>();
    struct Edit { Vec3 position; int radius; Voxel material; std::uint64_t entity_id=0,entity_revision=0; };
    std::deque<Edit> edits_;
    Vec3 centre_{0,2,0};
    int radius_=4;
    Point position_{8,40,8}, spawn_{};
    bool spawn_ready_=false;
    int terrain_version_=0; // zero means the server did not provide world metadata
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
    std::atomic<bool> running_{true}, connected_{false};
    std::thread thread_;
    unsigned port_;
    std::string host_;
    std::shared_ptr<LocalTransport> local_;
    std::shared_ptr<SecureConfig> secure_;
    SessionLog* log_;
    std::string message_ = "CONNECTING";
    void fail(const std::string& m) { if(log_)log_->write("network_error",{{"message",m}}); std::lock_guard lock(mutex_); message_=m; connected_=false; }
    void run() {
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
        std::string response;
        if (!request("HELLO 11",response)) { close_fd(); fail("PROTOCOL ERROR"); return; }
        if(response!="OK VOXGIE 11" && response!="OK VOXGIE 10" && response!="OK VOXGIE 9" && response!="OK VOXGIE 8")
            if(!request("HELLO 10",response)) { close_fd(); fail("PROTOCOL ERROR"); return; }
        bool angular_mode=response=="OK VOXGIE 11" || response=="OK VOXGIE 10";
        if(!angular_mode && response!="OK VOXGIE 9" && response!="OK VOXGIE 8")
            if(!request("HELLO 9",response)) {close_fd();fail("PROTOCOL ERROR");return;}
        const bool entity_mode=angular_mode || response=="OK VOXGIE 9";
        if(!entity_mode && response!="OK VOXGIE 8") {
            if(!request("HELLO",response) || response!="OK VOXGIE 8") { close_fd(); fail("PROTOCOL ERROR"); return; }
        }
        {std::lock_guard lock(mutex_); entities_ready_=!entity_mode;}
        if(!request("WORLD_INFO",response)) {close_fd();fail("WORLD INFO ERROR");return;}
        if(response.starts_with("OK ")) {
            int version=0;auto [end,error]=std::from_chars(response.data()+3,response.data()+response.size(),version);
            if(error!=std::errc{} || end!=response.data()+response.size() || version<1 || version>7) {close_fd();fail("WORLD INFO ERROR");return;}
            std::lock_guard lock(mutex_);terrain_version_=version;
        } else if(response!="ERR command") {close_fd();fail("WORLD INFO ERROR");return;}
        if (!request("JOIN",response)) { close_fd(); fail("JOIN FAILED"); return; }
        std::uint64_t id=0; Point spawn;
        if (!parse_player_join(response,id,spawn)) { close_fd(); fail("JOIN FAILED"); return; }
        { std::lock_guard lock(mutex_); spawn_=position_=spawn; player_id_=id; spawn_ready_=true; connected_=true; message_="CONNECTED"; }
        bool social_available=true;
        if(!nickname_.empty()) {
            if(!request("SOCIAL_NICK "+social_hex(nickname_),response)) {close_fd();fail("CONNECTION LOST");return;}
            if(response=="ERR command")social_available=false;
            else if(response!="OK") {std::lock_guard lock(mutex_);social_notice_="NICKNAME REJECTED - USING DEFAULT";message_=social_notice_;}
        }
        if(!social_available) {std::lock_guard lock(mutex_);social_status_=0;}
        std::uint64_t social_cursor=0;int social_ping=-1;std::vector<SocialPlayer> logged_social_players;
        auto last_social=Clock::time_point{},last_chat_send=Clock::time_point{};
        auto last_state=Clock::time_point{}, last_revision_check=Clock::time_point{},last_entities=Clock::time_point{};
        EntityStream entity_stream(angular_mode);
        bool chunk_entity_supported=entity_mode,chunk_sky_supported=entity_mode,state_entity_supported=entity_mode;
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
        Cache live_cache;
        std::uint64_t cache_generation=0, snapshot_generation=0;
        Clock::time_point last_snapshot{};
        bool snapshot_published=false;
        auto publish_cache_snapshot=[&](bool force) {
            if(cache_generation==snapshot_generation && !lod_edits_dirty)return;
            const auto now=Clock::now();
            if(!force && snapshot_published && now-last_snapshot<std::chrono::milliseconds(100))return;
            std::shared_ptr<const Cache> next;
            if(cache_generation!=snapshot_generation) {
                next=std::make_shared<const Cache>(live_cache);
                snapshot_generation=cache_generation;
                snapshot_published=!next->empty();
            }
            std::shared_ptr<const LodEditSnapshot> next_edits;
            const bool update_edits=lod_edits_dirty;
            if(update_edits) {next_edits=build_lod_edits();lod_edits_dirty=false;}
            last_snapshot=now;
            std::lock_guard lock(mutex_);
            if(next)snapshot_=std::move(next);
            if(update_edits)lod_edits_=std::move(next_edits);
        };
        std::unordered_map<Vec3,std::shared_ptr<const CachedChunk>,Vec3Hash> pending_chunks;
        struct PendingSky {Vec3 chunk;std::shared_ptr<const SkyColumn> column;bool dirty=false;};
        std::unordered_map<Vec3,PendingSky,Vec3Hash> pending_sky;
        bool sky_supported=true,sky2_supported=true;
        std::deque<Vec3> sky_refresh;
        std::unordered_set<Vec3,Vec3Hash> sky_queued;
        auto queue_sky=[&](Vec3 c) {c.y=0;if(sky_queued.insert(c).second)sky_refresh.push_back(c);};
        auto parse_sky=[&](const std::string& data,bool filtered) -> std::shared_ptr<const SkyColumn> {
            std::istringstream in(data);std::string tag,extra;auto column=std::make_shared<SkyColumn>();
            if(!(in>>tag) || tag!="OK")return {};
            auto read_heights=[&](auto& values) {for(auto& h:values)if(!(in>>h) || h < -vertical_coordinate_limit-1 || h>=vertical_coordinate_limit)return false;return true;};
            if(!read_heights(column->heights))return {};
            if(filtered) {
                if(!read_heights(column->solid))return {};
                for(std::size_t i=0;i<256;++i)if(column->solid[i]>column->heights[i])return {};
                column->filtered=true;
            }
            if(in>>extra)return {};
            return column;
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
            live_cache.set_sky(c,std::move(column));++cache_generation;
            publish_cache_snapshot(false);
            return true;
        };
        static const auto empty_entities=std::make_shared<const EntitySnapshot>();
        std::shared_ptr<const EntitySnapshot> published_entities=empty_entities;
        auto publish_entities=[&] {
            const bool complete=entity_stream.complete();
            if(!complete) {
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
            if(geometry_changed && sky_supported)for(auto c:live_cache.sky_keys())queue_sky(c);
            for(const auto& [coord,chunk]:pending_chunks) if(chunks.contains(coord)) {live_cache.set(coord,chunk);++cache_generation;}
            for(const auto& [coord,sky]:pending_sky) if(chunks.contains(sky.chunk)) {
                live_cache.set_sky(coord,sky.column);++cache_generation;
                if(sky_supported && (geometry_changed || sky.dirty))queue_sky(coord);
            }
            const bool had_pending=!pending_chunks.empty() || !pending_sky.empty();
            if(had_pending) {pending_chunks.clear();pending_sky.clear();}
            std::shared_ptr<const Cache> next_cache;
            const auto now=Clock::now();
            const bool due=(had_pending && geometry_changed) || !snapshot_published || now-last_snapshot>=std::chrono::milliseconds(100);
            if(cache_generation!=snapshot_generation && due) {
                next_cache=std::make_shared<const Cache>(live_cache);
                snapshot_generation=cache_generation;
                last_snapshot=now;
                snapshot_published=!next_cache->empty();
            }
            std::shared_ptr<const LodEditSnapshot> next_edits;
            const bool update_edits=(lod_edits_dirty && due);
            if(update_edits) {next_edits=build_lod_edits();lod_edits_dirty=false;last_snapshot=now;}
            published_entities=objects;
            std::lock_guard lock(mutex_);
            entities_ready_=true;
            if(next_cache)snapshot_=std::move(next_cache);
            if(update_edits)lod_edits_=std::move(next_edits);
            entities_=std::move(objects);
        };
        std::uint64_t world_revision=0; bool revision_seen=false;
        Vec3 scan_centre{10000,10000,10000}; int scan_radius=-1; std::shared_ptr<const ChunkOrderView> order;
        std::size_t cursor=0; std::deque<Vec3> refresh;
        std::array<std::shared_ptr<const CachedChunk>,max_material+1> uniform;
        for (int i=0;i<=max_material;++i) { auto c=std::make_shared<CachedChunk>(); c->blocks.fill(static_cast<Voxel>(i)); c->empty=(i==0); c->uniform=i; if(i>=red_lamp) c->index_lamps(); uniform[i]=c; }
        while (running_) {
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
            const auto now=Clock::now();
            const bool entity_due=entity_stream.refresh_needed() || now-last_entities>=std::chrono::milliseconds(100);
            const bool state_due=now-last_state>=std::chrono::milliseconds(100);
            if(state_entity_supported && ((entity_due && now-last_state>=std::chrono::milliseconds(50)) ||
                                          (state_due && now-last_entities>=std::chrono::milliseconds(50)))) {
                Point pos; {std::lock_guard lock(mutex_);pos=position_;}
                auto args=" "+std::to_string(pos.x)+" "+std::to_string(pos.y)+" "+std::to_string(pos.z);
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
            if(entity_mode && (entity_stream.refresh_needed() || Clock::now()-last_entities>=std::chrono::milliseconds(100))) {
                if(!request("ENTITY_LIST",response) || !entity_stream.apply_list(response)) {fail("ENTITY LIST ERROR");break;}
                publish_entities();last_entities=Clock::now();
            }
            if(entity_mode) if(auto cmd=entity_stream.next_page()) {
                if(!request(*cmd,response) || !entity_stream.apply_page(response)) {fail("ENTITY PAGE ERROR");break;}
                publish_entities();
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
                        if(sky_supported)for(auto c:live_cache.sky_keys())queue_sky(c);
                        for(auto& [coord,sky]:pending_sky)sky.dirty=true;
                        for(auto& [coord,entry]:chunks) if(entry.updated!=Clock::time_point{}) { entry.updated=Clock::time_point{}; refresh.push_back(coord); }
                    } else if(tag=="OK") {
                        unsigned count=0; if(!(changes>>count) || count>change_history_limit) { fail("REVISION ERROR"); break; }
                        std::vector<Vec3> changed; changed.reserve(count); bool valid=true;
                        for(unsigned i=0;i<count;++i) { Vec3 c; if(!(changes>>c.x>>c.y>>c.z) || !valid_chunk_position(c)) { valid=false; break; } changed.push_back(c); }
                        if(!valid || (changes>>extra)) { fail("REVISION ERROR"); break; }
                        for(auto c:changed) { if(sky_supported && live_cache.sky_column(c))queue_sky(c); auto sky=pending_sky.find({c.x,0,c.z});if(sky!=pending_sky.end())sky->second.dirty=true; auto it=chunks.find(c); if(it!=chunks.end() && it->second.updated!=Clock::time_point{}) { it->second.updated=Clock::time_point{}; refresh.push_back(c); } }
                    } else { fail("REVISION ERROR"); break; }
                    world_revision=next;
                }
                last_revision_check=Clock::now();
                { std::lock_guard lock(mutex_); ++stats_.revision_checks; }
            }
            if (Clock::now()-last_state >= std::chrono::milliseconds(100)) {
                Point pos; { std::lock_guard lock(mutex_); pos=position_; }
                auto state="STATE "+std::to_string(pos.x)+" "+std::to_string(pos.y)+" "+std::to_string(pos.z);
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
                scan_centre=current_centre; scan_radius=current_radius;
                order=std::make_shared<const ChunkOrderView>(scan_centre,scan_radius); cursor=0;
                { std::lock_guard lock(mutex_); order_snapshot_=order; }
                prune_cached_chunks(chunks,old_centre,old_radius,scan_centre,scan_radius,[&](Vec3 c) {live_cache.set(c,{});pending_chunks.erase(c);auto sky=pending_sky.find({c.x,0,c.z});if(sky!=pending_sky.end() && sky->second.chunk==c)pending_sky.erase(sky);++cache_generation;});
                publish_cache_snapshot(false);
            }
            Vec3 target{}; int edit_radius=0; Voxel edit_material=air; std::uint64_t edit_entity=0,edit_revision=0; bool have=false, editing=false, scan_pending=false;
            {
                std::lock_guard lock(mutex_);
                if (!edits_.empty()) { target=edits_.front().position; edit_radius=edits_.front().radius; edit_material=edits_.front().material; edit_entity=edits_.front().entity_id; edit_revision=edits_.front().entity_revision; edits_.pop_front(); have=true; editing=true; }
            }
            if (!editing) {
                while (!refresh.empty() && !have) {
                    target=refresh.front(); refresh.pop_front();
                    auto it=chunks.find(target); have=it!=chunks.end() && it->second.updated==Clock::time_point{};
                }
                int scanned=0;
                while (!have && cursor<order->size() && scanned++<4096) {
                    target=(*order)[cursor++]; auto it=chunks.find(target);
                    have=it==chunks.end() || it->second.updated==Clock::time_point{};
                }
                scan_pending=cursor<order->size();
            }
            if (!have) {
                publish_cache_snapshot(false);
                if(!scan_pending) {
                    auto wait=std::chrono::milliseconds(20);
                    if(cache_generation!=snapshot_generation) {
                        auto rem=std::chrono::duration_cast<std::chrono::milliseconds>(last_snapshot+std::chrono::milliseconds(100)-Clock::now());
                        if(rem<wait)wait=std::max(std::chrono::milliseconds(1),rem);
                    }
                    std::this_thread::sleep_for(wait);
                }
                continue;
            }
            if (editing) {
                auto cmd=edit_entity ? "ENTITY_BREAK "+std::to_string(edit_entity)+" "+std::to_string(edit_revision)+" "+std::to_string(target.x)+" "+std::to_string(target.y)+" "+std::to_string(target.z)+" "+std::to_string(edit_radius) : std::string(edit_material==air?"BREAK ":"PLACE ")+std::to_string(target.x)+" "+std::to_string(target.y)+" "+std::to_string(target.z)+" "+std::to_string(edit_material==air?edit_radius:int(edit_material));
                if (!request(cmd,response)) { fail("CONNECTION LOST"); break; }
                if(entity_mode) last_entities=Clock::time_point{};
                if (response!="OK" && !response.starts_with("OK ")) {
                    std::lock_guard lock(mutex_);
                    if(response=="ERR forbidden") message_="READ ONLY - EDIT DENIED";
                    else if(response=="ERR rate") message_="EDIT RATE LIMITED - TRY AGAIN";
                    else if(response=="ERR capacity") message_="EDIT BLOCKED - WORLD OR BODY LIMIT";
                    else if(response=="ERR moving") message_="EDIT BLOCKED - ROTATED BODY";
                    else message_="EDIT FAILED - SERVER ERROR";
                    continue;
                }
                { std::lock_guard lock(mutex_); message_="CONNECTED"; }
                if(edit_entity)continue;
                target=address_of(target).chunk;
            }
            const bool missing_sky=sky_supported && !live_cache.sky_column(target);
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
                   (!local_reply.same && ((local_reply.uniform<0 && !local_reply.chunk) || local_reply.uniform>max_material || (local_reply.uniform>=0 && local_reply.chunk))) ||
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
                    bundled_sky=parse_sky(response.substr(first+3,second-first-3),true);
                    if(!bundled_sky || !entity_stream.apply_list(response.substr(second+3))) {fail("CHUNK BUNDLE ERROR");break;}
                    response=response.substr(2,first-2);last_entities=Clock::now();bundled=true;
                }
            }
            if(!bundled) {
                if(missing_sky && !refresh_sky(target)) {fail("SKY ERROR");break;}
                if(!request(std::string(chunk_entity_supported?"CHUNK_ENTITY":"CHUNK_PACK")+args,response)) {fail("CHUNK ERROR");break;}
                if(chunk_entity_supported && response=="ERR command") {
                    chunk_entity_supported=false;
                    if(!request("CHUNK_PACK"+args,response)) {fail("CHUNK ERROR");break;}
                }
                if(chunk_entity_supported) {
                    auto separator=response.find(" | ");
                    if(!response.starts_with("C ") || separator==std::string::npos || !entity_stream.apply_list(response.substr(separator+3))) {fail("ENTITY LIST ERROR");break;}
                    response=response.substr(2,separator-2);last_entities=Clock::now();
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
                chunk=local_reply.uniform>=0?uniform[static_cast<std::size_t>(local_reply.uniform)]:std::move(local_reply.chunk);
            } else {
                auto sep=response.find(' ',3);
                if (response.substr(0,3)!="OK " || sep==std::string::npos) { fail("CHUNK ERROR"); break; }
                auto [end,ec]=std::from_chars(response.data()+3,response.data()+sep,revision);
                if(ec!=std::errc{} || end!=response.data()+sep || revision<0) { fail("CHUNK ERROR"); break; }
                auto payload=response.substr(sep+1);
                if(payload.starts_with("U ")) {
                    int material=-1;
                    auto [end_material,error]=std::from_chars(payload.data()+2,payload.data()+payload.size(),material);
                    if(error!=std::errc{} || end_material!=payload.data()+payload.size() || material<0 || material>max_material) {fail("INVALID CHUNK");break;}
                    chunk=uniform[static_cast<std::size_t>(material)];
                } else {
                    if(payload.size()!=chunk_volume*2) { fail("CHUNK ERROR"); break; }
                    auto dense=std::make_shared<CachedChunk>(); bool valid=true;
                    auto hex=[](char c)->int {if(c>='0' && c<='9')return c-'0';if(c>='a' && c<='f')return c-'a'+10;return -1;};
                    for (std::size_t i=0;i<chunk_volume;++i) {
                        int hi=hex(payload[i*2]),lo=hex(payload[i*2+1]);int value=hi*16+lo;
                        if(hi<0 || lo<0 || value>max_material) {valid=false;break;}
                        dense->blocks[i]=static_cast<Voxel>(value);
                        if(value!=0) dense->empty=false;
                    }
                    if (!valid) { fail("INVALID CHUNK"); break; }
                    dense->index_lamps();chunk=dense;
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
                    std::int64_t best_d2=-1;
                    for(auto it=edited_chunks.begin();it!=edited_chunks.end();++it) {
                        const auto dx=it->first.x-scan_centre.x,dy=it->first.y-scan_centre.y,dz=it->first.z-scan_centre.z;
                        const auto d2=dx*dx+dy*dy+dz*dz;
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
                publish_entities();
            } else {
                chunks[target]={chunk,Clock::now(),revision};
                live_cache.set(target,chunk);
                ++cache_generation;
                {std::lock_guard lock(mutex_); ++stats_.full_chunks;}
                publish_cache_snapshot(false);
            }
        }
        close_fd(); connected_=false;
    }
public:
    explicit Network(unsigned port,std::string host="127.0.0.1",std::shared_ptr<LocalTransport> local={},SessionLog* log=nullptr,std::string nickname={},std::shared_ptr<SecureConfig> secure={}) : nickname_(std::move(nickname)),port_(port),host_(std::move(host)),local_(std::move(local)),secure_(std::move(secure)),log_(log) { thread_=std::thread(&Network::run,this); }
    ~Network() { running_=false; if(local_) local_->close(); if (thread_.joinable()) thread_.join(); }
    void update(Vec3 c, Point p, int radius) { std::lock_guard lock(mutex_); centre_=c; position_=p; radius_=radius; }
    bool take_spawn(Point& p) { std::lock_guard lock(mutex_); if(!spawn_ready_) return false; p=spawn_; spawn_ready_=false; return true; }
    std::shared_ptr<const Cache> snapshot(std::string& message, std::vector<RemotePlayer>* players=nullptr, NetworkStats* stats=nullptr, std::shared_ptr<const EntitySnapshot>* entities=nullptr, bool* ready=nullptr) {
        std::lock_guard lock(mutex_);
        message=message_; if(players) *players=players_; if(stats) *stats=stats_; if(entities)*entities=entities_;if(ready)*ready=entities_ready_;return snapshot_;
    }
    std::shared_ptr<const EntitySnapshot> entity_snapshot(bool& ready) {std::lock_guard lock(mutex_);ready=entities_ready_;return entities_;}
    void remove_entity(std::uint64_t id,std::uint64_t revision,Vec3 p,int radius) {std::lock_guard lock(mutex_);if(edits_.size()<16)edits_.push_back({p,radius,air,id,revision});else message_="EDIT QUEUE FULL";}
    std::shared_ptr<const ChunkOrderView> order_snapshot() { std::lock_guard lock(mutex_); return order_snapshot_; }
    void remove(Vec3 p, int radius) { std::lock_guard lock(mutex_); if (edits_.size()<16) edits_.push_back({p,radius,air}); else message_="EDIT QUEUE FULL"; }
    void place(Vec3 p,Voxel material) { std::lock_guard lock(mutex_); if(edits_.size()<16) edits_.push_back({p,0,material}); else message_="EDIT QUEUE FULL"; }
    int terrain_version() {std::lock_guard lock(mutex_);return terrain_version_;}
    void lod_state(TerrainVersion& version,std::shared_ptr<const LodEditSnapshot>& edits) {
        std::lock_guard lock(mutex_);
        version=(terrain_version_>=1 && terrain_version_<=7)?static_cast<TerrainVersion>(terrain_version_):TerrainVersion::biomes;
        edits=lod_edits_;
    }
    void social_snapshot(std::vector<SocialPlayer>& players,std::vector<SocialMessage>& messages,int& status,std::uint64_t* self=nullptr,std::string* notice=nullptr) {std::lock_guard lock(mutex_);players=social_players_;messages.assign(social_messages_.begin(),social_messages_.end());status=social_status_;if(self)*self=player_id_;if(notice)*notice=social_notice_;}
    bool send_chat(std::string text) {std::lock_guard lock(mutex_);if(social_status_!=1 || !valid_chat(text) || outgoing_chat_.size()>=8)return false;outgoing_chat_.push_back(std::move(text));return true;}
    bool connected() const { return connected_; }
};
std::string biome_label(int version,Vec3 pos) {
    if(version==0)return "UNKNOWN";
    if(version!=static_cast<int>(TerrainVersion::biomes))return "NONE (LEGACY WORLD)";
    switch(biome_at(pos.x,pos.z)) {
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
    if(current->uniform>0 && current->uniform!=int(water)) {
        bool enclosed=true;
        for(std::size_t idx:std::array<std::size_t,6>{12,14,4,22,10,16}) {
            auto n=neighborhood.chunks[idx];if(!n || n->uniform<=0 || n->uniform==int(water)) {enclosed=false;break;}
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
template<class Vertex> class TerrainMeshWorker {
public:
    using Signature=std::array<std::uint64_t,36>;
    struct Result {Vec3 coord;Signature signature;std::vector<Vertex> vertices;std::exception_ptr error;};
    static constexpr std::size_t default_limit=8;
    static std::size_t recommended_threads() noexcept {
        const unsigned hc=std::thread::hardware_concurrency();
        return std::clamp<unsigned>(hc>2 ? hc/2 : 2u, 2u, 4u);
    }
private:
    struct Job {Vec3 coord;Signature signature;std::shared_ptr<const Cache> snapshot;};
    std::size_t limit_=default_limit;
    std::mutex mutex_;std::condition_variable wake_;std::deque<Job> jobs_;std::deque<Result> ready_;
    std::unordered_set<Vec3,Vec3Hash> pending_;bool stopping_=false;
    std::function<std::vector<Vertex>(const std::vector<MeshQuad>&)> encode_;
    std::vector<std::thread> threads_;
    void run() {
        for(;;) {
            Job job;
            {std::unique_lock lock(mutex_);wake_.wait(lock,[&]{return stopping_ || !jobs_.empty();});
             if(stopping_)return;job=std::move(jobs_.front());jobs_.pop_front();}
            Result result{job.coord,job.signature,{},{}};
            try {auto faces=build_terrain_mesh(*job.snapshot,job.coord);result.vertices=encode_(faces);}catch(...) {result.error=std::current_exception();}
            {std::lock_guard lock(mutex_);if(stopping_)return;ready_.push_back(std::move(result));}
        }
    }
public:
    explicit TerrainMeshWorker(std::function<std::vector<Vertex>(const std::vector<MeshQuad>&)> encode,
                               std::size_t thread_count=1,
                               std::size_t queue_limit=default_limit)
        : limit_(std::max<std::size_t>(1,queue_limit)), encode_(std::move(encode)) {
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
    bool submit(Vec3 c,Signature sig,std::shared_ptr<const Cache> snapshot,bool* full_out=nullptr) {
        {
            std::lock_guard lock(mutex_);
            if(pending_.size()>=limit_ || pending_.contains(c)) {
                if(full_out)*full_out=pending_.size()>=limit_;
                return false;
            }
            auto [it,inserted]=pending_.insert(c);(void)inserted;
            try {jobs_.push_back({c,sig,std::move(snapshot)});}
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
    struct Result {std::uint64_t id=0,revision=0;Vec3 anchor{};std::vector<Vertex> vertices;std::exception_ptr error;};
private:
    static constexpr std::size_t limit=4;
    std::mutex mutex_;std::condition_variable wake_;
    std::deque<std::shared_ptr<const EntityReplica>> jobs_;std::deque<Result> ready_;
    std::unordered_set<std::uint64_t> pending_;bool stopping_=false;
    std::function<std::vector<Vertex>(const EntityMesh&)> encode_;std::thread thread_;
    void run() {
        for(;;) {
            std::shared_ptr<const EntityReplica> entity;
            {std::unique_lock lock(mutex_);wake_.wait(lock,[&]{return stopping_ || !jobs_.empty();});
             if(stopping_)return;entity=std::move(jobs_.front());jobs_.pop_front();}
            Result result;result.id=entity->id();result.revision=entity->revision();
            try {auto mesh=mesh_entity(*entity);result.anchor=mesh.anchor;result.vertices=encode_(mesh);}catch(...) {result.error=std::current_exception();}
            {std::lock_guard lock(mutex_);if(stopping_)return;ready_.push_back(std::move(result));}
        }
    }
public:
    explicit EntityMeshWorker(std::function<std::vector<Vertex>(const EntityMesh&)> encode):encode_(std::move(encode)),thread_(&EntityMeshWorker::run,this) {}
    ~EntityMeshWorker() {{std::lock_guard lock(mutex_);stopping_=true;jobs_.clear();}wake_.notify_one();thread_.join();}
    bool submit(std::shared_ptr<const EntityReplica> e) {
        std::lock_guard lock(mutex_);if(pending_.size()>=limit || pending_.contains(e->id()))return false;
        pending_.insert(e->id());jobs_.push_back(std::move(e));wake_.notify_one();return true;
    }
    void discard_stale(const std::unordered_map<std::uint64_t,std::uint64_t>& revisions) {
        std::lock_guard lock(mutex_);
        auto valid=[&](std::uint64_t id,std::uint64_t revision) {auto it=revisions.find(id);return it!=revisions.end() && it->second==revision;};
        for(auto it=jobs_.begin();it!=jobs_.end();) {
            if(!valid((*it)->id(),(*it)->revision())) {pending_.erase((*it)->id());it=jobs_.erase(it);}else ++it;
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
            if(!entity->rotation_pivot())centre.y-=entity->offset_y();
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
#ifdef VOXGIE_HEADLESS_TEST
std::uint32_t rgb(int r,int g,int b) { return 0xff000000u|(std::uint32_t(std::clamp(r,0,255))<<16)|(std::uint32_t(std::clamp(g,0,255))<<8)|std::clamp(b,0,255); }
#endif
#include "gl_scene.inc"
#ifdef VOXGIE_VULKAN_FIXTURE
#include "vulkan_scene.inc"
#endif
#ifdef VOXGIE_HEADLESS_TEST
// Integration fixtures exercise game logic without a display or graphics driver.
#include "../tests/software_scene_fixture.inc"
#endif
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
G(' ',"00000000000000000000000000000000000") G('_',"00000000000000000000000000000011111") G('?',"01110100010000100010001000000000100")
G('!',"00100001000010000100001000000000100") G(',',"00000000000000000000001100010001000") G('+',"00000001000010011111001000010000000")
G('=',"00000000001111100000111110000000000") G('(',"00010001000100001000010000010000010") G(')',"01000001000001000010000100010001000")
G('-',"00000000000000011111000000000000000") G('.',"00000000000000000000000000011000110") G(':',"00000001100011000000001100011000000") G('/',"00001000100001000100010001000010000")
#undef G
    case 0x22: return "01010010100000000000000000000000000";
    case 0x27: return "00100001000000000000000000000000000";
    case 0x23: return "01010111110101001010111110101000000";
    case 0x24: return "00100011111010001110001011111000100";
    case 0x25: return "11001110100010001000101100011000000";
    case 0x26: return "01100100101010001000101011001001101";
    case 0x2a: return "00000101010111011111011101010100000";
    case 0x3b: return "00000001100011000000001100010001000";
    case 0x3c: return "00010001000100010000010000010000010";
    case 0x3e: return "01000001000001000001000100010001000";
    case 0x40: return "01110100011011110101101111000001111";
    case 0x5b: return "01110010000100001000010000100001110";
    case 0x5d: return "01110000100001000010000100001001110";
    case 0x5c: return "10000010000100000100000100001000001";
    case 0x5e: return "00100010101000100000000000000000000";
    case 0x60: return "01000001000000000000000000000000000";
    case 0x7b: return "00010001000010001000001000010000010";
    case 0x7c: return "00100001000010000100001000010000100";
    case 0x7d: return "01000001000010000010001000010001000";
    case 0x7e: return "00000000000100110110000000000000000";
    default: return "01110100010000100010001000000000100";
    }
}

const char* social_glyph(std::uint32_t cp) {
    if(cp>='a' && cp<='z')cp-=32;
    if(cp>=0x430 && cp<=0x44f)cp-=0x20;
    if(cp==0x451)cp=0x401;
    if(cp<128)return glyph(static_cast<char>(cp));
    switch(cp) {
        case 0x410: return "01110100011000111111100011000110001";
        case 0x411: return "11111100001000011110100011000111110";
        case 0x412: return "11110100011000111110100011000111110";
        case 0x413: return "11111100001000010000100001000010000";
        case 0x414: return "00111010010100101001111111000110001";
        case 0x415: return "11111100001000011110100001000011111";
        case 0x401: return "01010000001111110000111101000011111";
        case 0x416: return "10101101010111000100011101010110101";
        case 0x417: return "11110000010000101110000010000111110";
        case 0x418: return "10001100011001110101110011000110001";
        case 0x419: return "01010001001000110011101011100110001";
        case 0x41a: return "10001100101010011000101001001010001";
        case 0x41b: return "00111010010100101001010011000110001";
        case 0x41c: return "10001110111010110101100011000110001";
        case 0x41d: return "10001100011000111111100011000110001";
        case 0x41e: return "01110100011000110001100011000101110";
        case 0x41f: return "11111100011000110001100011000110001";
        case 0x420: return "11110100011000111110100001000010000";
        case 0x421: return "01111100001000010000100001000001111";
        case 0x422: return "11111001000010000100001000010000100";
        case 0x423: return "10001100010101000100001000100010000";
        case 0x424: return "00100011101010110101011100010000100";
        case 0x425: return "10001100010101000100010101000110001";
        case 0x426: return "10001100011000110001100011111100001";
        case 0x427: return "10001100011000101111000010000100001";
        case 0x428: return "10101101011010110101101011010111111";
        case 0x429: return "10101101011010110101111110000100001";
        case 0x42a: return "11000010000100001110010010100101110";
        case 0x42b: return "10001100011000111101100111001111101";
        case 0x42c: return "10000100001000011110100011000111110";
        case 0x42d: return "11110000010000101111000010000111110";
        case 0x42e: return "10010101011010111101101011010110010";
        case 0x42f: return "01111100011000101111001010100110001";
    default:return glyph('?');
    }
}
void text(SDL_Renderer* r,int x,int y,const std::string& s,int scale,SDL_Color color) {
    SDL_SetRenderDrawColor(r,color.r,color.g,color.b,color.a);int start=x;
    // Submit horizontal runs as one batch rather than one renderer command
    // per lit font pixel. Runs are disjoint, preserving alpha blending.
    std::vector<SDL_Rect> runs;runs.reserve(s.size()*8);
    for(std::size_t i=0;i<s.size();) {
        unsigned char ch=static_cast<unsigned char>(s[i++]);
        if(ch=='\n') {x=start;y+=9*scale;continue;}
        std::uint32_t cp=ch;
        if((ch==0xd0 || ch==0xd1) && i<s.size() && (static_cast<unsigned char>(s[i])&0xc0)==0x80)cp=((ch&31u)<<6)|(static_cast<unsigned char>(s[i++])&63u);
        else if(ch>=128)cp='?';
        const char* p=social_glyph(cp);
        for(int row=0;row<7;++row)for(int col=0;col<5;) {
            if(p[row*5+col]!='1') {++col;continue;}
            int first=col;while(col<5 && p[row*5+col]=='1')++col;
            runs.push_back({x+first*scale,y+row*scale,(col-first)*scale,scale});
        }
        x+=6*scale;
    }
    if(!runs.empty())SDL_RenderFillRects(r,runs.data(),static_cast<int>(runs.size()));
}
void erase_last_utf8(std::string& value) {
    if(value.empty())return;
    std::size_t i=value.size()-1;
    while(i>0 && (static_cast<unsigned char>(value[i])&0xc0)==0x80)--i;
    value.erase(i);
}
void rect(SDL_Renderer* r,int x,int y,int w,int h,SDL_Color c) { SDL_SetRenderDrawColor(r,c.r,c.g,c.b,c.a);SDL_Rect a{x,y,w,h};SDL_RenderFillRect(r,&a); }
bool save_screenshot(SDL_Renderer* renderer, const char* path) {
    int width=0,height=0;
    if (SDL_GetRendererOutputSize(renderer,&width,&height)!=0 || width<=0 || height<=0 || width>16384 || height>16384) return false;
    std::vector<std::uint32_t> data(static_cast<std::size_t>(width)*height);
    // Read the whole drawable, not only the letterboxed logical viewport.
    int logical_w=0,logical_h=0; SDL_RenderGetLogicalSize(renderer,&logical_w,&logical_h);
    SDL_RenderSetLogicalSize(renderer,0,0);
    int rc=SDL_RenderReadPixels(renderer,nullptr,SDL_PIXELFORMAT_ARGB8888,data.data(),width*4);
    SDL_RenderSetLogicalSize(renderer,logical_w,logical_h);
    if (rc!=0) return false;
    std::ofstream out(path,std::ios::binary); out<<"P6\n"<<width<<" "<<height<<"\n255\n";
    for(auto p:data) { char c[3]={char(p>>16),char(p>>8),char(p)};out.write(c,3); }
    return bool(out);
}
}
int main(int argc,char** argv) {
    unsigned port=0, smoke_seconds=3; std::string screenshot, early_screenshot, host="127.0.0.1"; bool exercise=false, fly_smoke=false, graphics_smoke=false, debug_smoke=false, brush_smoke=false, jump_smoke=false, gl_smoke=false, external=false, menu_smoke=false, experimental_smoke=false, loading_smoke=false, lan_smoke=false, discover_smoke=false, social_smoke=false, social_menu_smoke=false;
    std::filesystem::path world_path, settings_path, secure_key,cert_file,private_file,server_cert; std::string nickname_override,secure_identity; bool session_logging=true;
    for(int i=1;i<argc;++i) {
        std::string arg=argv[i];
        if(arg=="--port" && i+1<argc) { try { auto s=std::string(argv[++i]); std::size_t n; auto p=std::stoul(s,&n); if(n!=s.size()||p==0||p>65535) throw std::out_of_range("port"); port=static_cast<unsigned>(p); external=true; } catch(...) { std::cerr<<"Invalid port\n";return 1; } }
        else if(arg=="--host" && i+1<argc) host=argv[++i];
        else if(arg=="--secure-key") {
            if(i+1>=argc || !secure_key.empty() || !argv[i+1][0] || std::string(argv[i+1]).starts_with("--")) {std::cerr<<"--secure-key requires one key file\n";return 1;}
            secure_key=argv[++i];
        }
        else if(arg=="--certificate" || arg=="--private-key" || arg=="--server-cert") {
            auto& path=arg=="--certificate"?cert_file:arg=="--private-key"?private_file:server_cert;
            if(i+1>=argc || !path.empty() || !argv[i+1][0] || std::string(argv[i+1]).starts_with("--")) {std::cerr<<arg<<" requires one file\n";return 1;}
            path=argv[++i];
        }
        else if(arg=="--identity") {
            if(i+1>=argc || !secure_identity.empty() || !voxgie::valid_secure_identity(argv[i+1])) {std::cerr<<"--identity requires one valid identity\n";return 1;}
            secure_identity=argv[++i];
        }
        else if(arg=="--nickname" && i+1<argc) {nickname_override=argv[++i];if(!valid_nickname(nickname_override)) {std::cerr<<"Invalid nickname\n";return 1;}}
        else if(arg=="--no-session-log") session_logging=false;
        else if(arg=="--world" && i+1<argc) world_path=argv[++i];
        else if(arg=="--settings" && i+1<argc) settings_path=argv[++i];
        else if(arg=="--smoke" && i+1<argc) screenshot=argv[++i];
        else if(arg=="--smoke-seconds" && i+1<argc) {
            try { auto n=std::stoul(argv[++i]); if(n<1 || n>60) throw std::out_of_range("duration"); smoke_seconds=static_cast<unsigned>(n); }
            catch(...) { std::cerr<<"Invalid smoke duration\n";return 1; }
        }
        else if(arg=="--early-smoke" && i+1<argc) early_screenshot=argv[++i];
        else if(arg=="--exercise") exercise=true;
        else if(arg=="--fly-smoke") fly_smoke=true;
        else if(arg=="--graphics-smoke") graphics_smoke=true;
        else if(arg=="--debug-smoke") debug_smoke=true;
        else if(arg=="--brush-smoke") brush_smoke=true;
        else if(arg=="--jump-smoke") jump_smoke=true;
        else if(arg=="--gl-smoke") gl_smoke=true;
        else if(arg=="--menu-smoke") menu_smoke=true;
        else if(arg=="--experimental-smoke") experimental_smoke=true;
        else if(arg=="--loading-smoke") loading_smoke=true;
        else if(arg=="--lan-smoke") lan_smoke=true;
        else if(arg=="--discover-smoke") discover_smoke=true;
        else if(arg=="--social-smoke") social_smoke=true;
        else if(arg=="--social-menu-smoke") {social_menu_smoke=true;social_smoke=true;}
        else { std::cerr<<"Usage: voxgie_game [--port PORT] [--smoke screenshot.ppm]\n";return 1; }
    }
    if ((exercise || fly_smoke || graphics_smoke || debug_smoke || brush_smoke || jump_smoke || gl_smoke || menu_smoke || experimental_smoke || loading_smoke || lan_smoke || discover_smoke || social_smoke || !early_screenshot.empty()) && screenshot.empty()) { std::cerr << "--exercise requires --smoke\n"; return 1; }
    if(host!="127.0.0.1" && !external) { std::cerr<<"--host requires --port\n";return 1; }
    if (external && !world_path.empty()) { std::cerr << "--world cannot be used with --port\n"; return 1; }
    if((!secure_key.empty() || !cert_file.empty() || !private_file.empty() || !server_cert.empty()) && !external) {std::cerr<<"Secure transport requires --port\n";return 1;}
    const bool cert_mode=!cert_file.empty() || !private_file.empty() || !server_cert.empty();
    if(cert_mode && (cert_file.empty() || private_file.empty() || server_cert.empty() || !secure_key.empty() || !secure_identity.empty())) {std::cerr<<"Certificate mode requires --certificate, --private-key and --server-cert, without PSK options\n";return 1;}
    if(!secure_identity.empty() && secure_key.empty()) {std::cerr<<"--identity requires --secure-key\n";return 1;}
    std::shared_ptr<SecureConfig> secure;
    if(!secure_key.empty()) {std::string error;secure=SecureConfig::load(secure_key,false,error,secure_identity);if(!secure){std::cerr<<"Secure mode: "<<error<<'\n';return 1;}}
    if(cert_mode) {std::string error;secure=SecureConfig::load_certificates(cert_file,private_file,server_cert,false,error);if(!secure){std::cerr<<"Secure mode: "<<error<<'\n';return 1;}}
    if (settings_path.empty()) {
        try { settings_path=executable_directory(argv[0])/"settings.cfg"; }
        catch(const std::exception& e) { std::cerr<<"Settings path: "<<e.what()<<'\n'; return 1; }
    }
    SessionLog session_log("client",session_logging);
    if(session_logging && !session_log.active()) std::cerr<<"Warning: cannot open client session log\n";
    if(session_log.active()) std::cerr<<"SESSION LOG "<<session_log.path()<<std::endl;
    session_log.write("session_start",{{"role","client"},{"privacy","contains IPs and player activity"}});
    GraphicsSettings settings=load_settings(settings_path);
    if(!nickname_override.empty())settings.nickname=nickname_override;
    NetRuntime net; if (!net.ok) { std::cerr << "Socket initialization failed\n"; return 1; }
    session_log.write("hardware",{{"platform",SDL_GetPlatform()},{"cpu_cores",std::to_string(SDL_GetCPUCount())},{"system_ram_mb",std::to_string(SDL_GetSystemRAM())},{"cpu_cache_line",std::to_string(SDL_GetCPUCacheLineSize())}});
    if(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_TIMER)!=0) { session_log.write("error",{{"message","SDL init failed"},{"detail",SDL_GetError()}}); std::cerr<<"SDL: "<<SDL_GetError()<<'\n';return 1; }
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE,24);
    SDL_Window* win=SDL_CreateWindow("VoxGie 0.0.6 - prototype",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,960,540,SDL_WINDOW_RESIZABLE);
    if(!win) { session_log.write("error",{{"message","window creation failed"},{"detail",SDL_GetError()}}); std::cerr<<"Window: "<<SDL_GetError()<<'\n';SDL_Quit();return 1; }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY,"1"); // Bilinear upscaling, not a substitute for native-resolution 3D.
    auto create_renderer = [&](bool opengl) -> SDL_Renderer* {
        int index=-1;
        if (opengl) {
            for(int i=0;i<SDL_GetNumRenderDrivers();++i) { SDL_RendererInfo info{}; if(SDL_GetRenderDriverInfo(i,&info)==0 && info.name && std::string(info.name)=="opengl") { index=i; break; } }
            if(index<0) return nullptr;
        }
        const Uint32 flags=(opengl?0u:Uint32(SDL_RENDERER_ACCELERATED)) | (settings.vsync?Uint32(SDL_RENDERER_PRESENTVSYNC):0u);
        SDL_Renderer* r=SDL_CreateRenderer(win,index,flags);
        if (!r && !opengl) r=SDL_CreateRenderer(win,-1,SDL_RENDERER_SOFTWARE);
        if (r) { SDL_RenderSetLogicalSize(r,960,540); SDL_SetRenderDrawBlendMode(r,SDL_BLENDMODE_BLEND); }
        return r;
    };
    std::string graphics_message;
    std::unique_ptr<GLScene> gl_scene;
#ifdef VOXGIE_HEADLESS_TEST
    SDL_Renderer* renderer=create_renderer(settings.renderer==1);
    if(renderer && settings.renderer==1) {
        gl_scene=std::make_unique<GLScene>(win,256u*1024u*1024u,true);
        if(!gl_scene->init()) { gl_scene.reset(); SDL_DestroyRenderer(renderer); renderer=nullptr; }
    }
    if(!renderer && settings.renderer==1) { settings.renderer=0; graphics_message="OPENGL SCENE UNAVAILABLE"; renderer=create_renderer(false); }
#else
    SDL_Renderer* renderer=nullptr;
    auto try_opengl = [&] {
        renderer=create_renderer(true);
        if(!renderer)return false;
        gl_scene=std::make_unique<GLScene>(win,256u*1024u*1024u,true);
        if(gl_scene->init())return true;
        gl_scene.reset();SDL_DestroyRenderer(renderer);renderer=nullptr;return false;
    };
    if(!try_opengl()) graphics_message="OPENGL SCENE UNAVAILABLE";
    if(!renderer) std::cerr<<"No usable GPU renderer. OpenGL is required.\n";
#endif
    if(renderer) {
        SDL_RendererInfo info{};
        if(SDL_GetRendererInfo(renderer,&info)==0)session_log.write("renderer",{{"driver",info.name?info.name:"unknown"},{"max_texture_width",std::to_string(info.max_texture_width)},{"max_texture_height",std::to_string(info.max_texture_height)}});
        if(gl_scene && SDL_GL_GetCurrentContext()) {
            auto get_string=reinterpret_cast<decltype(&glGetString)>(SDL_GL_GetProcAddress("glGetString"));
            if(get_string) {
                auto value=[&](GLenum n) {auto p=get_string(n);return p?reinterpret_cast<const char*>(p):"unknown";};
                session_log.write("gpu",{{"backend","OpenGL"},{"vendor",value(GL_VENDOR)},{"device",value(GL_RENDERER)},{"version",value(GL_VERSION)}});
            }
        }
        SDL_DisplayMode mode{};if(SDL_GetCurrentDisplayMode(0,&mode)==0)session_log.write("display",{{"width",std::to_string(mode.w)},{"height",std::to_string(mode.h)},{"refresh_hz",std::to_string(mode.refresh_rate)}});
    }
    if(!renderer) { session_log.write("error",{{"message","renderer creation failed"},{"detail",SDL_GetError()}}); std::cerr<<"Renderer: "<<SDL_GetError()<<'\n';SDL_DestroyWindow(win);SDL_Quit();return 1; }
    if (settings.fullscreen && SDL_SetWindowFullscreen(win,SDL_WINDOW_FULLSCREEN_DESKTOP)!=0) {
        settings.fullscreen=false; graphics_message="FULLSCREEN UNAVAILABLE";
    }
    int rw=settings.resolution,rh=rw*9/16;
    auto make_texture = [&] { return SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,rw,rh); };
    SDL_Texture* tex=make_texture();
    if(!tex) { session_log.write("error",{{"message","texture creation failed"},{"detail",SDL_GetError()}}); std::cerr<<"Texture: "<<SDL_GetError()<<'\n';gl_scene.reset();SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();return 1; }
#ifdef VOXGIE_HEADLESS_TEST
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(rw)*rh);
#endif
    Player player; double yaw=0,pitch=-0.12;
    bool paused=false, graphics=false, experimental=false, debug=false, running=true, jump_requested=false; int dragging_slider=0, brush_radius=0; Voxel selected_lamp=red_lamp; SDL_SetRelativeMouseMode(SDL_TRUE);
    auto save_config = [&] { std::string error; if(!save_settings(settings_path,settings,error)) { graphics_message="SETTINGS SAVE FAILED"; session_log.write("error",{{"message","settings save failed"},{"detail",error}}); std::cerr<<error<<'\n'; } };
#ifdef VOXGIE_HEADLESS_TEST
    auto set_quality = [&] {
        int next = settings.resolution==240 ? 320 : settings.resolution==320 ? 400 : 240;
        int nh=next*9/16;
        {
            SDL_Texture* replacement=SDL_CreateTexture(renderer,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STREAMING,next,nh);
            if(!replacement) { graphics_message="TEXTURE CREATION FAILED"; return; }
            SDL_DestroyTexture(tex); tex=replacement;
        }
        settings.resolution=rw=next;rh=nh;
        pixels.resize(static_cast<std::size_t>(rw)*rh); graphics_message.clear(); save_config();
    };
#endif
    auto set_fullscreen = [&] {
        bool next=!settings.fullscreen;
        if(SDL_SetWindowFullscreen(win,next?SDL_WINDOW_FULLSCREEN_DESKTOP:0)!=0) { graphics_message="FULLSCREEN UNAVAILABLE"; return; }
        settings.fullscreen=next; graphics_message.clear(); save_config();
    };
    auto set_vsync = [&] {
        bool next=!settings.vsync;
        if(SDL_RenderSetVSync(renderer,next?1:0)!=0) {graphics_message="VSYNC CHANGE UNAVAILABLE";return;}
        settings.vsync=next;graphics_message.clear();save_config();
    };
    auto set_lod_distant_x2 = [&] {
        settings.lod_distant_x2=!settings.lod_distant_x2;
        if(settings.lod_distant_x2 && settings.total_distance<1024) settings.total_distance=2048;
        graphics_message.clear();
        save_config();
    };
#ifdef VOXGIE_HEADLESS_TEST
    // Private software fixture fallback; not exposed in the shipped game.
    auto set_backend = [&](int mode) {
        if(mode!=0 || mode==settings.renderer)return;
        SDL_RenderFlush(renderer);gl_scene.reset();SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);
        renderer=create_renderer(false);
        if(!renderer) {running=false;tex=nullptr;return;}
        tex=make_texture();
        if(!tex) {graphics_message="TEXTURE CREATION FAILED";running=false;return;}
        settings.renderer=0;settings.opengl_present=false;save_config();
    };
#endif
    auto set_distance_from_x = [&](float x) {
        double t=std::clamp((double(x)-300.0)/380.0,0.0,1.0);
        auto i=static_cast<std::size_t>(std::lround(t*(distance_steps.size()-1)));
        settings.distance=distance_steps[i];
    };
    auto set_total_distance_from_x = [&](float x) {
        double t=std::clamp((double(x)-300.0)/380.0,0.0,1.0);
        auto i=static_cast<std::size_t>(std::lround(t*(total_distance_steps.size()-1)));
        settings.total_distance=total_distance_steps[i];
    };
    auto step_distance = [&] {
        auto it=std::find(distance_steps.begin(),distance_steps.end(),settings.distance);
        if(it==distance_steps.end() || *it>=max_effective_distance || ++it==distance_steps.end()) {
            settings.distance=distance_steps.front();
        } else {
            settings.distance=*it;
        }
        save_config();
    };
    auto step_total_distance = [&] {
        const int min_native=effective_distance(settings.distance);
        const int cur_total=effective_total_distance(settings.distance,settings.total_distance);
        auto it=std::upper_bound(total_distance_steps.begin(),total_distance_steps.end(),cur_total);
        if(it==total_distance_steps.end()) {
            auto reset_it=std::lower_bound(total_distance_steps.begin(),total_distance_steps.end(),min_native);
            if(reset_it!=total_distance_steps.end() && *reset_it>min_native && reset_it!=total_distance_steps.begin())--reset_it;
            settings.total_distance=reset_it==total_distance_steps.end()?total_distance_steps.front():*reset_it;
        } else {
            settings.total_distance=*it;
        }
        save_config();
    };
    // Interactive front end. CLI --port and automated smoke runs retain direct launch.
    if((screenshot.empty() && !external) || menu_smoke || experimental_smoke || discover_smoke || social_menu_smoke) {
        enum class Menu { main, servers, settings, experimental }; Menu page=Menu::main;
        bool chosen=false, editing_nickname=false;std::string nickname_backup; int menu_stage=0; auto menu_start=Clock::now();
        std::string address="127.0.0.1:27022", menu_message;
        struct FoundServer { std::string ip; unsigned port; Clock::time_point seen; };
        std::vector<FoundServer> found;
        Socket scan=socket(AF_INET,SOCK_DGRAM,0);
        if(scan!=invalid_socket) {
            int yes=1; setsockopt(scan,SOL_SOCKET,SO_BROADCAST,reinterpret_cast<const char*>(&yes),sizeof(yes));
            if(!net_nonblocking(scan)) {net_close(scan);scan=invalid_socket;}
        }
        auto last_scan=Clock::time_point{};
        auto finish_nickname=[&] {if(editing_nickname) {editing_nickname=false;SDL_StopTextInput();save_config();}};
        SDL_SetRelativeMouseMode(SDL_FALSE);
        auto select_address=[&](std::string value) {
            auto colon=value.rfind(':'); std::string ip=value.substr(0,colon);
            unsigned p=27022; in_addr parsed{};
            if(colon==std::string::npos) ip=value;
            else {auto [end,ec]=std::from_chars(value.data()+colon+1,value.data()+value.size(),p);if(ec!=std::errc{} || end!=value.data()+value.size()) p=0;}
            if(inet_pton(AF_INET,ip.c_str(),&parsed)!=1 || p==0 || p>65535) {menu_message="ENTER IPV4 ADDRESS AND PORT";return;}
            host=ip;port=p;external=true;chosen=true;
            std::cout<<"CONNECTING TO "<<host<<":"<<port<<std::endl;
        };
        while(running && !chosen) {
            auto now=Clock::now();
            if(menu_smoke || experimental_smoke || discover_smoke || social_menu_smoke) {
                auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-menu_start).count();
                auto click=[&](int x,int y){SDL_Event ev{};ev.type=SDL_MOUSEBUTTONDOWN;ev.button.button=SDL_BUTTON_LEFT;ev.button.windowID=SDL_GetWindowID(win);SDL_RenderLogicalToWindow(renderer,float(x),float(y),&ev.button.x,&ev.button.y);SDL_PushEvent(&ev);};
                if(social_menu_smoke) {
                    if(menu_stage==0 && elapsed>150) {click(480,185);++menu_stage;}
                    else if(menu_stage==1 && elapsed>300) {
                        SDL_Event ev{};ev.type=SDL_TEXTINPUT;std::snprintf(ev.text.text,sizeof(ev.text.text),"%s","\xd0\x98\xd0\xb3\xd1\x80\xd0\xbe\xd0\xba");SDL_PushEvent(&ev);
                        SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_BACKSPACE;SDL_PushEvent(&key);
                        std::snprintf(ev.text.text,sizeof(ev.text.text),"%s","\xd0\xba");SDL_PushEvent(&ev);++menu_stage;
                    } else if(menu_stage==2 && elapsed>450) {SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_RETURN;SDL_PushEvent(&key);++menu_stage;}
                    else if(menu_stage==3 && elapsed>600) {click(480,240);++menu_stage;}
                } else if(experimental_smoke) {
                    if(menu_stage==0 && elapsed>150) {click(480,360);++menu_stage;}
                    else if(menu_stage==1 && elapsed>300) {click(595,117);++menu_stage;}
                    else if(menu_stage==2 && elapsed>450) {click(480,205);++menu_stage;}
                    else if(menu_stage==3 && elapsed>600) {click(480,450);++menu_stage;}
                    else if(menu_stage==4 && elapsed>750) {click(480,450);++menu_stage;}
                    else if(menu_stage==5 && elapsed>900) {click(480,240);++menu_stage;}
                } else if(menu_smoke) {
                    if(menu_stage==0 && elapsed>200) {click(480,360);++menu_stage;}
                    else if(menu_stage==1 && elapsed>400) {
                        // Legacy renderer button and shortcut must do nothing.
                        click(480,325);SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_v;SDL_PushEvent(&key);++menu_stage;
                    }
                    else if(menu_stage==2 && elapsed>600) {click(480,450);++menu_stage;}
                    else if(menu_stage==3 && elapsed>800) {click(480,240);++menu_stage;}
                } else {
                    if(menu_stage==0 && elapsed>200) {click(480,300);++menu_stage;}
                    else if(menu_stage==1 && !found.empty()) {click(480,268);++menu_stage;}
                    else if(elapsed>8000) {std::cerr<<"Discovery smoke timed out\n";running=false;}
                }
            }
            if(page==Menu::servers && scan!=invalid_socket) {
                if(now-last_scan>std::chrono::seconds(2)) {
                    const std::string query="VOXGIE_DISCOVER_8"; sockaddr_in dest{}; dest.sin_family=AF_INET;dest.sin_port=htons(27021);
                    dest.sin_addr.s_addr=htonl(INADDR_BROADCAST);sendto(scan,query.data(),static_cast<int>(query.size()),0,reinterpret_cast<sockaddr*>(&dest),sizeof(dest));
                    dest.sin_addr.s_addr=htonl(INADDR_LOOPBACK);sendto(scan,query.data(),static_cast<int>(query.size()),0,reinterpret_cast<sockaddr*>(&dest),sizeof(dest));
                    last_scan=now;
                }
                char buf[128]; sockaddr_in peer{};NetSockLen len=sizeof(peer); int n;
                while((n=static_cast<int>(recvfrom(scan,buf,sizeof(buf),0,reinterpret_cast<sockaddr*>(&peer),&len)))>0) {
                    std::string reply(buf,static_cast<std::size_t>(n));const std::string prefix="VOXGIE_SERVER_8 ";
                    if(!reply.starts_with(prefix) || ntohs(peer.sin_port)!=27021) continue;
                    unsigned advertised=0;auto [end,ec]=std::from_chars(reply.data()+prefix.size(),reply.data()+reply.size(),advertised);
                    if(ec!=std::errc{} || end!=reply.data()+reply.size() || advertised==0 || advertised>65535) continue;
                    char ip[INET_ADDRSTRLEN]{}; if(!inet_ntop(AF_INET,&peer.sin_addr,ip,sizeof(ip))) continue;
                    auto it=std::find_if(found.begin(),found.end(),[&](const FoundServer& s){return s.ip==ip && s.port==advertised;});
                    if(it!=found.end()) it->seen=now; else if(found.size()<6) found.push_back({ip,advertised,now});
                }
                found.erase(std::remove_if(found.begin(),found.end(),[&](const FoundServer& f){return now-f.seen>std::chrono::seconds(6);}),found.end());
            }
            SDL_Event e;while(SDL_PollEvent(&e)) {
                if(e.type==SDL_QUIT) running=false;
                if(e.type==SDL_TEXTINPUT && page==Menu::main && editing_nickname) {
                    auto candidate=settings.nickname+std::string(e.text.text);if(valid_nickname(candidate))settings.nickname=std::move(candidate);
                }
                if(e.type==SDL_TEXTINPUT && page==Menu::servers) for(char c:std::string(e.text.text)) if((std::isdigit(static_cast<unsigned char>(c)) || c=='.' || c==':') && address.size()<21) address+=c;
                if(e.type==SDL_KEYDOWN && !e.key.repeat) {
                    auto key=e.key.keysym.sym;
                    if(page==Menu::main && editing_nickname) {
                        if(key==SDLK_ESCAPE) {settings.nickname=nickname_backup;editing_nickname=false;SDL_StopTextInput();}
                        else if(key==SDLK_RETURN || key==SDLK_KP_ENTER) finish_nickname();
                        else if(key==SDLK_BACKSPACE) erase_last_utf8(settings.nickname);
                        continue;
                    }
                    if(key==SDLK_ESCAPE) {
                        if(page==Menu::main) running=false;
                        else if(page==Menu::experimental) page=Menu::settings;
                        else {page=Menu::main;SDL_StopTextInput();}
                    }
                    else if(page==Menu::servers && key==SDLK_BACKSPACE && !address.empty()) address.pop_back();
                    else if(page==Menu::servers && key==SDLK_RETURN) select_address(address);
                    else if(page==Menu::settings && key==SDLK_d) step_distance();
                    else if(page==Menu::settings && key==SDLK_l) step_total_distance();
#ifdef VOXGIE_HEADLESS_TEST
                    else if(page==Menu::settings && key==SDLK_r) set_quality();
#endif
                    else if(page==Menu::settings && key==SDLK_f) set_fullscreen();
                    else if(page==Menu::settings && key==SDLK_t) set_vsync();
                    else if(page==Menu::settings && key==SDLK_e) page=Menu::experimental;
                    else if(page==Menu::experimental && key==SDLK_x) set_lod_distant_x2();
                }
                if(e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT) {
                    int x=e.button.x,y=e.button.y;
                    if(page==Menu::main && x>=300 && x<=660) {
                        if(y>=170 && y<210) {if(!editing_nickname){nickname_backup=settings.nickname;editing_nickname=true;SDL_StartTextInput();}}
                        else if(y>=220 && y<260) {finish_nickname();chosen=true;}
                        else if(y>=280 && y<320) {finish_nickname();page=Menu::servers;SDL_StartTextInput();last_scan=Clock::time_point{};}
                        else if(y>=340 && y<380) {finish_nickname();page=Menu::settings;}
                        else if(y>=400 && y<440) running=false;
                    } else if(page==Menu::servers && x>=220 && x<=740) {
                        if(y>=143 && y<183) address.clear();
                        else if(y>=195 && y<235) select_address(address);
                        else if(y>=260 && y<404) {auto i=std::size_t((y-260)/24);if(i<found.size()) select_address(found[i].ip+":"+std::to_string(found[i].port));}
                        else if(y>=430 && y<470) {page=Menu::main;SDL_StopTextInput();}
                    } else if(page==Menu::settings && x>=260 && x<=700) {
                        if(x>=490 && y>=100 && y<134) page=Menu::experimental;
                        else if(y>=145 && y<185) step_distance();
#ifdef VOXGIE_HEADLESS_TEST
                        else if(y>=200 && y<240) set_quality();
#endif
                        else if(y>=255 && y<295) set_fullscreen();
                        else if(y>=330 && y<370) step_total_distance();
                        else if(y>=380 && y<420) set_vsync();
                        else if(y>=430 && y<470) page=Menu::main;
                    } else if(page==Menu::experimental && x>=260 && x<=700) {
                        if(y>=185 && y<225) set_lod_distant_x2();
                        else if(y>=430 && y<470) page=Menu::settings;
                    }
                }
            }
            SDL_SetRenderDrawColor(renderer,12,28,31,255);SDL_RenderClear(renderer);
            text(renderer,330,52,"VOXGIE",6,{160,235,194,255});
            if(page==Menu::main) {
                text(renderer,337,140,"CREATE AND EXPLORE",2,{210,230,214,255});
                rect(renderer,300,170,360,40,{40,68,61,255});
                text(renderer,310,183,"NICK: " + (settings.nickname.empty()?"AUTO":settings.nickname) + (editing_nickname?"_":""),2,{235,245,237,255});
                for(int y:{220,280,340,400}) rect(renderer,300,y,360,40,{53,95,77,255});
                text(renderer,390,233,"SINGLEPLAYER",2,{235,245,237,255});text(renderer,426,293,"SERVERS",2,{235,245,237,255});
                text(renderer,420,353,"SETTINGS",2,{235,245,237,255});text(renderer,456,413,"QUIT",2,{235,245,237,255});
            } else if(page==Menu::settings) {
                const int eff_native=effective_distance(settings.distance);
                const int eff_total=effective_total_distance(settings);
                text(renderer,260,110,"GRAPHICS",2,{225,240,226,255});
                rect(renderer,490,100,210,34,{66,92,108,255});
                text(renderer,504,110,"E EXPERIMENTAL",2,{210,238,255,255});
                for(int y:{145,255,330,380,430}) rect(renderer,260,y,440,40,{53,95,77,255});
#ifdef VOXGIE_HEADLESS_TEST
                rect(renderer,260,200,440,40,{53,95,77,255});
#endif
                text(renderer,275,157,"D  NATIVE DIST " + std::to_string(eff_native),2,{235,245,237,255});
#ifdef VOXGIE_HEADLESS_TEST
                text(renderer,275,212,"R  RESOLUTION " + std::to_string(settings.resolution),2,{235,245,237,255});
#endif
                text(renderer,275,267,settings.fullscreen?"F  FULLSCREEN ON":"F  FULLSCREEN OFF",2,{235,245,237,255});
                text(renderer,275,342,"L  TOTAL DIST " + std::to_string(eff_total) + (eff_total>eff_native?(settings.lod_distant_x2?" LOD X2":" LOD"):""),2,{235,245,237,255});
                text(renderer,275,392,settings.vsync?"T  VSYNC ON":"T  VSYNC OFF",2,{235,245,237,255});
                text(renderer,445,442,"BACK",2,{235,245,237,255});
                if(!graphics_message.empty()) text(renderer,260,490,graphics_message,1,{255,190,170,255});
            } else if(page==Menu::experimental) {
                const int eff_total=effective_total_distance(settings);
                text(renderer,260,110,"EXPERIMENTAL FEATURES",2,{210,238,255,255});
                text(renderer,260,144,"EXTREME HORIZON OPTIONS - MAY INCREASE GPU AND CPU LOAD",1,{255,205,165,255});
                rect(renderer,260,185,440,40,settings.lod_distant_x2?SDL_Color{83,150,110,255}:SDL_Color{53,95,77,255});
                text(renderer,275,197,settings.lod_distant_x2?"X  LOD_DISTANT_X2: ON":"X  LOD_DISTANT_X2: OFF",2,{235,245,237,255});
                text(renderer,260,242,"DOUBLES DISTANT LOD RADIUS UP TO 4096 CHUNKS (6554 M)",1,{190,220,200,255});
                text(renderer,260,260,"EFFECTIVE TOTAL VIEW: " + std::to_string(eff_total) + " CHUNKS (" + std::to_string((eff_total*16+5)/10) + " M)",1,{190,220,200,255});
                rect(renderer,260,430,440,40,{53,95,77,255});
                text(renderer,395,442,"BACK TO GRAPHICS",2,{235,245,237,255});
            } else {
                text(renderer,220,116,"IPV4 ADDRESS AND PORT  CLICK TO CLEAR",1,{190,220,200,255});
                rect(renderer,220,143,520,40,{40,68,61,255});text(renderer,232,155,address,2,{235,245,237,255});
                rect(renderer,220,195,520,40,{83,150,110,255});text(renderer,404,207,"CONNECT",2,{12,35,25,255});
                text(renderer,220,245,"LOCAL SERVERS  AUTOMATIC DISCOVERY",1,{190,220,200,255});
                for(std::size_t i=0;i<found.size();++i) text(renderer,230,260+int(i)*24,found[i].ip+":"+std::to_string(found[i].port),2,{235,245,237,255});
                if(found.empty()) text(renderer,230,275,"SEARCHING LOCAL NETWORK",1,{170,195,180,255});
                rect(renderer,220,430,520,40,{53,95,77,255});text(renderer,445,442,"BACK",2,{235,245,237,255});
                text(renderer,220,490,menu_message,1,{255,190,170,255});
            }
            text(renderer,180,520,session_log.active()?"SESSION LOGS MAY INCLUDE IP CHAT AND PLAYER ACTIVITY":session_logging?"SESSION LOG UNAVAILABLE":"SESSION LOGGING DISABLED",1,{255,190,170,255});
            SDL_RenderPresent(renderer);SDL_Delay(16);
        }
        SDL_StopTextInput();if(scan!=invalid_socket) net_close(scan);
        if(!running) { gl_scene.reset();SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();return 0; }
        SDL_SetRelativeMouseMode(SDL_TRUE);
    }
    LanControl lan; if(lan_smoke) lan.tcp_port=27023;
    std::atomic<bool> server_running{true};
    std::thread local_server;
    auto local_transport = external ? std::shared_ptr<LocalTransport>{} : std::make_shared<LocalTransport>();
    if (!external) {
        try {
            if (world_path.empty()) world_path=executable_directory(argv[0])/"worlds"/"default";
            std::promise<ServerStart> ready; auto future=ready.get_future();
            local_server=std::thread([&] { run_server(0,world_path,[&]{return server_running.load();},&ready,&lan,local_transport,session_logging); });
            while(future.wait_for(std::chrono::milliseconds(16))!=std::future_status::ready) {
                SDL_Event event;while(SDL_PollEvent(&event)) if(event.type==SDL_QUIT || (event.type==SDL_KEYDOWN && event.key.keysym.sym==SDLK_ESCAPE)) {running=false;server_running=false;}
                SDL_SetRenderDrawColor(renderer,12,28,31,255);SDL_RenderClear(renderer);
                text(renderer,265,210,"LOADING WORLD",4,{160,235,194,255});
                text(renderer,275,285,"OPENING SAVE AND STARTING LOCAL SERVER",2,{225,240,226,255});
                text(renderer,275,320,"ESC CANCEL",1,{180,205,190,255});SDL_RenderPresent(renderer);
            }
            auto started=future.get();
            if(!running) {server_running=false; if(local_server.joinable()) local_server.join();gl_scene.reset();SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();return 0;}
            if (!started.error.empty()) {
                if(screenshot.empty()) {
                    SDL_SetRelativeMouseMode(SDL_FALSE);
                    bool waiting=true;
                    while(waiting) {
                        SDL_Event event;while(SDL_PollEvent(&event)) if(event.type==SDL_QUIT || event.type==SDL_KEYDOWN || event.type==SDL_MOUSEBUTTONDOWN) waiting=false;
                        SDL_SetRenderDrawColor(renderer,25,17,18,255);SDL_RenderClear(renderer);
                        text(renderer,220,190,"WORLD COULD NOT START",3,{255,185,165,255});
                        std::string error=started.error;for(char& c:error)c=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                        text(renderer,110,265,error.substr(0,115),1,{240,220,210,255});
                        text(renderer,265,315,"CHECK SAVE LOCK OR CONSOLE / PRESS ANY KEY",1,{220,195,180,255});
                        SDL_RenderPresent(renderer);SDL_Delay(16);
                    }
                }
                local_server.join();  gl_scene.reset(); SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();
                std::cerr << "Could not start local world: " << started.error << '\n'; return 1;
            }
            port=started.port;
            std::cout << "LOCAL SERVER PORT " << port << std::endl;
            std::cout << "LOCAL CLIENT TRANSPORT IN-PROCESS" << std::endl;
        } catch (const std::exception& e) {
            server_running=false; if(local_server.joinable()) local_server.join();
             gl_scene.reset(); SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();
            std::cerr << "Could not start local world: " << e.what() << '\n'; return 1;
        }
    }
    int result=0;
    {
    Network network(port,host,local_transport,&session_log,settings.nickname,secure); EntityInterpolation interpolation;PlayerInterpolation player_interpolation;EntitySnapshot visual_entities;
    auto last=Clock::now(), started=last; int frames=0;
    const auto* gl_timing_env=std::getenv("VOXGIE_GL_TIMING");
    const bool gl_timing_enabled=session_log.active() && gl_timing_env && std::strcmp(gl_timing_env,"1")==0;
    double fps=0, frame_ms=0, render_ms=0, max_frame_ms=0;
    int slow_frames=0;
    // Aggregated CPU-side timing is diagnostic, not a GPU timer. Logging can
    // be disabled; sampling does not retain per-frame data or player input.
    struct FrameStats {
        unsigned count=0,over_16=0,over_33=0,over_100=0,paused=0,loading=0,backends=0,gl_frames=0;
        double frame_sum=0,frame_max=0,scene_sum=0,scene_max=0,present_sum=0,present_max=0;
        double gl_prepare_sum=0,gl_prepare_max=0,gl_prune_sum=0,gl_prune_max=0,gl_draw_sum=0,gl_draw_max=0;
        double gl_lod_prepare_sum=0,gl_lod_prepare_max=0,gl_lod_draw_sum=0,gl_lod_draw_max=0;
        std::size_t gl_mesh_entries_max=0,gl_terrain_draws_max=0,gl_lod_mesh_entries_max=0,gl_lod_draws_max=0,gl_lod_gpu_bytes_max=0;
    } frame_stats;
    auto last_frame_log=last;
    bool sent_click=false, sent_pause=false, sent_resume=false, sent_second_pause=false;
    int graphics_stage=0, exp_stage=0, brush_stage=0, jump_stage=0, gl_stage=0, lan_stage=0, social_stage=0;
    double prev_fog_dist=0.0; int prev_fog_total_dist=0; bool fog_regressed=false;
    double jump_start=0, jump_peak=-10000;
    bool early_saved=false, lan_confirm=false, chat_active=false, show_players=false;
    std::string chat_input, chat_notice;
    bool loading=screenshot.empty() || loading_smoke;
    bool have_spawn=false; int loading_count=0,loading_total=0;
    double day_phase=0.23, cloud_time=0.0;
    auto step_time_of_day=[&]() noexcept {
        day_phase+=0.125;
        day_phase-=std::floor(day_phase);
    };
    auto time_of_day_label=[](double phase) {
        const double p=phase-std::floor(phase);
        const int total_minutes=static_cast<int>(std::lround(p*24.0*60.0)+6*60)%(24*60);
        const int hh=total_minutes/60, mm=total_minutes%60;
        const char* period=(hh>=21 || hh<5)?"NIGHT":(hh<8?"DAWN":(hh<17?"DAY":"SUNSET"));
        char buf[32];
        std::snprintf(buf,sizeof(buf),"%02d:%02d (%s)",hh,mm,period);
        return std::string(buf);
    };
    if (exercise || fly_smoke || brush_smoke || gl_smoke) { SDL_Event key{}; key.type=SDL_KEYDOWN; key.key.keysym.sym=SDLK_f; SDL_PushEvent(&key); }
    if (debug_smoke) { SDL_Event key{}; key.type=SDL_KEYDOWN; key.key.keysym.sym=SDLK_F3; SDL_PushEvent(&key); }
    while(running) {
        auto now=Clock::now(); double dt=std::chrono::duration<double>(now-last).count();last=now;
        if (dt>0) { frame_ms=frame_ms==0?dt*1000:frame_ms*0.9+dt*100; fps=1000.0/frame_ms; if(frames>0) { max_frame_ms=std::max(max_frame_ms,dt*1000); if(dt>0.1) ++slow_frames; } }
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
        if (graphics_smoke) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            auto press=[](SDL_Keycode key) { SDL_Event e{}; e.type=SDL_KEYDOWN; e.key.keysym.sym=key; SDL_PushEvent(&e); };
            auto click=[&](Uint32 type, float x, float y) {
                SDL_Event e{}; e.type=type; e.button.button=SDL_BUTTON_LEFT; e.button.windowID=SDL_GetWindowID(win);
                SDL_RenderLogicalToWindow(renderer,x,y,&e.button.x,&e.button.y); SDL_PushEvent(&e);
            };
            if(graphics_stage==0 && elapsed>300) { press(SDLK_F3); ++graphics_stage; }
            else if(graphics_stage==1 && elapsed>600) { press(SDLK_ESCAPE); ++graphics_stage; }
            else if(graphics_stage==2 && elapsed>900) { click(SDL_MOUSEBUTTONDOWN,480,336); ++graphics_stage; }
            else if(graphics_stage==3 && elapsed>1200) { press(SDLK_d); ++graphics_stage; }
            else if(graphics_stage==4 && elapsed>1500) { press(SDLK_r); ++graphics_stage; }
            else if(graphics_stage==5 && elapsed>1800) { press(SDLK_f); ++graphics_stage; }
            else if(graphics_stage==6 && elapsed>2100) { click(SDL_MOUSEBUTTONDOWN,680,195); ++graphics_stage; }
            else if(graphics_stage==7 && elapsed>2250) { click(SDL_MOUSEBUTTONUP,680,195); ++graphics_stage; }
            else if(graphics_stage==8 && elapsed>2400) { click(SDL_MOUSEBUTTONDOWN,480,325); ++graphics_stage; }
            else if(graphics_stage==9 && elapsed>2550) { click(SDL_MOUSEBUTTONDOWN,480,415); ++graphics_stage; }
        }
        if(gl_smoke) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            auto press=[](SDL_Keycode key) { SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=key;SDL_PushEvent(&e); };
            auto click=[&](float x,float y) { SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;e.button.windowID=SDL_GetWindowID(win);SDL_RenderLogicalToWindow(renderer,x,y,&e.button.x,&e.button.y);SDL_PushEvent(&e); };
            if(gl_stage==0 && elapsed>500) { press(SDLK_ESCAPE);++gl_stage; }
            else if(gl_stage==1 && elapsed>800) { click(480,336);++gl_stage; }
            else if(gl_stage==2 && elapsed>1100) { click(480,325);++gl_stage; }
            else if(gl_stage==3 && elapsed>1400) { press(SDLK_v);click(480,390);++gl_stage; }
            else if(gl_stage==4 && elapsed>1700) {
                press(SDLK_f);++gl_stage;
            }
            else if(gl_stage==5 && elapsed>2000) { click(480,475);++gl_stage; }
            else if(gl_stage==6 && elapsed>2300) { click(480,280);++gl_stage; }
        }
        if(experimental_smoke && !loading) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            auto press=[](SDL_Keycode key) { SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=key;SDL_PushEvent(&e); };
            auto click=[&](float x,float y) { SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;e.button.windowID=SDL_GetWindowID(win);SDL_RenderLogicalToWindow(renderer,x,y,&e.button.x,&e.button.y);SDL_PushEvent(&e); };
            if(exp_stage==0 && elapsed>500) { press(SDLK_ESCAPE);++exp_stage; }
            else if(exp_stage==1 && elapsed>850) { click(480,336);++exp_stage; }
            else if(exp_stage==2 && elapsed>1200) { click(595,114);++exp_stage; }
        }
        if (jump_smoke && jump_stage==0 && now-started>std::chrono::seconds(2)) {
            jump_start=player.feet.y; jump_peak=jump_start;
            SDL_Event e{}; e.type=SDL_KEYDOWN; e.key.keysym.sym=SDLK_SPACE; SDL_PushEvent(&e); ++jump_stage;
        }
        if(lan_smoke) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            auto click=[&](float x,float y){SDL_Event e{};e.type=SDL_MOUSEBUTTONDOWN;e.button.button=SDL_BUTTON_LEFT;e.button.windowID=SDL_GetWindowID(win);SDL_RenderLogicalToWindow(renderer,x,y,&e.button.x,&e.button.y);SDL_PushEvent(&e);};
            if(lan_stage==0 && elapsed>300) {SDL_Event e{};e.type=SDL_KEYDOWN;e.key.keysym.sym=SDLK_ESCAPE;SDL_PushEvent(&e);++lan_stage;}
            else if(lan_stage==1 && elapsed>600) {click(480,440);++lan_stage;}
            else if(lan_stage==2 && elapsed>900) {click(480,440);++lan_stage;}
            else if(lan_stage==3 && elapsed>5000) {click(480,440);++lan_stage;}
        }
        if(social_smoke) {
            std::vector<SocialPlayer> p;std::vector<SocialMessage> m;int state=-1;network.social_snapshot(p,m,state);
            if(social_stage==0 && state==1 && now-started>std::chrono::milliseconds(700)) {
                SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_t;SDL_PushEvent(&key);
                SDL_Event input{};input.type=SDL_TEXTINPUT;std::snprintf(input.text.text,sizeof(input.text.text),"%s","\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82");SDL_PushEvent(&input);
                key.key.keysym.sym=SDLK_RETURN;SDL_PushEvent(&key);social_stage=1;
            } else if(social_stage==1 && !m.empty()) {
                SDL_Event key{};key.type=SDL_KEYDOWN;key.key.keysym.sym=SDLK_TAB;SDL_PushEvent(&key);social_stage=2;
            }
        }
        if (brush_smoke) {
            auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(now-started).count();
            if(brush_stage==0 && elapsed>900) {
                SDL_SetModState(KMOD_LSHIFT); SDL_Event e{}; e.type=SDL_MOUSEWHEEL; e.wheel.y=2; SDL_PushEvent(&e); ++brush_stage;
            } else if(brush_stage==1 && elapsed>1400) {
                SDL_Event e{}; e.type=SDL_MOUSEBUTTONDOWN; e.button.button=SDL_BUTTON_LEFT; SDL_PushEvent(&e); ++brush_stage;
            } else if(brush_stage==2 && elapsed>1700) { SDL_SetModState(KMOD_NONE); ++brush_stage; }
        }
        SDL_Event e;
        while(SDL_PollEvent(&e)) {
            if(e.type==SDL_QUIT) running=false;
            if(e.type==SDL_WINDOWEVENT && e.window.event==SDL_WINDOWEVENT_FOCUS_LOST)show_players=false;
            if(e.type==SDL_KEYUP && e.key.keysym.sym==SDLK_TAB)show_players=false;
            if(loading) {
                if(e.type==SDL_KEYDOWN && e.key.keysym.sym==SDLK_ESCAPE) running=false;
                continue;
            }
            if(chat_active) {
                if(e.type==SDL_TEXTINPUT) {
                    auto candidate=chat_input+std::string(e.text.text);
                    if(candidate.size()<=social_chat_bytes && (valid_chat(candidate) || candidate.find_first_not_of(' ')==std::string::npos))chat_input=std::move(candidate);
                }
                if(e.type==SDL_KEYDOWN) {
                    auto key=e.key.keysym.sym;
                    if(key==SDLK_BACKSPACE)erase_last_utf8(chat_input);
                    else if(!e.key.repeat && (key==SDLK_RETURN || key==SDLK_KP_ENTER || key==SDLK_ESCAPE)) {
                        if(key!=SDLK_ESCAPE && valid_chat(chat_input) && !network.send_chat(chat_input))chat_notice="CHAT UNAVAILABLE OR QUEUE FULL";
                        chat_input.clear();chat_active=false;SDL_StopTextInput();SDL_SetRelativeMouseMode(SDL_TRUE);
                    }
                }
                continue;
            }
            if(e.type==SDL_KEYDOWN && !e.key.repeat) {
                auto key=e.key.keysym.sym;
                if(!paused && key==SDLK_TAB) {show_players=true;continue;}
                if(!paused && key==SDLK_t) {chat_active=true;chat_notice.clear();chat_input.clear();SDL_SetRelativeMouseMode(SDL_FALSE);SDL_StartTextInput();continue;}
                if(key==SDLK_F3) { debug=!debug; continue; }
                if(key==SDLK_ESCAPE) {
                    if(dragging_slider) { dragging_slider=0; save_config(); }
                    if(experimental) experimental=false;
                    else if(graphics) graphics=false;
                    else { paused=!paused; SDL_SetRelativeMouseMode(paused?SDL_FALSE:SDL_TRUE); }
                    continue;
                }
                if(experimental) {
                    if(key==SDLK_x) set_lod_distant_x2();
                    continue;
                }
                if(graphics) {
                    if(key==SDLK_d) step_distance();
                    else if(key==SDLK_l) step_total_distance();
#ifdef VOXGIE_HEADLESS_TEST
                    else if(key==SDLK_r) set_quality();
#endif
                    else if(key==SDLK_f) set_fullscreen();
                    else if(key==SDLK_t) set_vsync();
                    else if(key==SDLK_e) { dragging_slider=0; experimental=true; }
                    else if(key==SDLK_n) step_time_of_day();
                    continue;
                }
                if(!paused && key==SDLK_n) { step_time_of_day(); continue; }
                if(!paused && key>=SDLK_1 && key<=SDLK_4) { selected_lamp=static_cast<Voxel>(red_lamp+(key-SDLK_1)); continue; }
                if(!paused && key==SDLK_SPACE && !player.flying) { jump_requested=true; continue; }
                if(!paused && key==SDLK_f) { player.flying=!player.flying; player.velocity_y=0; }
                else if(paused && key==SDLK_q) running=false;
            }
            if(!paused && e.type==SDL_MOUSEMOTION) { yaw+=e.motion.xrel*0.0025; pitch=std::clamp(pitch-e.motion.yrel*0.0025,-1.54,1.54); }
            if (paused && graphics && !experimental && dragging_slider && e.type==SDL_MOUSEMOTION) {
                if(dragging_slider==1) set_distance_from_x(float(e.motion.x));
                else set_total_distance_from_x(float(e.motion.x));
                continue;
            }
            if (paused && graphics && !experimental && dragging_slider && e.type==SDL_MOUSEBUTTONUP && e.button.button==SDL_BUTTON_LEFT) {
                if(dragging_slider==1) set_distance_from_x(float(e.button.x));
                else set_total_distance_from_x(float(e.button.x));
                dragging_slider=0; save_config(); continue;
            }
            if(paused && e.type==SDL_MOUSEBUTTONDOWN && e.button.button==SDL_BUTTON_LEFT) {
                // SDL_RenderSetLogicalSize already transforms SDL mouse events into logical coordinates.
                const float mx=float(e.button.x), my=float(e.button.y);
                if(experimental && mx>=255 && mx<=705) {
                    if(my>=195 && my<235) set_lod_distant_x2();
                    else if(my>=455 && my<495) experimental=false;
                } else if(graphics && mx>=255 && mx<=705) {
                    if(mx>=485 && my>=96 && my<132) { dragging_slider=0; experimental=true; }
                    else if(my>=170 && my<210) { set_distance_from_x(mx); dragging_slider=1; }
#ifdef VOXGIE_HEADLESS_TEST
                    else if(my>=215 && my<255) set_quality();
#endif
                    else if(my>=260 && my<300) set_fullscreen();
                    else if(my>=336 && my<376) { set_total_distance_from_x(mx); dragging_slider=2; }
                    else if(my>=405 && my<445) set_vsync();
                    else if(my>=455 && my<495) { graphics=false; }
                } else if(!graphics && mx>=350 && mx<=610) {
                    if(my>=260 && my<=300) { paused=false;SDL_SetRelativeMouseMode(SDL_TRUE); }
                    else if(my>=316 && my<=356) graphics=true;
                    else if(my>=372 && my<=412) running=false;
                    else if(my>=422 && my<=462 && !external) {
                        if(lan.status==1 || lan.requested) {lan.requested=false;lan_confirm=false;}
                        else if(lan_confirm) {lan.requested=true;lan_confirm=false;}
                        else lan_confirm=true;
                    }
                }
                continue;
            }
            if(!paused && e.type==SDL_MOUSEWHEEL && (SDL_GetModState() & KMOD_SHIFT)) {
                int dy=e.wheel.direction==SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y;
                brush_radius=std::clamp(brush_radius+dy,0,5); continue;
            }
            if(!paused && e.type==SDL_MOUSEBUTTONDOWN && (e.button.button==SDL_BUTTON_LEFT || e.button.button==SDL_BUTTON_RIGHT) && network.connected()) {
                std::string status;bool entities_ready=false;std::shared_ptr<const EntitySnapshot> entities;auto cache=network.snapshot(status,nullptr,nullptr,&entities,&entities_ready);
                if(!entities_ready)continue;
                Vector eye{player.feet.x,player.feet.y+16.2,player.feet.z};
                const auto& picking=same_entity_geometry(visual_entities,*entities)?visual_entities:*entities;
                auto hit=trace_scene(*cache,picking,eye,look(yaw,pitch),50,true);
                if(hit.voxel && hit.voxel!=255) {
                    if(e.button.button==SDL_BUTTON_LEFT) {
                        if(hit.entity)network.remove_entity(hit.entity->id(),hit.entity->revision(),hit.local,brush_radius);
                        else network.remove(hit.cell,brush_radius);
                    }
                    else if(!(hit.entity && hit.entity->rotation_pivot())) {
                        Vec3 place{hit.cell.x+std::int64_t(hit.normal.x),hit.cell.y+std::int64_t(hit.normal.y),hit.cell.z+std::int64_t(hit.normal.z)};
                        auto a=address_of(place);
                        const Voxel cur_place=sample(*cache,place,false);
                        if(valid_voxel_position(place) && cache->get(a.chunk) && (cur_place==air || cur_place==water) && !entity_solid(*entities,place) && !entity_solid(picking,place) && !player_collides(player.feet,[&](Vec3 p){return p==place;})) network.place(place,selected_lamp);
                    }
                }
            }
        }
        if (!running) break;
        Point spawn;
        if (network.take_spawn(spawn)) { player.feet=spawn; player.velocity_y=0; have_spawn=true; }
        Vec3 pos{static_cast<std::int64_t>(std::floor(player.feet.x)),static_cast<std::int64_t>(std::floor(player.feet.y)),static_cast<std::int64_t>(std::floor(player.feet.z))};
        network.update(address_of(pos).chunk, player.feet, effective_distance(settings.distance));
        std::vector<SocialPlayer> social_players;std::vector<SocialMessage> social_messages;int social_status=-1;std::uint64_t self_id=0;std::string social_notice;network.social_snapshot(social_players,social_messages,social_status,&self_id,&social_notice);
        std::string status; std::vector<RemotePlayer> authoritative_others; NetworkStats net_stats;bool entities_ready=false;std::shared_ptr<const EntitySnapshot> entities;
        auto cache_snapshot=network.snapshot(status,&authoritative_others,&net_stats,&entities,&entities_ready);const Cache& cache=*cache_snapshot;
        auto others=player_interpolation.sample(authoritative_others,std::chrono::duration<double>(now.time_since_epoch()).count());
        if(!entities_ready && network.connected())status="SYNCING ENTITIES";
        visual_entities=interpolation.sample(*entities,std::chrono::duration<double>(now.time_since_epoch()).count());
        if(loading) {
            loading_count=loading_total=0;
            if(have_spawn) {
                auto centre=address_of(pos).chunk;
                for(int y=-1;y<=2;++y) for(int z=-1;z<=1;++z) for(int x=-1;x<=1;++x) {
                    Vec3 c{centre.x+x,centre.y+y,centre.z+z};if(!valid_chunk_position(c)) continue;
                    ++loading_total;if(cache.get(c)) ++loading_count;
                }
                if(network.connected() && entities_ready && loading_total>0 && loading_count==loading_total) {
                    loading=false;std::cout<<"LOADING READY "<<loading_count<<"/"<<loading_total<<std::endl;
                }
            }
        }
        if(!paused && !loading && !chat_active && network.connected() && entities_ready) {
            if(jump_requested) player_jump(player,[&](Vec3 p){auto v=sample(cache,p,true);return (v!=air && v!=water) || entity_solid(*entities,p) || entity_solid(visual_entities,p);});
            const Uint8* keys=SDL_GetKeyboardState(nullptr);
            double forward=double(keys[SDL_SCANCODE_W])-double(keys[SDL_SCANCODE_S]);
            double strafe=double(keys[SDL_SCANCODE_D])-double(keys[SDL_SCANCODE_A]);
            double length=std::sqrt(forward*forward+strafe*strafe); if(length>1){forward/=length;strafe/=length;}
            bool sprint=keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL];
            double speed=35.0*(sprint?2.0:1.0)*std::min(dt,0.05);
            double vertical=double(keys[SDL_SCANCODE_SPACE])-double(keys[SDL_SCANCODE_LSHIFT]||keys[SDL_SCANCODE_RSHIFT]);
            if(sprint) vertical*=2.0;
            move_player(player,(std::sin(yaw)*forward+std::cos(yaw)*strafe)*speed,(std::cos(yaw)*forward-std::sin(yaw)*strafe)*speed,vertical,dt,[&](Vec3 p){auto v=sample(cache,p,true);return (v!=air && v!=water) || entity_solid(*entities,p) || entity_solid(visual_entities,p);});
        }
        if(!paused && !loading && dt>0) {
            const double sim_dt=std::min(dt,0.1);
            day_phase+=sim_dt/600.0;
            day_phase-=std::floor(day_phase);
            cloud_time+=sim_dt;
        }
        jump_requested=false;
        if(jump_stage) jump_peak=std::max(jump_peak,player.feet.y);
        Vector eye{player.feet.x,player.feet.y+16.2,player.feet.z};
        Hit selected;
        if(!paused && !loading && !chat_active && network.connected() && entities_ready) selected=trace_scene(cache,visual_entities,eye,look(yaw,pitch),50,true);
        const int native_dist=effective_distance(settings.distance);
        const int total_dist=effective_total_distance(settings);
        auto render_start=Clock::now();GLSceneTiming gl_timing{};
        SDL_SetRenderDrawColor(renderer,0,0,0,255); SDL_RenderClear(renderer);
        if(gl_scene) {
            TerrainVersion lod_terrain_ver=TerrainVersion::biomes;
            std::shared_ptr<const LodEditSnapshot> all_edits, lod_edits;
            network.lod_state(lod_terrain_ver,all_edits);
            if(total_dist>native_dist)lod_edits=std::move(all_edits);
            const double gl_maxdist=double(total_dist*chunk_edge);
            const Vec3 stream_centre_chunk=address_of(pos).chunk;
            SDL_RenderFlush(renderer);
            gl_scene->render(cache_snapshot,visual_entities,others,eye,yaw,pitch,gl_maxdist,selected,brush_radius,network.order_snapshot(),gl_timing_enabled?&gl_timing:nullptr,native_dist,total_dist,lod_terrain_ver,lod_edits,stream_centre_chunk,day_phase,cloud_time);
            if(!loading) {
                const double cur_fog=gl_scene->current_fog_distance();
                if(prev_fog_total_dist==total_dist && prev_fog_dist<=gl_maxdist+0.01 && cur_fog+0.01<prev_fog_dist) fog_regressed=true;
                prev_fog_dist=cur_fog; prev_fog_total_dist=total_dist;
            }
#ifdef VOXGIE_HEADLESS_TEST
            if(gl_scene->entity_budget_hit()) {
                std::cerr<<"OpenGL entity mesh limit; switching to raycast\n";
                set_backend(0);graphics_message="ENTITY MESH LIMIT - RAYCAST";
            }
        }
        if(!running) break;
        if(!gl_scene) {
            render_scene(pixels,rw,rh,cache,visual_entities,others,eye,yaw,pitch,settings.distance*double(chunk_edge),selected,brush_radius);SDL_UpdateTexture(tex,nullptr,pixels.data(),rw*4);
            SDL_RenderCopy(renderer,tex,nullptr,nullptr);
        }
#else
            if(gl_scene->entity_budget_hit()) graphics_message="OPENGL ENTITY MESH LIMIT";
        }
#endif
        render_ms=std::chrono::duration<double,std::milli>(Clock::now()-render_start).count();
        rect(renderer,0,0,960,38,{13,27,31,210});
        text(renderer,15,12,"VOXGIE 0.0.6 / TEST WORLD",2,{220,240,226,255});
        text(renderer,650,12,player.flying?"MODE FLIGHT":"MODE WALK",2,{160,235,194,255});
        rect(renderer,8,490,855,42,{13,27,31,190});
        text(renderer,18,502,"WASD MOVE / T CHAT / TAB PLAYERS / F FLY / N TIME / SPACE JUMP / LMB BREAK / ESC / F3",1,{225,239,230,255});
        text(renderer,18,516,status + "  /  BRUSH RADIUS " + std::to_string(brush_radius) + " BLOCKS" + " / PLACE " + (selected_lamp==red_lamp?"RED LAMP":selected_lamp==green_lamp?"GREEN LAMP":selected_lamp==blue_lamp?"BLUE LAMP":"WATER") + " [1-4]" + (gl_scene && gl_scene->budget_hit() ? " / OPENGL MESH LIMIT":""),1,{175,220,190,255});
        rect(renderer,477,261,6,18,{255,255,255,220}); rect(renderer,471,267,18,6,{255,255,255,220});
        if(!loading && !paused) {
            if(!social_messages.empty()) {
                auto start=social_messages.size()>6?social_messages.size()-6:0;
                rect(renderer,10,355,750,96,{8,19,24,190});
                for(std::size_t i=start;i<social_messages.size();++i)text(renderer,20,365+int(i-start)*13,social_messages[i].nickname+": "+social_messages[i].text,1,{230,245,232,255});
            }
            if(!chat_notice.empty())text(renderer,18,474,chat_notice,1,{255,190,170,255});
            if(chat_active) {rect(renderer,10,455,750,28,{8,19,24,235});text(renderer,20,464,"> "+chat_input+"_",1,{235,245,237,255});}
            if(show_players) {
                rect(renderer,180,56,600,382,{8,19,24,235});text(renderer,200,70,"PLAYERS / PING MS",2,{160,235,194,255});
                if(social_status!=1)text(renderer,200,104,social_status==0?"SERVER DOES NOT SUPPORT PLAYER LIST":"CONNECTING",1,{255,190,170,255});
                if(!social_notice.empty())text(renderer,200,420,social_notice,1,{255,190,170,255});
                for(std::size_t i=0;i<social_players.size() && i<32;++i) {
                    const auto& p=social_players[i];int x=200+int(i/16)*285,y=104+int(i%16)*19;
                    text(renderer,x,y,p.nickname+(p.id==self_id?" (YOU)":"")+"  "+(p.ping<0?"--":std::to_string(p.ping)+" MS"),1,{230,245,232,255});
                }
            }
        }
        if(debug) {
            SDL_RendererInfo info{}; SDL_GetRendererInfo(renderer,&info);
            std::string driver=info.name?info.name:"UNKNOWN";
            for(auto& c:driver) c=static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            auto fmt=[](double d) { char b[48]; std::snprintf(b,sizeof(b),"%.1f",d); return std::string(b); };
            const std::string target_info=(selected.voxel && selected.voxel!=255)
                ? (std::string(voxel_material_label(selected.voxel)) + " (#" + std::to_string(unsigned(selected.voxel)) + ")")
                : std::string("NONE");
            rect(renderer,8,45,510,274,{8,19,24,210});
            text(renderer,18,56,"F3 / VOXGIE DEBUG",2,{160,235,194,255});
            text(renderer,18,84,"FPS " + fmt(fps) + "  FRAME " + fmt(frame_ms) + " MS  SCENE " + fmt(render_ms) + " MS",1,{235,244,236,255});
            text(renderer,18,102,"XYZ VOXELS " + fmt(player.feet.x) + " / " + fmt(player.feet.y) + " / " + fmt(player.feet.z),1,{235,244,236,255});
            auto cp=address_of(pos).chunk;
            text(renderer,18,120,"CHUNK " + std::to_string(cp.x) + " / " + std::to_string(cp.y) + " / " + std::to_string(cp.z),1,{235,244,236,255});
            text(renderer,18,138,"DIST NATIVE " + std::to_string(native_dist) + " / TOTAL " + std::to_string(total_dist) + " / LOADED " + std::to_string(cache.size()),1,{235,244,236,255});
            text(renderer,18,156,"PLAYERS " + std::to_string(others.size()+1) + (gl_scene ? "  WORKERS " + std::to_string(gl_scene->native_worker_threads()) + "+" + std::to_string(gl_scene->lod_worker_threads()) : ""),1,{235,244,236,255});
            text(renderer,18,174,(gl_scene ? "OPENGL MESHES " + std::to_string(gl_scene->mesh_count()) + "  LOD " + std::to_string(gl_scene->lod_drawable_count()) + " (L" + std::to_string(gl_scene->active_lod_levels()) + ")" : "TEST FIXTURE") + "  SDL " + driver,1,{235,244,236,255});
            text(renderer,18,192,external?"SERVER " + host : "SERVER EMBEDDED LOCALHOST",1,{235,244,236,255});
            text(renderer,18,210,gl_scene && gl_scene->budget_hit()?"OPENGL MESH BUDGET HIT":"NETWORK " + status,1,{235,244,236,255});
            text(renderer,18,228,"REV CHECKS " + std::to_string(net_stats.revision_checks) + " / FULL " + std::to_string(net_stats.full_chunks) + " / SAME " + std::to_string(net_stats.unchanged_chunks),1,{235,244,236,255});
            text(renderer,18,246,"BIOME " + biome_label(network.terrain_version(),pos) + "  TIME " + time_of_day_label(day_phase),1,{235,244,236,255});
            text(renderer,18,264,"TARGET " + target_info,1,{195,235,210,255});
            text(renderer,18,282,"PRESS N TO STEP TIME OF DAY",1,{180,215,195,255});
        }
        if(loading) {
            rect(renderer,0,0,960,540,{7,22,25,255});
            text(renderer,265,155,"LOADING WORLD",4,{160,235,194,255});
            text(renderer,265,235,have_spawn?"LOADING NEARBY CHUNKS":"CONNECTING AND JOINING SERVER",2,{225,240,226,255});
            text(renderer,265,280,"CHUNKS " + std::to_string(loading_count) + " / " + std::to_string(loading_total),2,{225,240,226,255});
            rect(renderer,265,320,430,18,{40,68,61,255});
            if(loading_total) rect(renderer,265,320,430*loading_count/loading_total,18,{93,166,127,255});
            text(renderer,265,365,"STATUS " + status + " / ESC CANCEL",1,{180,205,190,255});
        }
        if(paused && !loading) {
            rect(renderer,0,0,960,540,{4,12,15,170});
            if(experimental) {
                rect(renderer,225,85,510,440,{20,39,40,245});
                text(renderer,255,104,"EXPERIMENTAL",3,{210,238,255,255});
                text(renderer,255,146,"EXTREME GRAPHICS FEATURES - HIGH MEMORY AND GPU LOAD",1,{255,205,165,255});
                text(renderer,255,166,"PRESS X OR CLICK TO TOGGLE:",1,{180,205,190,255});
                rect(renderer,255,195,450,40,settings.lod_distant_x2?SDL_Color{83,150,110,255}:SDL_Color{47,72,67,255});
                text(renderer,270,209,settings.lod_distant_x2?"X  LOD_DISTANT_X2: ON":"X  LOD_DISTANT_X2: OFF",2,{230,244,233,255});
                text(renderer,255,252,"DOUBLES CLIPMAP LOD HORIZON UP TO 4096 CHUNKS (6554 M)",1,{190,220,200,255});
                text(renderer,255,270,"ADDS ULTRA-WIDE LOD 7 RING WITH STABILIZED FAR FOG",1,{190,220,200,255});
                text(renderer,255,296,"EFFECTIVE TOTAL VIEW: " + std::to_string(total_dist) + " CHUNKS (" + std::to_string((total_dist*16+5)/10) + " M)",1,{160,235,194,255});
                rect(renderer,255,455,450,40,{93,166,127,255});
                text(renderer,382,469,"BACK TO GRAPHICS",2,{12,35,25,255});
                if(!graphics_message.empty()) text(renderer,260,506,graphics_message,1,{255,190,170,255});
            } else if(graphics) {
                rect(renderer,225,85,510,440,{20,39,40,245});
                text(renderer,255,104,"GRAPHICS",3,{237,248,239,255});
                rect(renderer,485,96,220,36,{66,92,108,255});
                text(renderer,502,107,"E EXPERIMENTAL",2,{210,238,255,255});
                text(renderer,260,150,"D  NATIVE DETAIL " + std::to_string(native_dist) + " CHUNKS (" + std::to_string((native_dist*16+5)/10) + " M / 1X VOXELS)",1,{190,220,200,255});
                rect(renderer,255,170,450,40,{47,72,67,255});
                rect(renderer,300,188,380,5,{120,155,145,255});
                auto slider_it=std::find(distance_steps.begin(),distance_steps.end(),settings.distance);
                auto slider_index=slider_it==distance_steps.end()?0:std::distance(distance_steps.begin(),slider_it);
                int knob=300+int(slider_index*380/(distance_steps.size()-1));
                rect(renderer,knob-5,180,10,20,{155,232,184,255});
#ifdef VOXGIE_HEADLESS_TEST
                rect(renderer,255,215,450,40,{47,72,67,255});
                text(renderer,270,229,"R  CPU RESOLUTION " + std::to_string(rw) + " X " + std::to_string(rh),2,{230,244,233,255});
#endif
                rect(renderer,255,260,450,40,{47,72,67,255});
                text(renderer,270,274,settings.fullscreen?"F  FULLSCREEN ON":"F  FULLSCREEN OFF",2,{230,244,233,255});
                text(renderer,260,316,"L  TOTAL VIEW " + std::to_string(total_dist) + " CHUNKS (" + std::to_string((total_dist*16+5)/10) + (total_dist>native_dist?(settings.lod_distant_x2?" M / SMOOTH LOD X2)":" M / SMOOTH LOD)"):" M / LOD OFF)"),1,{190,220,200,255});
                rect(renderer,255,336,450,40,{47,72,67,255});
                rect(renderer,300,354,380,5,{120,155,145,255});
                const int base_tot_dist=effective_total_distance(settings.distance,settings.total_distance,false);
                auto tot_it=std::lower_bound(total_distance_steps.begin(),total_distance_steps.end(),base_tot_dist);
                auto tot_index=tot_it==total_distance_steps.end()?std::ptrdiff_t(total_distance_steps.size()-1):std::distance(total_distance_steps.begin(),tot_it);
                int tot_knob=300+int(tot_index*380/(total_distance_steps.size()-1));
                rect(renderer,tot_knob-5,346,10,20,{155,232,184,255});
                text(renderer,260,384,"DRAG SLIDERS OR PRESS D / L",1,{180,195,185,255});
                rect(renderer,255,405,450,40,{47,72,67,255});
                text(renderer,270,419,settings.vsync?"T  VSYNC ON":"T  VSYNC OFF",2,{230,244,233,255});
                rect(renderer,255,455,450,40,{93,166,127,255});
                text(renderer,420,469,"BACK",2,{12,35,25,255});
                if(!graphics_message.empty()) text(renderer,260,506,graphics_message,1,{255,190,170,255});
            } else {
                rect(renderer,310,125,340,390,{20,39,40,245});
                text(renderer,415,185,"PAUSED",3,{237,248,239,255});
                text(renderer,343,228,"SERVER KEEPS RUNNING",1,{164,199,181,255});
                rect(renderer,350,260,260,40,{93,166,127,255}); text(renderer,420,273,"RESUME",2,{12,35,25,255});
                rect(renderer,350,316,260,40,{47,72,67,255}); text(renderer,400,329,"GRAPHICS",2,{230,244,233,255});
                rect(renderer,350,372,260,40,{47,72,67,255}); text(renderer,438,385,"QUIT",2,{230,244,233,255});
                if(!external) {
                    rect(renderer,350,422,260,40,{47,72,67,255});
                    text(renderer,365,435,lan.status==1?"CLOSE LAN":lan_confirm?"CONFIRM OPEN LAN":"OPEN TO LAN",2,{230,244,233,255});
                    text(renderer,320,478,lan.status==-1?"LAN PORT BUSY":lan.status==1?"LAN OPEN TCP 27022 / NO AUTH":"LAN HAS NO AUTH / TRUSTED NETWORK ONLY",1,{255,190,170,255});
                } else text(renderer,380,478,"ESC RESUME / Q QUIT",1,{180,205,190,255});
            }
        }
        ++frames;
        if(!early_screenshot.empty() && !early_saved && Clock::now()-started>std::chrono::seconds(3)) {
            if(!save_screenshot(renderer,early_screenshot.c_str())) { std::cerr<<"Early screenshot failed\n"; result=1; running=false; }
            early_saved=true;
        }
        if(!screenshot.empty() && Clock::now()-started>std::chrono::seconds(smoke_seconds)) {
            if(!network.connected() || cache.empty() || fog_regressed || (exercise && (!player.flying || !paused || !sent_resume || !sent_second_pause)) || (graphics_smoke && (!debug || !graphics || settings.distance!=1024 || graphics_stage!=10 || !graphics_message.empty() || settings.resolution!=400 || !settings.fullscreen || settings.opengl_present)) || (experimental_smoke && (!paused || !graphics || !experimental || exp_stage!=3 || !settings.lod_distant_x2)) || (debug_smoke && !debug) || (brush_smoke && (!player.flying || brush_radius!=2 || brush_stage!=3)) || (loading_smoke && loading) || (lan_smoke && (lan_stage!=4 || lan.status!=0)) || (discover_smoke && !external) || (social_smoke && (social_stage!=2 || !show_players || social_status!=1 || social_players.empty() || social_messages.empty() || social_messages.back().text!="\xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82")) || (jump_smoke && (jump_stage!=1 || jump_peak<jump_start+5 || std::abs(player.feet.y-jump_start)>0.1)) || (gl_smoke && (!gl_scene || gl_stage!=7 || !settings.fullscreen || paused || gl_scene->mesh_count()==0)) || !save_screenshot(renderer,screenshot.c_str())) { std::cerr<<"Smoke test failed: "<<status<<" stage="<<graphics_stage<<" debug="<<debug<<" graphics="<<graphics<<" experimental="<<experimental<<" distance="<<settings.distance<<" resolution="<<settings.resolution<<" fullscreen="<<settings.fullscreen<<" lod_x2="<<settings.lod_distant_x2<<" fog_regressed="<<fog_regressed<<" message="<<graphics_message<<'\n';result=1; }
            if(social_smoke && result==0)std::cout<<"SOCIAL SMOKE OK "<<social_players.size()<<" "<<social_messages.size()<<std::endl;
            std::cout << "Frames: " << frames << " in " << std::chrono::duration<double>(Clock::now()-started).count() << " seconds; loaded chunks: " << cache.size() << "; full chunks: " << net_stats.full_chunks << "; same chunks: " << net_stats.unchanged_chunks << "; backend: " << (gl_scene?"OPENGL":"TEST") << "; max frame ms: " << max_frame_ms << "; frames over 100ms: " << slow_frames << "\n";
            running=false;
        }
        const auto present_start=session_log.active()?Clock::now():Clock::time_point{};SDL_RenderPresent(renderer);
        if(session_log.active() && frames>1 && dt>0) {
            const auto present_end=Clock::now();
            const double elapsed=dt*1000, present=std::chrono::duration<double,std::milli>(present_end-present_start).count();
            ++frame_stats.count;frame_stats.frame_sum+=elapsed;frame_stats.frame_max=std::max(frame_stats.frame_max,elapsed);
            frame_stats.over_16+=elapsed>16.667;frame_stats.over_33+=elapsed>33.333;frame_stats.over_100+=elapsed>100.;
            frame_stats.scene_sum+=render_ms;frame_stats.scene_max=std::max(frame_stats.scene_max,render_ms);
            frame_stats.present_sum+=present;frame_stats.present_max=std::max(frame_stats.present_max,present);
            if(gl_scene && gl_timing_enabled) {
                ++frame_stats.gl_frames;
                frame_stats.gl_prepare_sum+=gl_timing.prepare_ms;frame_stats.gl_prepare_max=std::max(frame_stats.gl_prepare_max,gl_timing.prepare_ms);
                frame_stats.gl_prune_sum+=gl_timing.prune_ms;frame_stats.gl_prune_max=std::max(frame_stats.gl_prune_max,gl_timing.prune_ms);
                frame_stats.gl_draw_sum+=gl_timing.terrain_draw_ms;frame_stats.gl_draw_max=std::max(frame_stats.gl_draw_max,gl_timing.terrain_draw_ms);
                frame_stats.gl_lod_prepare_sum+=gl_timing.lod_prepare_ms;frame_stats.gl_lod_prepare_max=std::max(frame_stats.gl_lod_prepare_max,gl_timing.lod_prepare_ms);
                frame_stats.gl_lod_draw_sum+=gl_timing.lod_draw_ms;frame_stats.gl_lod_draw_max=std::max(frame_stats.gl_lod_draw_max,gl_timing.lod_draw_ms);
                frame_stats.gl_mesh_entries_max=std::max(frame_stats.gl_mesh_entries_max,gl_timing.mesh_entries);
                frame_stats.gl_terrain_draws_max=std::max(frame_stats.gl_terrain_draws_max,gl_timing.terrain_draws);
                frame_stats.gl_lod_mesh_entries_max=std::max(frame_stats.gl_lod_mesh_entries_max,gl_timing.lod_mesh_entries);
                frame_stats.gl_lod_draws_max=std::max(frame_stats.gl_lod_draws_max,gl_timing.lod_draws);
                frame_stats.gl_lod_gpu_bytes_max=std::max(frame_stats.gl_lod_gpu_bytes_max,gl_timing.lod_gpu_bytes);
            }
            frame_stats.paused+=paused;frame_stats.loading+=loading;frame_stats.backends|=gl_scene?1u:4u;
            if(present_end-last_frame_log>=std::chrono::seconds(2)) {
                const double n=frame_stats.count;
                session_log.write("frame_timing",{{"frames",std::to_string(frame_stats.count)},
                    {"frame_ms_mean",std::to_string(frame_stats.frame_sum/n)},{"frame_ms_max",std::to_string(frame_stats.frame_max)},
                    {"over_16_7ms",std::to_string(frame_stats.over_16)},{"over_33_3ms",std::to_string(frame_stats.over_33)},
                    {"over_100ms",std::to_string(frame_stats.over_100)},{"scene_cpu_ms_mean",std::to_string(frame_stats.scene_sum/n)},
                    {"scene_cpu_ms_max",std::to_string(frame_stats.scene_max)},{"present_cpu_ms_mean",std::to_string(frame_stats.present_sum/n)},
                    {"present_cpu_ms_max",std::to_string(frame_stats.present_max)},{"paused_frames",std::to_string(frame_stats.paused)},
                    {"loading_frames",std::to_string(frame_stats.loading)},{"backend",frame_stats.backends==1?"OPENGL":frame_stats.backends==4?"TEST":"MIXED"},
                    {"gl_timing_enabled",gl_timing_enabled?"yes":"no"},{"gl_frames",std::to_string(frame_stats.gl_frames)},
                    {"gl_prepare_cpu_ms_mean",std::to_string(frame_stats.gl_frames?frame_stats.gl_prepare_sum/frame_stats.gl_frames:0)},
                    {"gl_prepare_cpu_ms_max",std::to_string(frame_stats.gl_prepare_max)},
                    {"gl_prune_cpu_ms_mean",std::to_string(frame_stats.gl_frames?frame_stats.gl_prune_sum/frame_stats.gl_frames:0)},
                    {"gl_prune_cpu_ms_max",std::to_string(frame_stats.gl_prune_max)},
                    {"gl_terrain_draw_cpu_ms_mean",std::to_string(frame_stats.gl_frames?frame_stats.gl_draw_sum/frame_stats.gl_frames:0)},
                    {"gl_terrain_draw_cpu_ms_max",std::to_string(frame_stats.gl_draw_max)},
                    {"gl_lod_prepare_cpu_ms_mean",std::to_string(frame_stats.gl_frames?frame_stats.gl_lod_prepare_sum/frame_stats.gl_frames:0)},
                    {"gl_lod_prepare_cpu_ms_max",std::to_string(frame_stats.gl_lod_prepare_max)},
                    {"gl_lod_draw_cpu_ms_mean",std::to_string(frame_stats.gl_frames?frame_stats.gl_lod_draw_sum/frame_stats.gl_frames:0)},
                    {"gl_lod_draw_cpu_ms_max",std::to_string(frame_stats.gl_lod_draw_max)},
                    {"gl_mesh_entries_max",std::to_string(frame_stats.gl_mesh_entries_max)},
                    {"gl_terrain_draws_max",std::to_string(frame_stats.gl_terrain_draws_max)},
                    {"gl_lod_mesh_entries_max",std::to_string(frame_stats.gl_lod_mesh_entries_max)},
                    {"gl_lod_draws_max",std::to_string(frame_stats.gl_lod_draws_max)},
                    {"gl_lod_gpu_bytes_max",std::to_string(frame_stats.gl_lod_gpu_bytes_max)}});
                frame_stats={};last_frame_log=present_end;
            }
        }
        // Do not impose a millisecond sleep on every active frame when the
        // player asks for uncapped rendering. Yield without a fixed delay;
        // paused/loading screens retain a short sleep to reduce power usage.
        SDL_Delay(paused || loading ? 1 : 0);
    }
    } // network client closes while the embedded server is still running
    server_running=false;
    if (local_server.joinable()) local_server.join();
     gl_scene.reset(); SDL_DestroyTexture(tex);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(win);SDL_Quit();
    session_log.write("client_stop",{{"result",std::to_string(result)}});
    return result;
}
