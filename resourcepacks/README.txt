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
      lang/
        ru.lang              (UTF-8 key = value localization overrides)
        en.lang
        ...
      fonts/
        cjk_12px.vfont       (optional VGF1 12x12 Unicode pixel font override)

Select an installed resource pack in Settings / Language menu inside VoxGie,
or set `resource_pack my_pack` in `settings.cfg`.
