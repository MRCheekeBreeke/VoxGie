#pragma once
#include "voxgie/world.hpp"
#include <atomic>
#include <cstdint>
#include <utility>
#include <vector>

namespace voxgie {
// Immutable after publication. The server may construct a local snapshot and
// hand the very same allocation to the client cache, without hex encoding.
struct CachedChunk {
    inline static std::atomic<std::uint64_t> serial{0};
    const std::uint64_t identity=++serial;
    Chunk blocks{};
    bool empty=true;
    bool all_opaque_solid=false;
    int uniform=-1;
    std::vector<std::pair<std::size_t,Voxel>> lamps;
    void index_lamps() {
        lamps.clear();
        bool solid_ok=true;
        for(std::size_t i=0;i<blocks.size();++i) {
            const Voxel v=blocks[i];
            if(v==air || v==water) solid_ok=false;
            if(v>=red_lamp && v<=blue_lamp) lamps.push_back({i,v});
        }
        all_opaque_solid=solid_ok;
    }
    bool is_fully_opaque_solid() const noexcept {
        return all_opaque_solid || (uniform>0 && uniform!=int(water));
    }
};
}
