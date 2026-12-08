VoxGie Resource Packs & Community Overrides
===========================================

Place custom resource pack folders inside this `resourcepacks/` directory:

  resourcepacks/
    my_pack/
      pack.cfg               (optional: name = My Pack, description = ...)
      materials/
        grass.png            (64x64 8-bit RGB or RGBA PNG block textures)
        stone.png
        ...
      sounds/
        materials/
          turf_walk_1.wav    (override footsteps, dig, break, place — see assets/sounds/README.txt)
          stone_break.wav    (a single .wav or numbered _1.wav .. _8.wav replaces the default set)
          ...
        effects/
          ui_click.wav
          water_enter_heavy.wav
          ambience_bird_call_1.wav
          ...
        ambience/
          forest_leaves.wav  (seamless stereo ambience loops)
          brook_water.wav
          ...
      music/
        pre_alpha_overture.wav  (override any of the 12 tracks from `assets/music/` — see `assets/music/README.md`;
        wooden_hearth.wav        accepts either `<slug>.wav` or numbered `<NN>_<slug>.wav`, e.g. `04_birch_breeze.wav`)
        morning_meadows.wav
        birch_breeze.wav
        ripples_on_water.wav
        amber_sandstone.wav
        starlight_valley.wav
        lunar_lanterns.wav
        crystal_caverns.wav
        ancient_depths.wav
        snowfall_peaks.wav
        aurora_glacier.wav
      lang/
        ru.lang              (UTF-8 key = value localization overrides)
        en.lang
        ...
      fonts/
        cjk_12px.vfont       (optional VGF1 12x12 Unicode pixel font override)

Select an installed resource pack in Settings / Language menu inside VoxGie,
or set `resource_pack my_pack` in `settings.cfg`.
