#include "voxgie/world.hpp"
#include <algorithm>
#include <cassert>

namespace voxgie {
namespace {
std::uint64_t mix(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}
std::int64_t floor_div(std::int64_t n, std::int64_t d) noexcept {
    const auto q = n / d, r = n % d;
    return q - (r < 0 ? 1 : 0);
}
int height(std::int64_t x, std::int64_t z) noexcept {
    // Smooth, deterministic integer interpolation between terrain control points.
    constexpr std::int64_t scale = 32;
    const auto gx = floor_div(x, scale), gz = floor_div(z, scale);
    const auto fx = x - gx * scale, fz = z - gz * scale;
    auto sample = [](std::int64_t a, std::int64_t b) -> std::int64_t {
        return static_cast<int>(mix(static_cast<std::uint64_t>(a) ^ mix(static_cast<std::uint64_t>(b))) % 33) - 16;
    };
    auto a = sample(gx, gz) * (scale - fx) + sample(gx + 1, gz) * fx;
    auto b = sample(gx, gz + 1) * (scale - fx) + sample(gx + 1, gz + 1) * fx;
    return static_cast<int>(floor_div(a * (scale - fz) + b * fz, scale * scale));
}
}
std::size_t Vec3Hash::operator()(const Vec3& p) const noexcept {
    return static_cast<std::size_t>(mix(static_cast<std::uint64_t>(p.x)) ^ mix(static_cast<std::uint64_t>(p.y) + 1) ^ mix(static_cast<std::uint64_t>(p.z) + 2));
}
Address address_of(Vec3 p) noexcept {
    Vec3 c{floor_div(p.x, chunk_edge), floor_div(p.y, chunk_edge), floor_div(p.z, chunk_edge)};
    return {c, static_cast<int>(p.x - c.x * chunk_edge), static_cast<int>(p.y - c.y * chunk_edge), static_cast<int>(p.z - c.z * chunk_edge)};
}
bool valid_voxel_position(Vec3 p) noexcept {
    auto ok = [](std::int64_t n) { return n >= -coordinate_limit && n < coordinate_limit; };
    return ok(p.x) && p.y >= -vertical_coordinate_limit && p.y < vertical_coordinate_limit && ok(p.z);
}
bool valid_chunk_position(Vec3 p) noexcept {
    // Only complete chunks inside the supported voxel domain are exposed.
    constexpr auto lo = -(coordinate_limit / chunk_edge);
    constexpr auto hi = coordinate_limit / chunk_edge - 1;
    return p.x >= lo && p.x <= hi && p.y >= -vertical_chunk_limit && p.y < vertical_chunk_limit && p.z >= lo && p.z <= hi;
}
std::size_t index(int x, int y, int z) noexcept {
    assert(x >= 0 && x < chunk_edge && y >= 0 && y < chunk_edge && z >= 0 && z < chunk_edge);
    return static_cast<std::size_t>(x + chunk_edge * (z + chunk_edge * y));
}
Voxel generated_voxel(Vec3 p) noexcept {
    // Terrain heights lie within [-16, 16]; skip hashing above and below its surface band.
    if (p.y > 16) return air;
    if (p.y < -31) return stone;
    const auto h = height(p.x, p.z);
    if (p.y > h) return air;
    if (p.y == h) return grass;
    if (p.y >= h - 15) return dirt;
    return stone;
}
Chunk World::generate_chunk(Vec3 c) const {
    Chunk out{};
    const auto base_y = c.y * chunk_edge;
    if (base_y > 16) { out.fill(air); return out; }
    if (base_y + chunk_edge - 1 < -31) { out.fill(stone); return out; }
    // Height depends only on X/Z: compute it once per column, not once per voxel.
    for (int z=0; z<chunk_edge; ++z) for (int x=0; x<chunk_edge; ++x) {
        const auto h = height(c.x * chunk_edge + x, c.z * chunk_edge + z);
        for (int y=0; y<chunk_edge; ++y) {
            const auto wy=base_y+y;
            out[index(x,y,z)] = wy>h ? air : wy==h ? grass : wy>=h-15 ? dirt : stone;
        }
    }
    return out;
}
Voxel World::get(Vec3 p) const {
    auto a = address_of(p);
    auto it = chunks_.find(a.chunk);
    return it == chunks_.end() ? generated_voxel(p) : it->second[index(a.x,a.y,a.z)];
}
bool World::set(Vec3 p, Voxel value) {
    if (!valid_voxel_position(p) || value > max_material) return false;
    auto a = address_of(p);
    auto it = chunks_.find(a.chunk);
    if (it != chunks_.end() && it->second[index(a.x,a.y,a.z)] == value) return true;
    if (it == chunks_.end()) {
        if (generated_voxel(p) == value) return true;
        if (chunks_.size() >= max_modified_chunks_) return false;
        it = chunks_.emplace(a.chunk, generate_chunk(a.chunk)).first;
    }
    it->second[index(a.x,a.y,a.z)] = value;
    ++revisions_[a.chunk]; record_change(a.chunk);
    return true;
}
bool World::load_chunk(Vec3 c, const Chunk& data) {
    if (!valid_chunk_position(c) || !can_modify(c) ||
        std::any_of(data.begin(), data.end(), [](Voxel v) { return v > max_material; })) return false;
    chunks_[c] = data;
    ++revisions_[c]; record_change(c);
    return true;
}
void World::record_change(Vec3 c) {
    changes_.push_back({++sequence_,c});
    if (changes_.size()>change_history_limit) changes_.pop_front();
}
bool World::changes_since(std::uint64_t since, std::vector<Vec3>& out) const {
    if (since>sequence_ || (!changes_.empty() && since<changes_.front().sequence-1)) return false;
    for (const auto& change:changes_) if (change.sequence>since) out.push_back(change.chunk);
    return true;
}
std::uint64_t World::revision(Vec3 c) const noexcept {
    auto it=revisions_.find(c); return it==revisions_.end() ? 0 : it->second;
}
Chunk World::chunk(Vec3 c) const {
    auto it = chunks_.find(c);
    return it == chunks_.end() ? generate_chunk(c) : it->second;
}
}
