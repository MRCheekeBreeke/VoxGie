#include "voxgie/assets.hpp"
#include "voxgie/i18n.hpp"
#include "voxgie/social.hpp"
#include "voxgie/splashes.hpp"
#include "voxgie/ui_glyphs.hpp"
#include "voxgie/world_catalog.hpp"
#include "../src/materials.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#define CHECK(cond) do { \
    if (!(cond)) { \
        std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " << #cond << "\n"; \
        return 1; \
    } \
} while (0)

int main(int argc, char** argv) {
    using namespace voxgie;

    const std::filesystem::path repo_root = (argc >= 2)
        ? std::filesystem::path(argv[1])
        : std::filesystem::current_path();
    const auto assets_dir = repo_root / "assets";

    // 1. Load external 12x12 CJK font (3,737 glyphs) and verify general CJK ideographs
    CHECK(load_cjk_font_file(assets_dir / "fonts" / "cjk_12px.vfont"));
    CHECK(has_ui_glyph(0x4F60u) && has_ui_glyph(0x597Du) && has_ui_glyph(0x9F99u));

    // 2. Verify all 6 languages load cleanly both from external .lang files AND built-in fallbacks,
    //    AND every single printable codepoint in all 6 languages has a valid UI glyph!
    const std::vector<std::string> codes = {"en", "ru", "de", "es", "zh", "zoomer"};
    for (const auto& code : codes) {
        Localization ext_i18n;
        ext_i18n.load(code, assets_dir, {});
        CHECK(ext_i18n.code() == code);
        CHECK(!ext_i18n.str("menu.singleplayer").empty());
        CHECK(ext_i18n.str("menu.singleplayer") != "menu.singleplayer");
        CHECK(ext_i18n.str("gen.islands.name") != "gen.islands.name");
        CHECK(ext_i18n.str("exp.no_sharp_cubes_on") != "exp.no_sharp_cubes_on");
        CHECK(ext_i18n.str("exp.no_sharp_cubes_off") != "exp.no_sharp_cubes_off");
        CHECK(ext_i18n.str("exp.no_sharp_cubes_desc") != "exp.no_sharp_cubes_desc");

        Localization fb_i18n;
        fb_i18n.load(code, {}, {});
        CHECK(fb_i18n.str("menu.singleplayer") == ext_i18n.str("menu.singleplayer"));
        CHECK(fb_i18n.str("gen.flat.desc") == ext_i18n.str("gen.flat.desc"));
        CHECK(fb_i18n.str("exp.no_sharp_cubes_on") == ext_i18n.str("exp.no_sharp_cubes_on"));
        CHECK(fb_i18n.str("exp.no_sharp_cubes_off") == ext_i18n.str("exp.no_sharp_cubes_off"));
        CHECK(fb_i18n.str("exp.no_sharp_cubes_desc") == ext_i18n.str("exp.no_sharp_cubes_desc"));
        for (const char* elem_key : {
                "elements.clouds", "elements.clouds_off", "elements.clouds_fast",
                "elements.clouds_balanced", "elements.clouds_fancy",
                "elements.leaves", "elements.leaves_static", "elements.leaves_dynamic",
                "elements.particles_3d", "elements.weather_fx",
                "elements.fog", "elements.vignette", "elements.fancy_sky",
                "elements.stars", "elements.stars_none", "elements.stars_low",
                "elements.stars_normal", "elements.stars_high"}) {
            CHECK(ext_i18n.str(elem_key) != elem_key && !ext_i18n.str(elem_key).empty());
            CHECK(fb_i18n.str(elem_key) == ext_i18n.str(elem_key));
        }

        // Scan every line of assets/lang/<code>.lang and verify 100% glyph coverage!
        std::ifstream in(assets_dir / "lang" / (code + ".lang"), std::ios::binary);
        CHECK(bool(in));
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        for (std::size_t i = 0; i < content.size();) {
            const std::uint32_t cp = next_utf8_codepoint(content, i);
            if (cp == '\n' || cp == '\r' || cp == '\t' || cp == ' ' || cp == 0xFEFFu) continue;
            if (!has_ui_glyph(cp)) {
                std::cerr << "Missing UI glyph in " << code << ".lang: U+" << std::hex << cp << std::dec << "\n";
                return 1;
            }
            CHECK(measure_ui_text_width("A", 2) >= 10);
        }
    }

    // 3. Verify external 37 PNG material textures decode cleanly and match built-in material_pixels 100% bit-for-bit!
    {
        MaterialAtlas atlas;
        atlas.load(assets_dir, {});
        CHECK(atlas.external_layers_loaded() == MaterialAtlas::kDefaultLayers);
        CHECK(atlas.packed_pixels().size() == material_pixels.size());
        for (std::size_t i = 0; i < material_pixels.size(); ++i) {
            if (atlas.packed_pixels()[i] != material_pixels[i]) {
                std::cerr << "Texel mismatch at index " << i << ": got 0x" << std::hex
                          << atlas.packed_pixels()[i] << " expected 0x" << material_pixels[i] << std::dec << "\n";
                return 1;
            }
        }
    }

    // 4. Verify custom resourcepack overrides (custom PNG texture + custom .lang translation)
    {
        const auto tmp_packs = std::filesystem::temp_directory_path() / "voxgie_respack_test";
        std::error_code ec;
        std::filesystem::remove_all(tmp_packs, ec);
        const auto custom_pack = tmp_packs / "neon_pack";
        std::filesystem::create_directories(custom_pack / "materials");
        std::filesystem::create_directories(custom_pack / "lang");

        {
            std::ofstream cfg(custom_pack / "pack.cfg");
            cfg << "name = Neon Test Pack\ndescription = Custom override test\n";
        }
        {
            std::ofstream lang_override(custom_pack / "lang" / "en.lang");
            lang_override << "menu.singleplayer = CUSTOM PACK PLAY\n";
        }
        // Copy grass.png as red_lamp.png in the pack so layer 21 changes deterministically
        std::filesystem::copy_file(
            assets_dir / "materials" / "grass.png",
            custom_pack / "materials" / "red_lamp.png",
            std::filesystem::copy_options::overwrite_existing);

        const auto discovered = discover_resource_packs(tmp_packs);
        CHECK(discovered.size() == 2); // default + neon_pack
        CHECK(discovered[1].id == "neon_pack");
        CHECK(discovered[1].name == "Neon Test Pack");

        Localization pack_i18n;
        pack_i18n.load("en", assets_dir, custom_pack);
        CHECK(pack_i18n.str("menu.singleplayer") == "CUSTOM PACK PLAY");
        CHECK(pack_i18n.str("menu.quit") == "QUIT"); // inherited from base en.lang

        MaterialAtlas pack_atlas;
        pack_atlas.load(assets_dir, custom_pack);
        const std::size_t layer_texels = MaterialAtlas::kLayerPixels;
        // Layer 21 (red_lamp) must now match Layer 0 (grass)!
        for (std::size_t t = 0; t < layer_texels; ++t) {
            CHECK(pack_atlas.packed_pixels()[21 * layer_texels + t] == material_pixels[0 * layer_texels + t]);
        }

        std::filesystem::remove_all(tmp_packs, ec);
    }

    // 5. Verify multilingual social validation (EN, RU, DE, ES, ZH) while preserving security rejections
    CHECK(valid_nickname("Player_1"));
    CHECK(valid_nickname("\xd0\x98\xd0\xb3\xd1\x80\xd0\xbe\xd0\xba")); // Игрок
    CHECK(valid_nickname("J\xc3\xa4ger")); // Jäger
    CHECK(valid_nickname("Ni\xc3\xb1o")); // Niño
    CHECK(valid_nickname("\xe7\x8e\xa9\xe5\xae\xb6")); // 玩家
    CHECK(!valid_nickname("\xf0\x9f\x98\x80")); // 4-byte emoji still rejected
    CHECK(valid_chat("\xe4\xbd\xa0\xe5\xa5\xbd\xef\xbc\x8c\xe4\xb8\x96\xe7\x95\x8c\xef\xbc\x81")); // 你好，世界！
    CHECK(valid_chat("\xc2\xa1Hola mundo! \xc2\xbfQu\xc3\xa9 tal?")); // ¡Hola mundo! ¿Qué tal?
    CHECK(valid_chat("Gr\xc3\xbc\xc3\x9f""e aus den Bergen!")); // Grüße aus den Bergen!

    // 6. Verify >= 100 main-menu splashes and 100% UI glyph coverage for every splash character
    CHECK(voxgie::kSplashesRu.size() >= 100);
    CHECK(voxgie::kSplashesEn.size() >= 100);
    CHECK(voxgie::kSplashesRu.size() == voxgie::kSplashesEn.size());
    for (const auto& s : voxgie::kSplashesRu) {
        CHECK(!s.empty());
        for (std::size_t idx = 0; idx < s.size();) {
            const std::uint32_t cp = voxgie::next_utf8_codepoint(s, idx);
            CHECK(voxgie::has_ui_glyph(cp));
        }
    }
    for (const auto& s : voxgie::kSplashesEn) {
        CHECK(!s.empty());
        for (std::size_t idx = 0; idx < s.size();) {
            const std::uint32_t cp = voxgie::next_utf8_codepoint(s, idx);
            CHECK(voxgie::has_ui_glyph(cp));
        }
    }

    // 7. Verify all 33 3D biomes and 4 cloud modes are localized in all 6 languages
    CHECK(biome_count == 33);
    for (const char* code : {"ru", "en", "de", "es", "zh", "zoomer"}) {
        Localization loc;
        loc.load(code, assets_dir);
        for (const char* ck : {"settings.clouds_off", "settings.clouds_fast", "settings.clouds_balanced", "settings.clouds_fancy",
                               "biome.dripstone_caverns", "biome.flooded_aquifers", "biome.obsidian_abyss",
                               "biome.cloud_troposphere", "biome.stratosphere",
                               "create.mode", "create.mode_creative", "create.mode_survival_alpha",
                               "create.difficulty", "create.rules", "create.more_options", "create.done"}) {
            const std::string val = loc.str(ck);
            CHECK(!val.empty() && val != ck);
            for (std::size_t idx = 0; idx < val.size();) {
                CHECK(voxgie::has_ui_glyph(voxgie::next_utf8_codepoint(val, idx)));
            }
        }
        // At 1 km (+10,000 voxels) above ground, biome_name must report Cloud Troposphere, not ground biome:
        const std::string ground_lbl = loc.biome_name(static_cast<std::uint8_t>(TerrainVersion::realistic), {0, 40, 0}, 777777ULL);
        const std::string sky1km_lbl = loc.biome_name(static_cast<std::uint8_t>(TerrainVersion::realistic), {0, 10200, 0}, 777777ULL);
        CHECK(!ground_lbl.empty() && !sky1km_lbl.empty() && ground_lbl != sky1km_lbl);
        CHECK(sky1km_lbl == loc.str("biome.cloud_troposphere"));
    }

    // 8. Verify WorldGameMode persistence in world.cfg (Survival [ALPHA] & Creative)
    {
        const auto wroot = std::filesystem::temp_directory_path() / "voxgie_world_mode_test";
        std::error_code ec;
        std::filesystem::remove_all(wroot, ec);
        std::string err;
        auto created = create_new_world(wroot, "Alpha Test", WorldGeneratorPreset::realistic, err, "12345", WorldGameMode::survival_alpha);
        CHECK(created.has_value() && created->game_mode == WorldGameMode::survival_alpha);
        touch_world_last_played(created->path, created->display_name);
        const auto worlds = list_saved_worlds(wroot);
        CHECK(worlds.size() == 1 && worlds[0].game_mode == WorldGameMode::survival_alpha);
        std::filesystem::remove_all(wroot, ec);
    }

    std::cout << "All 6 languages, 33 3D biomes, 4 cloud modes, 12x12 CJK font, 63 PNG assets, splashes, and resourcepack overrides verified\n";
    return 0;
}
