#include "voxgie/protocol.hpp"
#include "voxgie/storage.hpp"
#include <charconv>
#include <sstream>
#include <vector>
#include <unordered_map>
#include <algorithm>
namespace voxgie {
namespace {
bool number(const std::string& s, std::int64_t& n) {
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
    return ec == std::errc{} && end == s.data() + s.size();
}
}
std::string handle_request(World& w, std::string_view line, Storage* storage, bool include_body_view) {
    std::istringstream in{std::string(line)};
    std::vector<std::string> t;
    for (std::string s; in >> s;) t.push_back(s);
    if (t.size() == 1 && t[0] == "HELLO") return include_body_view?"OK VOXGIE 8\n":"OK VOXGIE 9\n";
    const auto sequence=include_body_view?w.sequence():w.terrain_sequence();
    if (t.size() == 1 && t[0] == "REVISION") return "OK " + std::to_string(sequence) + "\n";
    if (!t.empty() && t[0] == "CHANGES") {
        std::int64_t since=0;
        if(t.size()!=2 || !number(t[1],since) || since<0) return "ERR arguments\n";
        if(static_cast<std::uint64_t>(since)>sequence) return "ERR range\n";
        std::vector<Vec3> changes;
        bool ok=include_body_view?w.changes_since(static_cast<std::uint64_t>(since),changes):w.terrain_changes_since(static_cast<std::uint64_t>(since),changes);
        if(!ok)return "RESET " + std::to_string(sequence) + "\n";
        std::string out="OK " + std::to_string(sequence) + " " + std::to_string(changes.size());
        out.reserve(out.size() + changes.size() * 12 + 2);
        for(const auto& c:changes) {
            out.push_back(' '); out += std::to_string(c.x);
            out.push_back(' '); out += std::to_string(c.y);
            out.push_back(' '); out += std::to_string(c.z);
        }
        out.push_back('\n');
        return out;
    }
    if (!t.empty() && t[0] == "WORLD_INFO") {
        if(t.size()!=1)return "ERR arguments\n";
        std::string out = "OK " + std::to_string(static_cast<int>(w.terrain_version()));
        if (w.seed() != 0) out += " " + std::to_string(w.seed());
        out.push_back('\n');
        return out;
    }
    if (!t.empty() && t[0]=="SKY2") {
        std::int64_t x=0,z=0;
        if(t.size()!=3 || !number(t[1],x) || !number(t[2],z))return "ERR arguments\n";
        auto heights=w.sky_layers(x,z);if(!heights)return "ERR range\n";
        std::string out="OK";
        out.reserve(3072);
        for(auto h:heights->all) { out.push_back(' '); out+=std::to_string(h); }
        for(auto h:heights->solid) { out.push_back(' '); out+=std::to_string(h); }
        out.push_back('\n');
        return out;
    }
    if (!t.empty() && t[0]=="SKY") {
        std::int64_t x=0,z=0;
        if(t.size()!=3 || !number(t[1],x) || !number(t[2],z))return "ERR arguments\n";
        auto heights=w.sky_occluders(x,z);if(!heights)return "ERR range\n";
        std::string out="OK";
        out.reserve(1536);
        for(auto h:*heights) { out.push_back(' '); out+=std::to_string(h); }
        out.push_back('\n');
        return out;
    }
    if (t.size() == 1 && t[0] == "STATS") return "OK " + std::to_string(w.modified_chunks()) + "\n";
    if (t.empty() || (t[0] != "GET" && t[0] != "WATER" && t[0] != "SET" && t[0] != "CHUNK" && t[0] != "CHUNK_IF" && t[0] != "CHUNK_PACK" && t[0] != "BREAK" && t[0] != "PLACE")) return "ERR command\n";
    if (t.size() != ((t[0] == "SET" || t[0] == "CHUNK_IF" || t[0] == "CHUNK_PACK" || t[0] == "BREAK" || t[0] == "PLACE") ? 5u : 4u)) return "ERR arguments\n";
    Vec3 p; std::int64_t material = 0;
    if (!number(t[1], p.x) || !number(t[2], p.y) || !number(t[3], p.z) ||
        ((t[0] == "SET" || t[0] == "CHUNK_IF" || t[0] == "CHUNK_PACK" || t[0] == "BREAK" || t[0] == "PLACE") && !number(t[4], material))) return "ERR arguments\n";
    if (t[0] == "CHUNK" || t[0] == "CHUNK_IF" || t[0] == "CHUNK_PACK") {
        if (!valid_chunk_position(p)) return "ERR range\n";
        if (t[0] != "CHUNK" && material < -1) return "ERR arguments\n";
        auto revision=include_body_view?w.revision(p):w.terrain_revision(p);
        if (t[0] != "CHUNK" && material >= 0 && static_cast<std::uint64_t>(material) == revision) return "SAME\n";
        if(t[0]=="CHUNK_PACK")if(auto uniform=w.known_uniform_chunk(p,include_body_view))
            return "OK " + std::to_string(revision) + " U " + std::to_string(*uniform) + "\n";
        auto chunk = include_body_view?w.view_chunk(p):w.chunk(p);
        if(!include_body_view)for(auto& v:chunk)v=material_of(v);
        if (t[0] == "CHUNK_PACK" && std::all_of(chunk.begin()+1,chunk.end(),[&](Voxel v){return v==chunk[0];}))
            return "OK " + std::to_string(revision) + " U " + std::to_string(chunk[0]) + "\n";
        constexpr char hex[] = "0123456789abcdef";
        std::string out = "OK ";
        if (t[0] != "CHUNK") out += std::to_string(revision) + " ";
        out.reserve(out.size() + chunk_volume * 2 + 1);
        for (auto v : chunk) { out += hex[v >> 4]; out += hex[v & 15]; }
        return out + '\n';
    }
    if (!valid_voxel_position(p)) return "ERR range\n";
    if (t[0] == "BREAK") {
        if (material < 0 || material > max_brush_radius) return "ERR radius\n";
        int r=static_cast<int>(material), count=0;
        std::unordered_map<Vec3,Chunk,Vec3Hash> changed;
        for(int dy=-r;dy<=r;++dy) for(int dz=-r;dz<=r;++dz) for(int dx=-r;dx<=r;++dx) {
            if(dx*dx+dy*dy+dz*dz>r*r) continue;
            Vec3 q{p.x+dx,p.y+dy,p.z+dz};
            if(!valid_voxel_position(q) || w.get(q)==air || w.get(q)==water) continue;
            auto a=address_of(q); auto it=changed.find(a.chunk);
            if(it==changed.end()) it=changed.emplace(a.chunk,w.chunk(a.chunk)).first;
            it->second[index(a.x,a.y,a.z)]=air; ++count;
        }
        std::size_t new_chunks=0; for(const auto& [c,chunk]:changed) { (void)chunk; if(!w.has_chunk(c)) ++new_chunks; }
        if(new_chunks>w.remaining_chunks()) return "ERR capacity\n";
        if(storage) {
            std::vector<std::pair<Vec3,Chunk>> updates;updates.reserve(changed.size());
            for(const auto& item:changed)updates.push_back(item);
            std::string error;if(!storage->set_chunks(w,updates,error))return "ERR " + (error.empty()?std::string("capacity"):error) + "\n";
        } else for(const auto& [c,chunk]:changed) if(!w.load_chunk(c,chunk)) return "ERR capacity\n";
        return "OK " + std::to_string(count) + "\n";
    }
    if (t[0] == "GET") return "OK " + std::to_string(include_body_view?w.view_get(p):material_of(w.get(p))) + "\n";
    if (t[0] == "WATER") return "OK " + std::to_string(water_amount(w.get(p))) + "\n";
    if (t[0] == "PLACE") {
        if(material < red_lamp || material > water) return "ERR material\n";
        if((w.view_get(p)!=air && w.get(p)!=water) || w.has_body_voxel(p)) return "ERR occupied\n";
    } else {
        if (material < 0 || material > max_material) return "ERR material\n";
        if (w.has_body_voxel(p)) return "ERR occupied\n";
    }
    if(material==water) {
        if(w.water_units()-water_amount(w.get(p))+8>max_water_units)return "ERR capacity\n";
        auto a=address_of(p);auto chunk=w.chunk(a.chunk);chunk[index(a.x,a.y,a.z)]=make_water(8);
        if(storage) {std::string error;return storage->set_chunks(w,{{a.chunk,chunk}},error)?"OK\n":"ERR "+error+"\n";}
        return w.load_chunk(a.chunk,chunk)?"OK\n":"ERR capacity\n";
    }
    if (storage) {
        std::string error;
        return storage->set(w, p, static_cast<Voxel>(material), error) ? "OK\n" : "ERR " + error + "\n";
    }
    return w.set(p, static_cast<Voxel>(material)) ? "OK\n" : "ERR capacity\n";
}
}
