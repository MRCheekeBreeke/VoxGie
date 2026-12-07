#pragma once
#include "voxgie/world.hpp"
#include <array>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace voxgie {

struct LanguageInfo {
    std::string code;         // e.g. "en", "ru", "de", "es", "zh", "zoomer"
    std::string display_name; // e.g. "ENGLISH", "РУССКИЙ", "DEUTSCH", "ESPAÑOL", "简体中文", "ЗУМЕРСКИЙ"
};

inline constexpr std::array<std::string_view, 6> builtin_language_codes = {
    "en", "ru", "de", "es", "zh", "zoomer"
};

bool valid_language_code(std::string_view code) noexcept;

class Localization {
public:
    Localization();

    // Load base language files from assets_dir/lang/<code>.lang and optional
    // resource-pack overrides from pack_dir/lang/<code>.lang. Falls back to
    // compiled-in tables for any missing file or key.
    void load(std::string_view lang_code,
              const std::filesystem::path& assets_dir = {},
              const std::filesystem::path& pack_dir = {});

    const std::string& code() const noexcept { return current_code_; }
    const std::string& language_name() const noexcept;

    // Look up a localized string by key; falls back to English, then to key itself.
    std::string_view get(std::string_view key) const noexcept;
    std::string str(std::string_view key) const { return std::string(get(key)); }

    // Available languages (built-in 6 + any extra *.lang files discovered in assets/pack).
    std::vector<LanguageInfo> available_languages(const std::filesystem::path& assets_dir = {},
                                                  const std::filesystem::path& pack_dir = {}) const;

    // Convenience helpers for localized game domain names:
    std::string block_name(Voxel v) const;
    std::string biome_name(int terrain_version, Vec3 pos, std::uint64_t world_seed = 0) const;
    std::string time_period_name(int hour_24) const;

private:
    using StringMap = std::unordered_map<std::string, std::string>;
    std::string current_code_ = "en";
    StringMap english_;
    StringMap active_;

    static void load_builtin_into(std::string_view code, StringMap& target);
    static bool load_file_into(const std::filesystem::path& file, StringMap& target);
};

} // namespace voxgie
