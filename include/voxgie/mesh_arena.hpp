#pragma once
#include <cstddef>
#include <map>
#include <iterator>
#include <optional>

namespace voxgie {
// Stable offsets in a bounded linear vertex buffer. Freed ranges coalesce and
// the tail contracts; live allocations never move unless the caller compacts.
class MeshArena {
    std::size_t capacity_, extent_=0;
    std::map<std::size_t,std::size_t> free_;
public:
    explicit MeshArena(std::size_t capacity):capacity_(capacity) {}
    std::size_t extent() const noexcept {return extent_;}
    void clear() {extent_=0;free_.clear();}
    std::optional<std::size_t> allocate(std::size_t count) {
        if(!count)return std::size_t(0);
        for(auto it=free_.begin();it!=free_.end();++it) if(it->second>=count) {
            auto offset=it->first, remaining=it->second-count;
            free_.erase(it);if(remaining)free_.emplace(offset+count,remaining);
            return offset;
        }
        if(count>capacity_-extent_)return std::nullopt;
        auto offset=extent_;extent_+=count;return offset;
    }
    bool release(std::size_t offset,std::size_t count) {
        if(!count || offset>=extent_ || count>extent_-offset)return false;
        auto next=free_.lower_bound(offset);
        if(next!=free_.end() && next->first<offset+count)return false;
        if(next!=free_.begin()) {
            auto prev=std::prev(next);
            if(prev->first+prev->second>offset)return false;
            if(prev->first+prev->second==offset) {offset=prev->first;count+=prev->second;free_.erase(prev);}
        }
        if(next!=free_.end() && offset+count==next->first) {count+=next->second;free_.erase(next);}
        if(offset+count==extent_)extent_=offset;
        else free_.emplace(offset,count);
        return true;
    }
};
}
