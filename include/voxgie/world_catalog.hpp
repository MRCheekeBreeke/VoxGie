#pragma once
#include "voxgie/generators.hpp"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace voxgie {

enum class WorldGameMode : std::uint8_t {
    creative = 0,
    survival_alpha = 1,
};

struct WorldEntry {
    std::string folder_id;          // directory name inside worlds_root
    std::string display_name;       // UTF-8 user-visible title
    std::filesystem::path path;     // worlds_root / folder_id
    TerrainVersion terrain_version = TerrainVersion::realistic;
    WorldGeneratorPreset preset = WorldGeneratorPreset::realistic;
    WorldGameMode game_mode = WorldGameMode::creative;
    std::uint64_t seed = 0;
    std::size_t modified_chunks = 0;
    std::uint64_t created_utc = 0;
    std::uint64_t last_played_utc = 0;
};

// Read the mode of a single world directory; legacy worlds default to creative.
WorldGameMode read_world_game_mode(const std::filesystem::path& world_dir);

// List all saved worlds inside worlds_root, sorted by most recently played/created first.
std::vector<WorldEntry> list_saved_worlds(const std::filesystem::path& worlds_root);

// Create a new world directory with pinned generator.txt, seed.txt, and world.cfg metadata.
// Empty seed_input generates a fresh random 64-bit world seed; locked presets (Custom) fail cleanly.
std::optional<WorldEntry> create_new_world(const std::filesystem::path& worlds_root,
                                           std::string_view display_name,
                                           WorldGeneratorPreset preset,
                                           std::string& error,
                                           std::string_view seed_input = {},
                                           WorldGameMode game_mode = WorldGameMode::creative);

// Update last_played_utc in world_dir/world.cfg (creates world.cfg if absent).
void touch_world_last_played(const std::filesystem::path& world_dir,
                             std::string_view fallback_display_name = {});

// Safely delete a world subdirectory inside worlds_root.
bool delete_saved_world(const std::filesystem::path& worlds_root,
                        std::string_view folder_id,
                        std::string& error);

} // namespace voxgie
