# VoxGie — Volume 0: Pre-Alpha *(Sketches Before the Horizon)*

Official debut Pre-Alpha Original Soundtrack (`assets/music/`) for **VoxGie**.

All 12 compositions are stored directly as standard stereo `.wav` files in `assets/music/` and streamed in small 2048-frame windows at runtime (zero multi-megabyte RAM spikes, automatic 4-point Hermite resampling to 48 kHz). If a `.wav` file is ever removed, `AudioEngine` seamlessly falls back to its built-in real-time 10-instrument chamber score synthesizer.

---

## Tracklist & Contextual Situations (27.2 min total)

| # | File in `assets/music/` | Resource-Pack Slug | Title | Key & Meter | Lead Chamber Instruments | In-Game Contexts |
|---:|---|---|---|---|---|---|
| 01 | `01_pre_alpha_overture.wav` | `pre_alpha_overture` | **Zero Point (Pre-Alpha Overture)** | Bb Lydian · 4/4 | Vintage Suitcase Rhodes, Fingerstyle Guitar, Felt Piano, Solo Cello, Alto Flute | Main Menu, Dawn, Canyons, High Peaks, Night |
| 02 | `02_wooden_hearth.wav` | `wooden_hearth` | **Warmth of Timber & Rain** | Db Major · 3/4 | Intimate Felt Piano, Warm String Pad, Celesta, Harp Harmonics | Main Menu, Rainy/Humid Days, Cabin & Shores |
| 03 | `03_morning_meadows.wav` | `morning_meadows` | **Morning Dew on Silent Hills** | F Lydian · 4/4 | Felt Piano, Warm Analog/Cello Pad, Harp Harmonics, Celesta | Main Menu, Sunlit Meadows, Rolling Hills, Woodlands |
| 04 | `04_birch_breeze.wav` | `birch_breeze` | **Sunbeams Through Birch Leaves** | A Major · 4/4 | Fingerstyle Acoustic Guitar, Wooden Flute, Rosewood Marimba, Felt Piano, Cello | Birch & Oak Woodlands, Sunny Valleys, Shores |
| 05 | `05_ripples_on_water.wav` | `ripples_on_water` | **Ripples on Still Water** | Eb Major · 6/4 | Motor-Tremolo Vibraphone, Vintage Rhodes, Solo Cello, Felt Piano, Harp | Rivers, Lakes, Coastlines & Peaceful Day |
| 06 | `06_amber_sandstone.wav` | `amber_sandstone` | **Amber Wind Over Sandstone** | D Mixolydian · 4/4 | Rosewood Marimba, Open-D Acoustic Guitar, Wooden Alto Flute, Solo Cello | Warm Sand Dunes, Sandstone Canyons & Mesas |
| 07 | `07_starlight_valley.wav` | `starlight_valley` | **Drifting Beneath Quiet Stars** | E Major / C#m9 · 4/4 | Felt Piano, Deep Warm Pad, Starlight Celesta, Harp Harmonics | Twilight & Starlit Night (Variation I) |
| 08 | `08_lunar_lanterns.wav` | `lunar_lanterns` | **Lanterns on Sleeping Water** | Ab Major / Fm9 · 3/4 | Tremolo Vibraphone, Felt Piano, Singing Cello, Starlight Celesta | Moonlit Night & Quiet Waters (Variation II) |
| 09 | `09_crystal_caverns.wav` | `crystal_caverns` | **Echoes in Deep Stone** | A Dorian · 6/8 | Harp Harmonics, Crystalline Celesta, Felt Piano, Subterranean Pad | Underground Stone & Crystal Caverns (Variation I) |
| 10 | `10_ancient_depths.wav` | `ancient_depths` | **Glowworms in Basalt Vaults** | C Dorian · 4/4 | Singing Solo Cello, Rosewood Marimba, Vintage Rhodes, Felt Piano | Deep Basalt Vaults & Subterranean Lakes (Variation II) |
| 11 | `11_snowfall_peaks.wav` | `snowfall_peaks` | **Where Clouds Touch the Pines** | G Major / Em · 4/4 | Felt Piano, Harp Harmonics, Frost Celesta, Warm String Pad | High Snowy Ridges & Pine Summits (Variation I) |
| 12 | `12_aurora_glacier.wav` | `aurora_glacier` | **Aurora Over Frozen Pines** | D Major / Bm · 6/8 | Harp, Tremolo Vibraphone, Boreal Wooden Flute, Solo Cello, Felt Piano | Glaciers, Taiga Frost & Polar Skies (Variation II) |

---

## Replacing Music in Resource Packs

Any resource pack in `resourcepacks/<pack_name>/music/` (or `resourcepacks/<pack_name>/sounds/music/`) can override individual tracks or the entire album!

Both naming styles are supported automatically:
- Clean slug: `resourcepacks/my_pack/music/birch_breeze.wav`
- Album-numbered filename: `resourcepacks/my_pack/music/04_birch_breeze.wav`

Supported `.wav` formats:
- **8 / 16 / 24 / 32-bit PCM** or **32-bit IEEE Float**
- **Stereo** (recommended) or **Mono**
- **Any sample rate** (`8 kHz .. 192 kHz` — streamed in chunks and smoothly resampled to 48 kHz in real time)
