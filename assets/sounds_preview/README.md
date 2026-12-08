# VoxGie 48 kHz Physical-Foley 3D Audio & Original Ambient Soundtrack (`assets/sounds_preview/`)

Студийные стерео-записи, отрендеренные напрямую из `voxgie::AudioEngine` (409 `.wav` файлов физического звукового банка `assets/sounds/` + 5 полных авторских нотных композиций из `src/audio_music_scores.inc`).

---

## 1. Полный авторский саундтрек VoxGie (`assets/sounds_preview/music/`)
Пять законченных камерно-эмбиентных пьес (~12.5 минут музыки), написанных по нотам (с голосоведением обеих рук, запаздывающей педалью сустейна, `rubato` и концертным холлом ~4.6 с) и синтезируемых в реальном времени без нагрузки на диск и память:

1. **[music/01_morning_dew_on_silent_hills.wav](./music/01_morning_dew_on_silent_hills.wav)** (`02:25.4`) — **«Morning Dew on Silent Hills»** (`morning_meadows`, *F Lydian / F Major*, 4/4, ~64 BPM). Светлая утренняя тема для солнечных лугов и лесов: фетровый рояль *una corda*, лидийская высокая кварта `E♮` на `Bbmaj7(#11)`, тёплая минорная субдоминанта `Bbm6`, виолончельный аналоговый пэд, флажолеты арфы и утренняя роса челесты в коде.
2. **[music/02_warmth_of_timber_and_rain.wav](./music/02_warmth_of_timber_and_rain.wav)** (`02:31.1`) — **«Warmth of Timber & Rain»** (`wooden_hearth`, *Db Major*, вальс 3/4, ~74 BPM). Уютный колыбельный вальс в духе Сати для главного меню, полуденного строительства и берега озера.
3. **[music/03_drifting_beneath_quiet_stars.wav](./music/03_drifting_beneath_quiet_stars.wav)** (`02:29.7`) — **«Drifting Beneath Quiet Stars»** (`starlight_valley`, *E Major / C#m9*, 4/4, ~56 BPM). Ночной созерцательный ноктюрн для заката и звёздного неба с дышащими аккордами аналогового пэда и созвездиями челесты.
4. **[music/04_echoes_in_deep_stone.wav](./music/04_echoes_in_deep_stone.wav)** (`02:31.5`) — **«Echoes in Deep Stone»** (`crystal_caverns`, *A Dorian / F#m*, 6/8, ~54 BPM). Таинственная подземная пьеса для карстовых пещер и глубоких гротов с переборами челесты и арфы, дорийской секстой `F#` и пикардийским просветлением `Aadd9` в финале.
5. **[music/05_where_clouds_touch_the_pines.wav](./music/05_where_clouds_touch_the_pines.wav)** (`02:24.7`) — **«Where Clouds Touch the Pines»** (`snowfall_peaks`, *G Major / E Minor*, 4/4, ~60 BPM). Величественный и тёплый горный хорал для снежных вершин, хвойных хребтов и парящих скал с кульминацией струнного пэда и снежинками челесты.

---

## 2. Физическая гидродинамика воды, капель и 3D-акустика мира (`48 кГц Stereo`)
1. **[03_water_and_underwater.wav](./03_water_and_underwater.wav)** (`00:24.6`, **обновлено**) — реалистичная многослойная гидродинамика воды и пещерных капель:
   - `00:00.0` — шаги вброд по мелководью (`water_walk`, бинауральное чередование ног, подъем и плеск вытесняемой воды + пузырьки Миннаэрта);
   - `00:03.7` — малый всплеск (`water_enter_small`) и мощный прыжок в глубокое озеро (`water_enter_heavy`: схлопывание воздушной каверны, бурлящая пена и всплывающий рой пузырьков);
   - `00:06.1` — плавание кролем на поверхности (`water_swim_surface`);
   - `00:08.8` — уход под воду (`water_submerge`), подводные гребки (`water_swim_underwater`), выныривание (`water_emerge`), выход на берег со стекающими струйками и каплями (`water_exit`) и разлив воды (`water_flow_place`);
   - `00:15.5` — живой лесной ручей (`brook_water`);
   - `00:19.1` — глубокий каменный грот с настоящими жидкими каплями воды со сталактитов (`ambience_cave_drip` с восходящим чирпом Миннаэрта и пещерным ревербератором `stone_cavern`).
2. **[01_footsteps_and_movement.wav](./01_footsteps_and_movement.wav)** (`00:35.7`) — шаги в реальном игровом темпе (`~109 шаг/мин`), бег (`~157 шаг/мин`), прыжок и приземление по 12 материалам.
3. **[02_mining_break_place_brush.wav](./02_mining_break_place_brush.wav)** (`00:16.4`) — копка, раскол блоков с падающими осколками/щепками, кладка и массовая раскопка кистью `R6`.
4. **[04_6dof_physics_and_occlusion.wav](./04_6dof_physics_and_occlusion.wav)** (`00:12.4`) — бинауральное 3D: падение дерева слева, обвал скалы справа, раскол ледника и окклюзия за каменной стеной.
5. **[05_biomes_caves_and_ui.wav](./05_biomes_caves_and_ui.wav)** (`00:24.4`) — дневной лес, летняя ночь со сверчками, пещера и тактильный интерфейс.
