#include "voxgie/protocol.hpp"
#include "voxgie/storage.hpp"
#include <charconv>
#include <sstream>
#include <vector>
namespace voxgie {
namespace {
bool number(const std::string& s, std::int64_t& n) {
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
    return ec == std::errc{} && end == s.data() + s.size();
}
}
std::string handle_request(World& w, std::string_view line, Storage* storage) {
    std::istringstream in{std::string(line)};
    std::vector<std::string> t;
    for (std::string s; in >> s;) t.push_back(s);
    if (t.size() == 1 && t[0] == "HELLO") return "OK VOXGIE 2\n";
    if (t.size() == 1 && t[0] == "REVISION") return "OK " + std::to_string(w.sequence()) + "\n";
    if (!t.empty() && t[0] == "CHANGES") {
        std::int64_t since=0;
        if(t.size()!=2 || !number(t[1],since) || since<0) return "ERR arguments\n";
        if(static_cast<std::uint64_t>(since)>w.sequence()) return "ERR range\n";
        std::vector<Vec3> changes;
        if(!w.changes_since(static_cast<std::uint64_t>(since),changes)) return "RESET " + std::to_string(w.sequence()) + "\n";
        std::string out="OK " + std::to_string(w.sequence()) + " " + std::to_string(changes.size());
        for(const auto& c:changes) out += " " + std::to_string(c.x) + " " + std::to_string(c.y) + " " + std::to_string(c.z);
        return out + "\n";
    }
    if (t.size() == 1 && t[0] == "STATS") return "OK " + std::to_string(w.modified_chunks()) + "\n";
    if (t.empty() || (t[0] != "GET" && t[0] != "SET" && t[0] != "CHUNK" && t[0] != "CHUNK_IF")) return "ERR command\n";
    if (t.size() != ((t[0] == "SET" || t[0] == "CHUNK_IF") ? 5u : 4u)) return "ERR arguments\n";
    Vec3 p; std::int64_t material = 0;
    if (!number(t[1], p.x) || !number(t[2], p.y) || !number(t[3], p.z) ||
        ((t[0] == "SET" || t[0] == "CHUNK_IF") && !number(t[4], material))) return "ERR arguments\n";
    if (t[0] == "CHUNK" || t[0] == "CHUNK_IF") {
        if (!valid_chunk_position(p)) return "ERR range\n";
        if (t[0] == "CHUNK_IF" && material < -1) return "ERR arguments\n";
        auto revision=w.revision(p);
        if (t[0] == "CHUNK_IF" && material >= 0 && static_cast<std::uint64_t>(material) == revision) return "SAME\n";
        auto chunk = w.chunk(p);
        constexpr char hex[] = "0123456789abcdef";
        std::string out = "OK ";
        if (t[0] == "CHUNK_IF") out += std::to_string(revision) + " ";
        out.reserve(out.size() + chunk_volume * 2 + 1);
        for (auto v : chunk) { out += hex[v >> 4]; out += hex[v & 15]; }
        return out + '\n';
    }
    if (!valid_voxel_position(p)) return "ERR range\n";
    if (t[0] == "GET") return "OK " + std::to_string(w.get(p)) + "\n";
    if (material < 0 || material > stone) return "ERR material\n";
    if (storage) {
        std::string error;
        return storage->set(w, p, static_cast<Voxel>(material), error) ? "OK\n" : "ERR " + error + "\n";
    }
    return w.set(p, static_cast<Voxel>(material)) ? "OK\n" : "ERR capacity\n";
}
}
