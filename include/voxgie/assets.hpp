#pragma once
#include "voxgie/world.hpp"
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace voxgie {

struct RgbaImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels; // width * height * 4 (RGBA8)
};

// Self-contained 8-bit PNG decoder (supports RGB, RGBA, Grayscale, Gray+Alpha, and Palette PNGs).
bool load_png_rgba(const std::filesystem::path& path, RgbaImage& out) noexcept;

struct ResourcePackInfo {
    std::string id;          // folder name under resourcepacks/ (empty = default base assets)
    std::string name;        // human-readable name from pack.cfg (or folder name)
    std::string version;
    std::string description;
    std::filesystem::path root_dir;
};

struct AssetPaths {
    std::filesystem::path assets_dir;
    std::filesystem::path resourcepacks_dir;

    static AssetPaths discover(std::string_view argv0 = {});
    std::filesystem::path resolve_pack_dir(std::string_view pack_id) const;
};

std::vector<ResourcePackInfo> discover_resource_packs(const std::filesystem::path& resourcepacks_dir);

struct MaterialDescriptor {
    Voxel id = 0;               // Voxel ID (1..4095)
    std::uint16_t layer = 0;    // Texture atlas layer (0..4094)
    std::string slug;           // e.g. "grass"
    std::string texture_file;   // e.g. "grass.png"
};

class MaterialAtlas {
public:
    static constexpr std::size_t kLayerWidth = 64;
    static constexpr std::size_t kLayerHeight = 64;
    static constexpr std::size_t kLayerPixels = kLayerWidth * kLayerHeight;
    static constexpr std::size_t kLayerBytes = kLayerPixels * 4;
    static constexpr std::size_t kDefaultLayers = max_material;
    static constexpr std::size_t kMaxLayers = max_voxel_id_limit;

    MaterialAtlas();

    // Load material manifest + 64x64 PNG layers from assets_dir/materials and
    // optional pack_dir/materials, falling back per-layer to compiled-in pixels.
    // Automatically expands atlas layer capacity and runtime_max_material() when
    // materials.cfg registers voxel IDs beyond the built-in 63 materials!
    void load(const std::filesystem::path& assets_dir = {},
              const std::filesystem::path& pack_dir = {});

    std::size_t layer_count() const noexcept { return layers_; }
    Voxel max_registered_id() const noexcept { return max_id_; }
    std::size_t layer_for_material(Voxel mat) const noexcept;
    const std::uint32_t* layer_pixels(std::size_t layer) const noexcept;
    const std::vector<std::uint32_t>& packed_pixels() const noexcept { return pixels_; }
    const std::vector<MaterialDescriptor>& descriptors() const noexcept { return descriptors_; }
    std::size_t external_layers_loaded() const noexcept { return external_loaded_; }
    std::size_t pack_overrides_loaded() const noexcept { return pack_loaded_; }

private:
    std::size_t layers_ = kDefaultLayers;
    Voxel max_id_ = max_material;
    std::size_t external_loaded_ = 0;
    std::size_t pack_loaded_ = 0;
    std::vector<MaterialDescriptor> descriptors_;
    std::vector<std::uint16_t> id_to_layer_;
    std::vector<std::uint32_t> pixels_; // RGBA8 packed as R | (G<<8) | (B<<16) | (A<<24)

    void reset_to_builtin();
    void rebuild_lookup_and_storage();
    static std::vector<MaterialDescriptor> default_descriptors();
    static bool parse_materials_manifest(const std::filesystem::path& cfg_path,
                                         std::vector<MaterialDescriptor>& out);
};

} // namespace voxgie
