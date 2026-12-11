#include "voxgie/world_catalog.hpp"
#include "voxgie/social.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <sstream>

namespace voxgie {
namespace {

std::uint64_t now_unix_seconds() noexcept {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto sec = std::chrono::duration_cast<std::chrono::seconds>(now).count();
    return sec > 0 ? static_cast<std::uint64_t>(sec) : 1ULL;
}

bool safe_folder_id(std::string_view id) noexcept {
    if (id.empty() || id.size() > 80 || id == "." || id == "..") return false;
    for (unsigned char c : id) {
        if (c < 32 || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
    }
    if (id.back() == '.' || id.back() == ' ') return false;
    return true;
}

std::string make_folder_slug(std::string_view display_name) {
    std::string slug;
    slug.reserve(32);
    for (unsigned char c : display_name) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            slug.push_back(static_cast<char>(c));
        } else if (c >= 'A' && c <= 'Z') {
            slug.push_back(static_cast<char>(c + 32));
        } else if ((c == ' ' || c == '_' || c == '-') && !slug.empty() && slug.back() != '_') {
            slug.push_back('_');
        }
        if (slug.size() >= 24) break;
    }
    while (!slug.empty() && slug.back() == '_') slug.pop_back();
    if (slug.empty()) slug = "world";
    // Avoid Windows reserved device names
    static constexpr std::string_view reserved[] = {
        "con","prn","aux","nul","com1","com2","com3","com4","com5","com6","com7","com8","com9",
        "lpt1","lpt2","lpt3","lpt4","lpt5","lpt6","lpt7","lpt8","lpt9"
    };
    for (auto r : reserved) {
        if (slug == r) { slug = "world_" + slug; break; }
    }
    return slug;
}

TerrainVersion read_world_generator(const std::filesystem::path& dir, bool has_vgc) {
    std::ifstream in(dir / "generator.txt");
    std::string version;
    if (in >> version) {
        const auto plus = version.find('+');
        if (plus != std::string::npos) version.resize(plus);
        if (const auto tv = parse_terrain_version_tag(version)) return *tv;
    }
    return has_vgc ? TerrainVersion::legacy : TerrainVersion::realistic;
}

std::optional<std::uint64_t> read_seed_file(const std::filesystem::path& dir) {
    std::ifstream in(dir / "seed.txt");
    std::uint64_t val = 0;
    if (in >> val) return val;
    return std::nullopt;
}

bool read_world_cfg(const std::filesystem::path& dir,
                    std::string& out_name,
                    std::uint64_t& out_created,
                    std::uint64_t& out_played,
                    std::uint64_t* out_seed = nullptr,
                    WorldGameMode* out_mode = nullptr) {
    std::ifstream in(dir / "world.cfg");
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream row(line);
        std::string key, val;
        if (!(row >> key >> val)) continue;
        if (key == "name_hex") {
            std::string decoded;
            if (social_unhex(val, decoded, 128) && !decoded.empty()) out_name = std::move(decoded);
        } else if (key == "created_utc") {
            try { out_created = std::stoull(val); } catch (...) {}
        } else if (key == "last_played_utc") {
            try { out_played = std::stoull(val); } catch (...) {}
        } else if (key == "seed" && out_seed) {
            try { *out_seed = std::stoull(val); } catch (...) {}
        } else if (key == "game_mode" && out_mode) {
            *out_mode = (val == "survival_alpha" || val == "1") ? WorldGameMode::survival_alpha : WorldGameMode::creative;
        }
    }
    return true;
}

bool write_world_cfg(const std::filesystem::path& dir,
                     std::string_view name,
                     std::uint64_t created_utc,
                     std::uint64_t played_utc,
                     std::uint64_t seed,
                     WorldGameMode mode) {
    std::ofstream out(dir / "world.cfg", std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << "name_hex " << social_hex(name) << "\n"
        << "created_utc " << created_utc << "\n"
        << "last_played_utc " << played_utc << "\n"
        << "game_mode " << (mode == WorldGameMode::survival_alpha ? "survival_alpha" : "creative") << "\n";
    if (seed != 0) {
        out << "seed " << seed << "\n";
    }
    out.flush();
    return bool(out);
}

WorldEntry inspect_world_dir(const std::filesystem::path& dir) {
    WorldEntry e;
    e.folder_id = dir.filename().string();
    e.display_name = e.folder_id;
    e.path = dir;

    std::error_code ec;
    std::size_t vgc_count = 0;
    for (const auto& item : std::filesystem::directory_iterator(dir, ec)) {
        if (item.is_regular_file(ec) && item.path().extension() == ".vgc") {
            ++vgc_count;
        }
    }
    e.modified_chunks = vgc_count;
    e.terrain_version = read_world_generator(dir, vgc_count > 0);
    e.preset = terrain_version_to_preset(e.terrain_version);
    std::uint64_t cfg_seed = 0;
    (void)read_world_cfg(dir, e.display_name, e.created_utc, e.last_played_utc, &cfg_seed, &e.game_mode);
    if (const auto sf = read_seed_file(dir)) {
        e.seed = *sf;
    } else {
        e.seed = cfg_seed;
    }
    if (e.last_played_utc == 0) {
        const auto ftime = std::filesystem::last_write_time(dir, ec);
        if (!ec) {
            e.last_played_utc = static_cast<std::uint64_t>(
                std::max<std::int64_t>(1, std::chrono::duration_cast<std::chrono::seconds>(ftime.time_since_epoch()).count()));
        }
    }
    return e;
}

} // namespace

WorldGameMode read_world_game_mode(const std::filesystem::path& world_dir) {
    std::string name;std::uint64_t created=0,played=0;WorldGameMode mode=WorldGameMode::creative;
    (void)read_world_cfg(world_dir,name,created,played,nullptr,&mode);
    return mode;
}

std::vector<WorldEntry> list_saved_worlds(const std::filesystem::path& worlds_root) {
    std::vector<WorldEntry> out;
    std::error_code ec;
    if (worlds_root.empty() || !std::filesystem::is_directory(worlds_root, ec)) return out;

    for (const auto& entry : std::filesystem::directory_iterator(worlds_root, ec)) {
        if (!entry.is_directory(ec) || entry.is_symlink(ec)) continue;
        const std::string fname = entry.path().filename().string();
        if (fname.empty() || fname.front() == '.' || !safe_folder_id(fname)) continue;
        // Include directory if it has generator.txt, world.cfg, .lock, or any .vgc chunk
        const bool is_world =
            std::filesystem::exists(entry.path() / "generator.txt", ec) ||
            std::filesystem::exists(entry.path() / "world.cfg", ec) ||
            std::filesystem::exists(entry.path() / ".lock", ec);
        bool has_vgc = false;
        if (!is_world) {
            for (const auto& sub : std::filesystem::directory_iterator(entry.path(), ec)) {
                if (sub.path().extension() == ".vgc") { has_vgc = true; break; }
            }
        }
        if (is_world || has_vgc) {
            out.push_back(inspect_world_dir(entry.path()));
        }
    }

    std::sort(out.begin(), out.end(), [](const WorldEntry& a, const WorldEntry& b) {
        if (a.last_played_utc != b.last_played_utc) return a.last_played_utc > b.last_played_utc;
        if (a.created_utc != b.created_utc) return a.created_utc > b.created_utc;
        return a.folder_id < b.folder_id;
    });
    return out;
}

std::optional<WorldEntry> create_new_world(const std::filesystem::path& worlds_root,
                                           std::string_view display_name,
                                           WorldGeneratorPreset preset,
                                           std::string& error,
                                           std::string_view seed_input,
                                           WorldGameMode game_mode) {
    if (is_generator_preset_locked(preset)) {
        error = "Custom generator is locked";
        return std::nullopt;
    }
    if (worlds_root.empty()) { error = "Empty worlds root"; return std::nullopt; }
    std::error_code ec;
    std::filesystem::create_directories(worlds_root, ec);
    if (ec) { error = ec.message(); return std::nullopt; }

    std::string clean_name(display_name);
    while (!clean_name.empty() && clean_name.front() == ' ') clean_name.erase(clean_name.begin());
    while (!clean_name.empty() && clean_name.back() == ' ') clean_name.pop_back();
    if (clean_name.size() > 64) clean_name.resize(64);
    if (clean_name.empty()) clean_name = "WORLD";

    const std::string base_slug = make_folder_slug(clean_name);
    std::string folder_id = base_slug;
    for (std::uint64_t suffix = 2; std::filesystem::exists(worlds_root / folder_id, ec); ++suffix) {
        folder_id = base_slug + "_" + std::to_string(suffix);
    }

    const auto dir = worlds_root / folder_id;
    std::filesystem::create_directories(dir, ec);
    if (ec) { error = ec.message(); return std::nullopt; }

    const TerrainVersion tv = preset_to_terrain_version(preset);
    const std::uint64_t world_seed = parse_world_seed_input(seed_input);
    {
        std::ofstream gen(dir / "generator.txt", std::ios::binary | std::ios::trunc);
        gen << terrain_version_tag(tv) << "\n";
        gen.flush();
        if (!gen) { error = "Cannot write generator.txt"; return std::nullopt; }
    }
    {
        std::ofstream sf(dir / "seed.txt", std::ios::binary | std::ios::trunc);
        sf << world_seed << "\n";
        sf.flush();
        if (!sf) { error = "Cannot write seed.txt"; return std::nullopt; }
    }

    const auto ts = now_unix_seconds();
    if (!write_world_cfg(dir, clean_name, ts, ts, world_seed, game_mode)) {
        error = "Cannot write world.cfg";
        return std::nullopt;
    }

    return inspect_world_dir(dir);
}

void touch_world_last_played(const std::filesystem::path& world_dir,
                             std::string_view fallback_display_name) {
    std::error_code ec;
    if (world_dir.empty() || !std::filesystem::is_directory(world_dir, ec)) return;
    std::string name = fallback_display_name.empty() ? world_dir.filename().string() : std::string(fallback_display_name);
    std::uint64_t created = 0, played = 0, seed = 0;
    WorldGameMode mode = WorldGameMode::creative;
    (void)read_world_cfg(world_dir, name, created, played, &seed, &mode);
    if (const auto sf = read_seed_file(world_dir)) seed = *sf;
    const auto ts = now_unix_seconds();
    if (created == 0) created = ts;
    (void)write_world_cfg(world_dir, name, created, ts, seed, mode);
}

bool delete_saved_world(const std::filesystem::path& worlds_root,
                        std::string_view folder_id,
                        std::string& error) {
    if (!safe_folder_id(folder_id)) { error = "Invalid world id"; return false; }
    std::error_code ec;
    const auto target = worlds_root / std::string(folder_id);
    if (!std::filesystem::is_directory(target, ec) || std::filesystem::is_symlink(target, ec)) {
        error = "World directory not found";
        return false;
    }
    const auto canon_root = std::filesystem::weakly_canonical(worlds_root, ec);
    const auto canon_target = std::filesystem::weakly_canonical(target, ec);
    if (ec || canon_target.parent_path() != canon_root) {
        error = "Refusing to delete outside worlds root";
        return false;
    }
    std::filesystem::remove_all(target, ec);
    if (ec) { error = ec.message(); return false; }
    return true;
}

} // namespace voxgie
