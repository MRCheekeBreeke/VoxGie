#pragma once
#include "voxgie/world.hpp"
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>
namespace voxgie {
inline constexpr std::size_t no_drawable_mesh = std::numeric_limits<std::size_t>::max();
template<class BufferId> struct DrawableMesh {
    Vec3 coord{};
    BufferId buffer{};
    int count=0;
};
static_assert(sizeof(DrawableMesh<std::uint32_t>)==32);
// Dense O(1) list of non-empty terrain VBOs so drawing, budget checks and
// eviction skip enclosed or rejected zero-buffer entries in the metadata map.
template<class BufferId> class DrawableMeshList {
    std::vector<DrawableMesh<BufferId>> items_;
public:
    const std::vector<DrawableMesh<BufferId>>& items() const noexcept {return items_;}
    std::size_t size() const noexcept {return items_.size();}
    bool empty() const noexcept {return items_.empty();}
    std::size_t insert(Vec3 coord,BufferId buffer,int count) {
        const auto index=items_.size();
        items_.push_back({coord,buffer,count});
        return index;
    }
    void pop_back() noexcept {items_.pop_back();}
    template<class Meshes>
    void erase(std::size_t index,Meshes& meshes) {
        const auto last=items_.size()-1;
        if(index!=last) {
            items_[index]=items_[last];
            meshes.at(items_[index].coord).draw_index=index;
        }
        items_.pop_back();
    }
};
}
