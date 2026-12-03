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
    int uniform=-1;
    std::vector<std::pair<std::size_t,Voxel>> lamps;
    void index_lamps() {
        lamps.clear();
        for(std::size_t i=0;i<blocks.size();++i) if(blocks[i]>=red_lamp && blocks[i]<=blue_lamp) lamps.push_back({i,blocks[i]});
    }
};
}
