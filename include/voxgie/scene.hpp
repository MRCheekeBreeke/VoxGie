#pragma once
#include "voxgie/storage.hpp"
#include "voxgie/fragments.hpp"
#include <functional>
#include <string>
namespace voxgie {
// Server-authoritative provisional scene. Terrain remains in World, while
// bodies are saved separately and projected into a read-only chunk view.
class Scene {
public:
    Scene(World& world,Storage& storage);
    std::string break_blocks(Vec3 centre,int radius);
    bool tick(double dt,const std::function<bool(Vec3)>& external_blocked);
    bool checkpoint(std::string& error);
    bool has_bodies() const noexcept {return !bodies_.empty();}
    const std::vector<StoredBody>& bodies() const noexcept {return bodies_;}
private:
    World& world_;Storage& storage_;
    std::vector<StoredBody> bodies_;
    std::uint64_t next_id_=1;
    bool dirty_=false;
    void refresh_view();
};
}
