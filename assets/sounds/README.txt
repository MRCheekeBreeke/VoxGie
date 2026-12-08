VoxGie Default 48 kHz Sound Bank (`assets/sounds/`)
===================================================

VoxGie loads all world, UI, wildlife, and ambience sounds directly from `.wav`
files in this directory. Resource packs (`resourcepacks/<my_pack>/sounds/`) can
override any individual sound or an entire category simply by placing `.wav`
files with matching names!

Supported WAV formats:
  - 8 / 16 / 24 / 32-bit PCM or 32-bit IEEE float
  - Mono or Stereo (point-source 3D sounds are spatialized from Mono; ambience loops use Stereo)
  - Any sample rate (48,000 Hz native; other sample rates are resampled automatically via 4-point Hermite)

Directory layout:
  sounds/
    materials/
      <family>_<action>.wav          (optional single-file override)
      <family>_<action>_1.wav .. _8.wav

      Families (14):
        turf, soil, sand, gravel, stone, slate, mud,
        bark, wood, foliage, snow, ice, glass, water

      Actions (10):
        walk, sprint, sneak, jump, land_light, land_heavy,
        dig, break, place, debris

    effects/
      <effect>.wav                   (optional single-file override)
      <effect>_1.wav .. _8.wav

      Effects (37):
        water_enter_small, water_enter_medium, water_enter_heavy, water_exit,
        water_swim_surface, water_swim_underwater, water_submerge, water_emerge,
        water_flow_place,
        physics_tree_crack_fall, physics_rock_fracture, physics_ice_crack,
        physics_wood_impact, physics_rock_impact, physics_canopy_crush,
        physics_water_impact, physics_scrape_roll, physics_air_whoosh,
        physics_grain_slide,
        player_cloth_rustle, player_arm_swing, player_flight_toggle,
        ui_hover, ui_click, ui_back, ui_slider_tick, ui_hotbar_select,
        ui_catalog_open, ui_catalog_close, ui_pick_block, ui_brush_step,
        ui_chat_message, ui_world_enter,
        ambience_bird_call, ambience_woodpecker, ambience_cricket, ambience_cave_drip

    ambience/
      wind_valley.wav                (seamless stereo loop)
      wind_ridge.wav                 (seamless stereo loop)
      forest_leaves.wav              (seamless stereo loop)
      brook_water.wav                (seamless stereo loop)
      cave_air.wav                   (seamless stereo loop)
      underwater.wav                 (seamless stereo loop)

  music/                             (located at `assets/music/`, overrideable in `<pack>/music/` or `<pack>/sounds/music/`)
    Album: "VoxGie - Volume 0: Pre-Alpha (Sketches Before the Horizon)" (12 tracks)
      01_pre_alpha_overture.wav  or  pre_alpha_overture.wav  ("Zero Point (Pre-Alpha Overture)")
      02_wooden_hearth.wav       or  wooden_hearth.wav       ("Warmth of Timber & Rain")
      03_morning_meadows.wav     or  morning_meadows.wav     ("Morning Dew on Silent Hills")
      04_birch_breeze.wav        or  birch_breeze.wav        ("Sunbeams Through Birch Leaves")
      05_ripples_on_water.wav    or  ripples_on_water.wav    ("Ripples on Still Water")
      06_amber_sandstone.wav     or  amber_sandstone.wav     ("Amber Wind Over Sandstone")
      07_starlight_valley.wav    or  starlight_valley.wav    ("Drifting Beneath Quiet Stars")
      08_lunar_lanterns.wav      or  lunar_lanterns.wav      ("Lanterns on Sleeping Water")
      09_crystal_caverns.wav     or  crystal_caverns.wav     ("Echoes in Deep Stone")
      10_ancient_depths.wav      or  ancient_depths.wav      ("Glowworms in Basalt Vaults")
      11_snowfall_peaks.wav      or  snowfall_peaks.wav      ("Where Clouds Touch the Pines")
      12_aurora_glacier.wav      or  aurora_glacier.wav      ("Aurora Over Frozen Pines")
