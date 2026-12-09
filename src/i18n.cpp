#include "voxgie/i18n.hpp"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <utility>

namespace voxgie {
namespace {

struct BuiltinPair {
    const char* key;
    const char* val;
};

struct BuiltinLang {
    const char* code;
    std::initializer_list<BuiltinPair> entries;
};

const BuiltinLang& english_builtin() {
    static const BuiltinLang all[] = {
#include "lang_fallbacks.inc"
    };
    return all[0];
}

const BuiltinLang* find_builtin(std::string_view code) noexcept {
    static const BuiltinLang all[] = {
#include "lang_fallbacks.inc"
    };
    for (const auto& item : all) {
        if (code == item.code) return &item;
    }
    return nullptr;
}

std::string_view trim_sv(std::string_view sv) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
    return sv;
}

} // namespace

bool valid_language_code(std::string_view code) noexcept {
    if (code.empty() || code.size() > 24) return false;
    for (unsigned char c : code) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

Localization::Localization() {
    load("en");
}

void Localization::load_builtin_into(std::string_view code, StringMap& target) {
    if (const auto* b = find_builtin(code)) {
        for (const auto& kv : b->entries) {
            target[kv.key] = kv.val;
        }
    }
}

bool Localization::load_file_into(const std::filesystem::path& file, StringMap& target) {
    std::error_code ec;
    if (file.empty() || !std::filesystem::is_regular_file(file, ec)) return false;
    std::ifstream in(file);
    if (!in) return false;
    std::string line;
    // Strip UTF-8 BOM if a user saved the .lang file in Windows Notepad
    bool first = true;
    while (std::getline(in, line)) {
        if (first) {
            first = false;
            if (line.size() >= 3 &&
                static_cast<unsigned char>(line[0]) == 0xEF &&
                static_cast<unsigned char>(line[1]) == 0xBB &&
                static_cast<unsigned char>(line[2]) == 0xBF) {
                line.erase(0, 3);
            }
        }
        const auto sv = trim_sv(line);
        if (sv.empty() || sv.front() == '#') continue;
        const auto eq = sv.find('=');
        if (eq == std::string_view::npos) continue;
        const auto k = trim_sv(sv.substr(0, eq));
        const auto v = trim_sv(sv.substr(eq + 1));
        if (k.empty()) continue;
        std::string unescaped;
        unescaped.reserve(v.size());
        for (std::size_t i = 0; i < v.size(); ++i) {
            if (v[i] == '\\' && i + 1 < v.size() && v[i + 1] == 'n') {
                unescaped.push_back('\n');
                ++i;
            } else {
                unescaped.push_back(v[i]);
            }
        }
        target[std::string(k)] = std::move(unescaped);
    }
    return true;
}

void Localization::load(std::string_view lang_code,
                        const std::filesystem::path& assets_dir,
                        const std::filesystem::path& pack_dir) {
    const std::string code = valid_language_code(lang_code) ? std::string(lang_code) : std::string("en");
    current_code_ = code;

    english_.clear();
    for (const auto& kv : english_builtin().entries) {
        english_[kv.key] = kv.val;
    }
    if (!assets_dir.empty()) (void)load_file_into(assets_dir / "lang" / "en.lang", english_);
    if (!pack_dir.empty()) (void)load_file_into(pack_dir / "lang" / "en.lang", english_);

    active_ = english_;
    if (code != "en") {
        load_builtin_into(code, active_);
        if (!assets_dir.empty()) (void)load_file_into(assets_dir / "lang" / (code + ".lang"), active_);
        if (!pack_dir.empty()) (void)load_file_into(pack_dir / "lang" / (code + ".lang"), active_);
    }
}

const std::string& Localization::language_name() const noexcept {
    static const std::string fallback = "ENGLISH";
    auto it = active_.find("lang.name");
    return it != active_.end() ? it->second : fallback;
}

std::string_view Localization::get(std::string_view key) const noexcept {
    const std::string k(key);
    if (auto it = active_.find(k); it != active_.end()) return it->second;
    if (auto it = english_.find(k); it != english_.end()) return it->second;
    return key;
}

std::vector<LanguageInfo> Localization::available_languages(
    const std::filesystem::path& assets_dir,
    const std::filesystem::path& pack_dir) const {
    std::vector<LanguageInfo> out;
    auto add_code = [&](const std::string& code) {
        if (!valid_language_code(code)) return;
        if (std::any_of(out.begin(), out.end(), [&](const LanguageInfo& i) { return i.code == code; })) return;
        StringMap temp;
        load_builtin_into(code, temp);
        if (!assets_dir.empty()) (void)load_file_into(assets_dir / "lang" / (code + ".lang"), temp);
        if (!pack_dir.empty()) (void)load_file_into(pack_dir / "lang" / (code + ".lang"), temp);
        auto it = temp.find("lang.name");
        std::string disp = (it != temp.end() && !it->second.empty()) ? it->second : code;
        out.push_back({code, std::move(disp)});
    };
    for (auto c : builtin_language_codes) add_code(std::string(c));

    auto scan_dir = [&](const std::filesystem::path& dir) {
        std::error_code ec;
        if (dir.empty() || !std::filesystem::is_directory(dir, ec)) return;
        std::vector<std::string> extra;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file(ec) || entry.path().extension() != ".lang") continue;
            extra.push_back(entry.path().stem().string());
        }
        std::sort(extra.begin(), extra.end());
        for (const auto& c : extra) add_code(c);
    };
    if (!assets_dir.empty()) scan_dir(assets_dir / "lang");
    if (!pack_dir.empty()) scan_dir(pack_dir / "lang");
    return out;
}

std::string Localization::block_name(Voxel v) const {
    if (v >= 1 && v <= runtime_max_material()) {
        const std::string key = "block." + std::to_string(unsigned(v));
        const std::string res = str(key);
        if (res != key) return res;
        return "BLOCK #" + std::to_string(unsigned(v));
    }
    return "BLOCK";
}

std::string Localization::biome_name(int terrain_version, Vec3 pos, std::uint64_t world_seed) const {
    if (terrain_version <= 0) return str("biome.unknown");
    const auto tv = static_cast<TerrainVersion>(terrain_version);
    const Biome b = biome_at_3d(tv, world_seed, pos);
    if (is_atmospheric_biome(b)) {
        return (b == Biome::stratosphere) ? str("biome.stratosphere") : str("biome.cloud_troposphere");
    }
    if (tv == TerrainVersion::flat) return str("biome.flat");
    if (tv == TerrainVersion::islands && b == Biome::temperate) return str("biome.islands");
    if (tv != TerrainVersion::biomes && tv != TerrainVersion::realistic && tv != TerrainVersion::islands) return str("biome.legacy");
    switch (b) {
        case Biome::temperate: return str("biome.temperate");
        case Biome::forest: return str("biome.forest");
        case Biome::taiga: return str("biome.taiga");
        case Biome::tundra: return str("biome.tundra");
        case Biome::desert: return str("biome.desert");
        case Biome::steppe: return str("biome.steppe");
        case Biome::birch_grove: return str("biome.birch_grove");
        case Biome::wetland: return str("biome.wetland");
        case Biome::alpine: return str("biome.alpine");
        case Biome::glacier: return str("biome.glacier");
        case Biome::badlands: return str("biome.badlands");
        case Biome::karst: return str("biome.karst");
        case Biome::limestone_caverns: return str("biome.limestone_caverns");
        case Biome::lush_caverns: return str("biome.lush_caverns");
        case Biome::ice_caverns: return str("biome.ice_caverns");
        case Biome::basalt_depths: return str("biome.basalt_depths");
        case Biome::savanna: return str("biome.savanna");
        case Biome::tropical_rainforest: return str("biome.tropical_rainforest");
        case Biome::redwood_forest: return str("biome.redwood_forest");
        case Biome::cherry_blossom_grove: return str("biome.cherry_blossom_grove");
        case Biome::larch_taiga: return str("biome.larch_taiga");
        case Biome::willow_fen: return str("biome.willow_fen");
        case Biome::volcanic_wastes: return str("biome.volcanic_wastes");
        case Biome::red_desert: return str("biome.red_desert");
        case Biome::shrubland: return str("biome.shrubland");
        case Biome::autumn_woodland: return str("biome.autumn_woodland");
        case Biome::oasis: return str("biome.oasis");
        case Biome::dead_forest: return str("biome.dead_forest");
        case Biome::dripstone_caverns: return str("biome.dripstone_caverns");
        case Biome::flooded_aquifers: return str("biome.flooded_aquifers");
        case Biome::obsidian_abyss: return str("biome.obsidian_abyss");
        case Biome::cloud_troposphere: return str("biome.cloud_troposphere");
        case Biome::stratosphere: return str("biome.stratosphere");
    }
    return str("biome.unknown");
}

std::string Localization::time_period_name(int hh) const {
    if (hh >= 21 || hh < 5) return str("debug.time_night");
    if (hh < 8) return str("debug.time_dawn");
    if (hh < 17) return str("debug.time_day");
    return str("debug.time_sunset");
}

} // namespace voxgie
