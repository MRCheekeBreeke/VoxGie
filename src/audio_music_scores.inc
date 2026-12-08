// Included at the end of src/audio_music.hpp — 5 full-length, note-by-note composed
// ambient piano & chamber-synth pieces for VoxGie.

namespace voxgie::music {

namespace pitch {
    // Octave 1
    inline constexpr std::uint8_t F1 = 29, Fs1 = 30, Gb1 = 30, G1 = 31, Gs1 = 32, Ab1 = 32, A1 = 33, As1 = 34, Bb1 = 34, B1 = 35;
    // Octave 2
    inline constexpr std::uint8_t C2 = 36, Cs2 = 37, Db2 = 37, D2 = 38, Ds2 = 39, Eb2 = 39, E2 = 40, F2 = 41,
                                  Fs2 = 42, Gb2 = 42, G2 = 43, Gs2 = 44, Ab2 = 44, A2 = 45, As2 = 46, Bb2 = 46, B2 = 47;
    // Octave 3
    inline constexpr std::uint8_t C3 = 48, Cs3 = 49, Db3 = 49, D3 = 50, Ds3 = 51, Eb3 = 51, E3 = 52, F3 = 53,
                                  Fs3 = 54, Gb3 = 54, G3 = 55, Gs3 = 56, Ab3 = 56, A3 = 57, As3 = 58, Bb3 = 58, B3 = 59;
    // Octave 4 (Middle C = C4 = 60)
    inline constexpr std::uint8_t C4 = 60, Cs4 = 61, Db4 = 61, D4 = 62, Ds4 = 63, Eb4 = 63, E4 = 64, F4 = 65,
                                  Fs4 = 66, Gb4 = 66, G4 = 67, Gs4 = 68, Ab4 = 68, A4 = 69, As4 = 70, Bb4 = 70, B4 = 71;
    // Octave 5
    inline constexpr std::uint8_t C5 = 72, Cs5 = 73, Db5 = 73, D5 = 74, Ds5 = 75, Eb5 = 75, E5 = 76, F5 = 77,
                                  Fs5 = 78, Gb5 = 78, G5 = 79, Gs5 = 80, Ab5 = 80, A5 = 81, As5 = 82, Bb5 = 82, B5 = 83;
    // Octave 6
    inline constexpr std::uint8_t C6 = 84, Cs6 = 85, Db6 = 85, D6 = 86, Ds6 = 87, Eb6 = 87, E6 = 88, F6 = 89,
                                  Fs6 = 90, Gb6 = 90, G6 = 91, Gs6 = 92, Ab6 = 92, A6 = 93;
} // namespace pitch

struct ScoreBuilder {
    ScorePiece p;

    void n(float beat, float dur, std::uint8_t midi, float vel,
           Instrument inst = Instrument::felt_piano, float pan = 0.0f) {
        p.notes.push_back({std::max(0.0f, beat), std::max(0.08f, dur), midi, vel, inst, pan});
    }

    // Expressively rolled piano chord (bottom-to-top gentle hand roll, cantabile top note!)
    void roll(float beat, float dur, std::initializer_list<std::uint8_t> notes,
              float base_vel, float roll_step = 0.055f, Instrument inst = Instrument::felt_piano) {
        std::size_t idx = 0;
        const std::size_t cnt = notes.size();
        for (std::uint8_t m : notes) {
            const bool top = (idx + 1 == cnt && cnt >= 3);
            const float v = base_vel * (top ? 1.12f : (idx == 0 ? 1.03f : 0.90f));
            n(beat + static_cast<float>(idx) * roll_step, dur, m, std::min(0.95f, v), inst);
            ++idx;
        }
    }

    // Lush sustained warm pad / cello-ensemble chord
    void pad(float beat, float dur, std::initializer_list<std::uint8_t> notes, float vel) {
        for (std::uint8_t m : notes) {
            n(beat, dur, m, vel, Instrument::warm_pad);
        }
    }

    // Syncopated pianist damper pedal across a harmonic span [b0, b1)
    void ped(float b0, float b1) {
        p.pedals.push_back({b0 + 0.06f, true});
        p.pedals.push_back({std::max(b0 + 0.15f, b1 - 0.08f), false});
    }

    // Flowing 4/4 left-hand broken tenth/ninth accompaniment (1 bar = 4 beats)
    void lh_flow4(float bar_beat, std::uint8_t n1, std::uint8_t n2, std::uint8_t n3, std::uint8_t n4, float vel) {
        ped(bar_beat, bar_beat + 4.0f);
        n(bar_beat + 0.00f, 3.8f, n1, vel * 1.04f);
        n(bar_beat + 0.50f, 3.2f, n2, vel * 0.82f);
        n(bar_beat + 1.00f, 2.7f, n3, vel * 0.88f);
        n(bar_beat + 2.00f, 1.8f, n4, vel * 0.80f);
        n(bar_beat + 3.00f, 0.9f, n2, vel * 0.74f);
    }

    // Gentle Satie/Wet-Hands 3/4 waltz left-hand cradle (1 bar = 3 beats)
    void lh_waltz3(float bar_beat, std::uint8_t bass,
                   std::uint8_t c1, std::uint8_t c2, std::uint8_t c3, float vel) {
        ped(bar_beat, bar_beat + 3.0f);
        n(bar_beat + 0.00f, 2.85f, bass, vel * 1.05f);
        roll(bar_beat + 1.00f, 1.65f, {c1, c2, c3}, vel * 0.82f, 0.035f);
        roll(bar_beat + 2.00f, 0.90f, {c1, c2, c3}, vel * 0.72f, 0.035f);
    }

    // Crystalline 6/8 (3-quarter compound bar) arpeggio pattern
    void arp_6_8(float bar_beat, std::uint8_t p0, std::uint8_t p1, std::uint8_t p2,
                 std::uint8_t p3, std::uint8_t p4, std::uint8_t p5,
                 float vel, Instrument inst = Instrument::harp_harm) {
        const std::array<std::uint8_t, 6> seq = {p0, p1, p2, p3, p4, p5};
        for (int i = 0; i < 6; ++i) {
            const float accent = (i == 0) ? 1.06f : ((i == 3) ? 0.95f : 0.82f);
            const float pan = (i % 2 == 0) ? -0.18f : 0.18f;
            n(bar_beat + static_cast<float>(i) * 0.5f, 1.4f, seq[static_cast<std::size_t>(i)],
              vel * accent, inst, pan);
        }
    }

    void tempo(float beat, float bpm) {
        p.tempo_map.push_back({beat, bpm});
    }

    ScorePiece finish() {
        std::sort(p.notes.begin(), p.notes.end(), [](const ScoreNote& a, const ScoreNote& b) {
            return a.beat < b.beat;
        });
        std::sort(p.pedals.begin(), p.pedals.end(), [](const PedalChange& a, const PedalChange& b) {
            if (a.beat != b.beat) return a.beat < b.beat;
            return !a.down && b.down; // release before re-depress!
        });
        std::sort(p.tempo_map.begin(), p.tempo_map.end(), [](const TempoPoint& a, const TempoPoint& b) {
            return a.beat < b.beat;
        });
        return std::move(p);
    }
};

// ============================================================================
// TRACK 1: "Morning Dew on Silent Hills" (F Lydian / F Major, 4/4, ~64 BPM)
// Sunlit meadows, birch & oak woodlands, peaceful morning exploration (~2:25)
// ============================================================================
inline ScorePiece compose_morning_meadows() {
    using namespace pitch;
    ScoreBuilder b;
    b.p.id = MusicTrack::morning_meadows;
    b.p.slug = "morning_meadows";
    b.p.title = "Morning Dew on Silent Hills";
    b.p.base_bpm = 64.0f;
    b.p.total_beats = 144.0f; // 36 bars of 4/4
    b.p.tail_seconds = 6.5f;
    b.p.hall_wet = 0.34f;

    // Subtle human phrase breathing (rubato & gentle final ritardando)
    b.tempo(0.0f,   62.0f);
    b.tempo(16.0f,  65.0f);
    b.tempo(48.0f,  66.0f);
    b.tempo(80.0f,  68.0f);
    b.tempo(108.0f, 63.0f);
    b.tempo(128.0f, 60.0f);
    b.tempo(140.0f, 50.0f);
    b.tempo(144.0f, 44.0f);

    // --- INTRO (Bars 1..4, beats 0..16, pp): Fragile morning dewdrop intervals ---
    // Bar 1: Fmaj9
    b.ped(0.0f, 4.0f);
    b.roll(0.0f, 3.8f, {F3, C4, A4}, 0.34f, 0.07f);
    b.n(1.5f, 2.2f, G4, 0.36f);
    b.n(2.5f, 1.5f, C5, 0.40f);
    b.n(3.25f, 1.2f, E5, 0.42f);

    // Bar 2: Bbmaj7(#11) — luminous Lydian E natural over Bb!
    b.ped(4.0f, 8.0f);
    b.roll(4.0f, 3.8f, {Bb2, F3, A3, D4}, 0.35f, 0.07f);
    b.n(4.18f, 2.2f, E5, 0.44f);
    b.n(6.0f, 1.8f, D5, 0.39f);
    b.n(7.0f, 1.4f, C5, 0.36f);

    // Bar 3: Dm11
    b.ped(8.0f, 12.0f);
    b.roll(8.0f, 3.8f, {D3, A3, C4, F4}, 0.35f, 0.07f);
    b.n(9.0f, 1.8f, G4, 0.38f);
    b.n(10.0f, 1.8f, A4, 0.42f);
    b.n(11.0f, 1.4f, C5, 0.40f);

    // Bar 4: Bbadd9 -> C6sus4 breath
    b.ped(12.0f, 16.0f);
    b.roll(12.0f, 2.4f, {Bb2, F3, C4, D4}, 0.36f, 0.06f);
    b.n(13.5f, 1.5f, A4, 0.37f);
    b.roll(14.5f, 1.6f, {C3, G3, C4, G4}, 0.33f, 0.06f);

    // --- SECTION A (Bars 5..12, beats 16..48, mp): Main Cantabile Theme ---
    // Bar 5 (16): Fmaj9
    b.lh_flow4(16.0f, F2, C3, A3, G3, 0.38f);
    b.n(16.0f, 1.0f, A4, 0.54f);
    b.n(17.0f, 0.5f, C5, 0.57f);
    b.n(17.5f, 1.5f, G5, 0.64f); // singing major 9th leap!
    b.n(19.0f, 0.5f, F5, 0.56f);
    b.n(19.5f, 0.8f, E5, 0.52f);

    // Bar 6 (20): Cadd9/E
    b.lh_flow4(20.0f, E2, C3, G3, D4, 0.37f);
    b.n(20.0f, 1.5f, E5, 0.56f);
    b.n(21.5f, 0.5f, D5, 0.50f);
    b.n(22.0f, 1.5f, C5, 0.53f);
    b.n(23.5f, 0.7f, G4, 0.45f);

    // Bar 7 (24): Dm11
    b.lh_flow4(24.0f, D2, A2, F3, C4, 0.39f);
    b.n(24.0f, 1.0f, A4, 0.54f);
    b.n(25.0f, 0.5f, D5, 0.58f);
    b.n(25.5f, 1.0f, F5, 0.62f);
    b.n(26.5f, 1.0f, A5, 0.67f); // tender phrase peak
    b.n(27.5f, 0.7f, G5, 0.58f);

    // Bar 8 (28): Bbmaj7(#11) -> Bb6
    b.lh_flow4(28.0f, Bb1, F2, D3, A3, 0.38f);
    b.n(28.0f, 1.5f, F5, 0.60f);
    b.n(29.5f, 0.5f, E5, 0.55f);
    b.n(30.0f, 1.0f, D5, 0.53f);
    b.n(31.0f, 1.0f, C5, 0.48f);

    // Bar 9 (32): Fmaj7/A
    b.lh_flow4(32.0f, A2, F3, C4, E4, 0.38f);
    b.n(32.0f, 1.0f, C5, 0.54f);
    b.n(33.0f, 1.0f, F5, 0.61f);
    b.n(34.0f, 0.5f, E5, 0.55f);
    b.n(34.5f, 0.5f, C5, 0.50f);
    b.n(35.0f, 1.0f, A4, 0.52f);

    // Bar 10 (36): Gm9
    b.lh_flow4(36.0f, G2, D3, Bb3, F4, 0.39f);
    b.n(36.0f, 1.0f, Bb4, 0.55f);
    b.n(37.0f, 0.5f, D5, 0.58f);
    b.n(37.5f, 1.5f, F5, 0.63f);
    b.n(39.0f, 0.5f, E5, 0.54f);
    b.n(39.5f, 0.7f, D5, 0.51f);

    // Bar 11 (40): Bbm6 (Nostalgic minor plagal cadence: Bb - F - G - Db!)
    b.lh_flow4(40.0f, Bb1, F2, Db3, G3, 0.40f);
    b.n(40.0f, 1.5f, Db5, 0.62f);
    b.n(41.5f, 0.5f, C5,  0.54f);
    b.n(42.0f, 1.0f, Bb4, 0.52f);
    b.n(43.0f, 1.0f, G4,  0.47f);

    // Bar 12 (44): Fadd9 resolution
    b.lh_flow4(44.0f, F2, C3, G3, A3, 0.37f);
    b.n(44.0f, 3.6f, A4, 0.53f);
    b.n(45.5f, 2.2f, C5, 0.42f);
    b.n(46.5f, 1.6f, F5, 0.40f, Instrument::harp_harm, 0.25f);

    // --- SECTION A' (Bars 13..20, beats 48..80, mp->mf): Warm Pad & Harp Join ---
    b.pad(48.0f, 7.6f, {F2, C3, A3}, 0.42f);
    b.pad(56.0f, 7.6f, {D2, A2, F3}, 0.44f);
    b.pad(64.0f, 7.6f, {A2, E3, C4}, 0.42f);
    b.pad(72.0f, 7.6f, {Bb1, F2, D3}, 0.45f);

    // Bar 13 (48): Fmaj9 + sixths harmony
    b.lh_flow4(48.0f, F2, C3, A3, G3, 0.41f);
    b.roll(48.0f, 1.0f, {F4, A4}, 0.56f, 0.04f);
    b.n(49.0f, 0.5f, C5, 0.59f);
    b.roll(49.5f, 1.5f, {A4, G5}, 0.67f, 0.04f);
    b.n(51.0f, 0.5f, F5, 0.58f);
    b.n(51.5f, 0.7f, E5, 0.55f);
    b.n(50.5f, 1.4f, C6, 0.34f, Instrument::harp_harm, 0.30f);

    // Bar 14 (52): Cadd9/E
    b.lh_flow4(52.0f, E2, C3, G3, D4, 0.40f);
    b.roll(52.0f, 1.5f, {G4, E5}, 0.59f, 0.04f);
    b.n(53.5f, 0.5f, D5, 0.53f);
    b.roll(54.0f, 1.5f, {E4, C5}, 0.56f, 0.04f);
    b.n(55.5f, 0.7f, G4, 0.48f);
    b.n(54.5f, 1.4f, G5, 0.34f, Instrument::harp_harm, -0.25f);

    // Bar 15 (56): Dm11
    b.lh_flow4(56.0f, D2, A2, F3, C4, 0.42f);
    b.n(56.0f, 1.0f, A4, 0.57f);
    b.n(57.0f, 0.5f, D5, 0.61f);
    b.roll(57.5f, 1.0f, {A4, F5}, 0.65f, 0.04f);
    b.roll(58.5f, 1.0f, {C5, A5}, 0.72f, 0.04f);
    b.n(59.5f, 0.7f, G5, 0.61f);

    // Bar 16 (60): Bbmaj9
    b.lh_flow4(60.0f, Bb1, F2, D3, A3, 0.41f);
    b.roll(60.0f, 1.5f, {A4, F5}, 0.64f, 0.04f);
    b.n(61.5f, 0.5f, E5, 0.57f);
    b.roll(62.0f, 1.2f, {F4, D5}, 0.56f, 0.04f);
    b.n(63.25f, 0.8f, C5, 0.52f);
    b.n(62.5f, 1.5f, A5, 0.35f, Instrument::harp_harm, 0.28f);

    // Bar 17 (64): Am11 -> Dm9
    b.lh_flow4(64.0f, A2, E3, C4, G4, 0.40f);
    b.n(64.0f, 1.0f, E5, 0.58f);
    b.n(65.0f, 1.0f, G5, 0.64f);
    b.n(66.0f, 1.0f, F5, 0.60f);
    b.n(67.0f, 1.0f, E5, 0.56f);

    // Bar 18 (68): Gm11
    b.lh_flow4(68.0f, G2, D3, Bb3, F4, 0.41f);
    b.roll(68.0f, 1.5f, {F4, D5}, 0.60f, 0.04f);
    b.n(69.5f, 0.5f, E5, 0.56f);
    b.roll(70.0f, 1.2f, {Bb4, F5}, 0.64f, 0.04f);
    b.n(71.25f, 0.8f, D5, 0.54f);

    // Bar 19 (72): Bbm6
    b.lh_flow4(72.0f, Bb1, F2, Db3, G3, 0.42f);
    b.roll(72.0f, 1.5f, {G4, Db5}, 0.64f, 0.045f);
    b.n(73.5f, 0.5f, C5, 0.56f);
    b.n(74.0f, 1.0f, Bb4, 0.53f);
    b.n(75.0f, 1.0f, A4, 0.50f);

    // Bar 20 (76): Fmaj9
    b.lh_flow4(76.0f, F2, C3, A3, E4, 0.39f);
    b.roll(76.0f, 3.6f, {C4, G4, C5}, 0.55f, 0.05f);
    b.n(78.0f, 2.0f, A5, 0.36f, Instrument::celesta, 0.25f);

    // --- SECTION B (Bars 21..28, beats 80..112, mf): Luminous Horizon Bridge ---
    b.pad(80.0f, 7.6f, {D2, A2, F3, A3}, 0.50f);
    b.pad(88.0f, 7.6f, {Bb1, F2, D3, A3}, 0.52f);
    b.pad(96.0f, 7.6f, {G2, D3, Bb3, F4}, 0.50f);
    b.pad(104.0f, 7.6f, {C2, G2, E3, Bb3}, 0.46f);

    // Bar 21 (80): Dm9
    b.lh_flow4(80.0f, D2, A2, F3, E4, 0.43f);
    b.n(80.0f, 1.0f, A4, 0.58f);
    b.n(81.0f, 1.0f, E5, 0.64f);
    b.n(82.0f, 1.0f, F5, 0.68f);
    b.n(83.0f, 1.0f, A5, 0.72f);

    // Bar 22 (84): Am7/C
    b.lh_flow4(84.0f, C2, G2, E3, C4, 0.42f);
    b.roll(84.0f, 1.5f, {G4, G5}, 0.69f, 0.04f);
    b.n(85.5f, 0.5f, F5, 0.60f);
    b.n(86.0f, 1.0f, E5, 0.62f);
    b.n(87.0f, 1.0f, C5, 0.56f);

    // Bar 23 (88): Bbmaj9 (Emotional climax — soaring C6!)
    b.lh_flow4(88.0f, Bb1, F2, D3, A3, 0.45f);
    b.n(88.0f, 1.0f, D5, 0.64f);
    b.n(89.0f, 0.5f, F5, 0.68f);
    b.roll(89.5f, 1.5f, {C5, C6}, 0.76f, 0.04f);
    b.n(91.0f, 1.0f, A5, 0.68f);
    b.n(89.5f, 2.0f, C6, 0.36f, Instrument::celesta, 0.22f);

    // Bar 24 (92): Fmaj7/A
    b.lh_flow4(92.0f, A1, F2, C3, E3, 0.43f);
    b.roll(92.0f, 1.5f, {A4, A5}, 0.68f, 0.04f);
    b.n(93.5f, 0.5f, G5, 0.61f);
    b.n(94.0f, 1.0f, F5, 0.60f);
    b.n(95.0f, 1.0f, C5, 0.54f);

    // Bar 25 (96): Gm11
    b.lh_flow4(96.0f, G2, D3, Bb3, C4, 0.42f);
    b.n(96.0f, 1.0f, D5, 0.62f);
    b.n(97.0f, 1.0f, F5, 0.66f);
    b.n(98.0f, 1.5f, Bb5, 0.71f);
    b.n(99.5f, 0.6f, A5, 0.62f);

    // Bar 26 (100): Dm9/F
    b.lh_flow4(100.0f, F2, D3, A3, E4, 0.41f);
    b.n(100.0f, 1.5f, G5, 0.63f);
    b.n(101.5f, 0.5f, F5, 0.58f);
    b.n(102.0f, 1.0f, E5, 0.56f);
    b.n(103.0f, 1.0f, D5, 0.53f);

    // Bar 27 (104): Eb6/9 (Warm modal bVII sunlight!)
    b.lh_flow4(104.0f, Eb2, Bb2, G3, C4, 0.41f);
    b.roll(104.0f, 1.5f, {G4, F5}, 0.62f, 0.045f);
    b.n(105.5f, 0.5f, Eb5, 0.56f);
    b.n(106.0f, 1.0f, D5, 0.55f);
    b.n(107.0f, 1.0f, C5, 0.52f);
    b.n(106.0f, 1.8f, G5, 0.34f, Instrument::harp_harm, -0.25f);

    // Bar 28 (108): C9sus4 -> C7 gentle dominant breath
    b.lh_flow4(108.0f, C2, G2, Bb2, F3, 0.38f);
    b.roll(108.0f, 2.0f, {F4, Bb4, D5}, 0.54f, 0.05f);
    b.roll(110.0f, 1.9f, {E4, Bb4, C5}, 0.48f, 0.05f);

    // --- SECTION A'' & CODA (Bars 29..36, beats 112..144, mp -> ppp): Music-box farewell ---
    b.pad(112.0f, 15.5f, {F2, C3, A3}, 0.34f);
    b.pad(128.0f, 15.0f, {F2, C3, G3, A3}, 0.30f);

    // Bar 29 (112): High intimate reprise on Fmaj9
    b.ped(112.0f, 116.0f);
    b.roll(112.0f, 3.8f, {F3, C4, G4}, 0.36f, 0.06f);
    b.n(112.15f, 1.0f, A4, 0.48f);
    b.n(113.0f,  0.5f, C5, 0.50f);
    b.n(113.5f,  1.5f, G5, 0.55f);
    b.n(113.5f,  2.0f, G5, 0.30f, Instrument::celesta, 0.25f);
    b.n(115.0f,  0.5f, F5, 0.48f);
    b.n(115.5f,  0.7f, E5, 0.45f);

    // Bar 30 (116): Cadd9/E
    b.ped(116.0f, 120.0f);
    b.roll(116.0f, 3.8f, {E3, C4, G4}, 0.35f, 0.06f);
    b.n(116.15f, 1.5f, E5, 0.48f);
    b.n(117.5f,  0.5f, D5, 0.44f);
    b.n(118.0f,  1.8f, C5, 0.46f);

    // Bar 31 (120): Dm11
    b.ped(120.0f, 124.0f);
    b.roll(120.0f, 3.8f, {D3, A3, F4}, 0.35f, 0.06f);
    b.n(120.15f, 1.0f, A4, 0.46f);
    b.n(121.0f,  1.0f, F5, 0.52f);
    b.n(122.0f,  1.8f, E5, 0.48f);
    b.n(122.0f,  2.0f, A5, 0.28f, Instrument::celesta, -0.22f);

    // Bar 32 (124): Bbmaj7(#11)
    b.ped(124.0f, 128.0f);
    b.roll(124.0f, 3.8f, {Bb2, F3, A3, D4}, 0.35f, 0.06f);
    b.n(124.2f, 1.8f, E5, 0.47f);
    b.n(126.0f, 1.8f, C5, 0.43f);

    // Bar 33 (128): Bbmaj9
    b.ped(128.0f, 132.0f);
    b.roll(128.0f, 3.8f, {Bb2, F3, D4, A4}, 0.34f, 0.07f);
    b.n(129.5f, 2.2f, C5, 0.42f);
    b.n(130.5f, 1.8f, F5, 0.34f, Instrument::harp_harm, 0.20f);

    // Bar 34 (132): Bbm6 farewell sigh
    b.ped(132.0f, 136.0f);
    b.roll(132.0f, 3.8f, {Bb2, F3, Db4, G4}, 0.35f, 0.07f);
    b.n(132.25f, 1.8f, Db5, 0.46f);
    b.n(134.0f,  1.8f, C5,  0.40f);

    // Bars 35..36 (136..144): Final dissolving Fmaj9 chord into silence
    b.ped(136.0f, 144.0f);
    b.roll(136.0f, 7.8f, {F2, C3, A3, G4, C5, F5}, 0.38f, 0.09f);
    b.n(138.5f, 4.5f, A5, 0.28f, Instrument::celesta, -0.18f);
    b.n(140.0f, 4.0f, C6, 0.25f, Instrument::celesta, 0.24f);

    return b.finish();
}

// ============================================================================
// TRACK 2: "Warmth of Timber & Rain" (Db Major, 3/4 Waltz, ~74 BPM)
// Cozy cabin, main menu welcome, lakeside afternoon & gentle building (~2:15)
// ============================================================================
inline ScorePiece compose_wooden_hearth() {
    using namespace pitch;
    ScoreBuilder b;
    b.p.id = MusicTrack::wooden_hearth;
    b.p.slug = "wooden_hearth";
    b.p.title = "Warmth of Timber & Rain";
    b.p.base_bpm = 74.0f;
    b.p.total_beats = 156.0f; // 52 bars of 3/4!
    b.p.tail_seconds = 6.2f;
    b.p.hall_wet = 0.33f;

    b.tempo(0.0f,   71.0f);
    b.tempo(12.0f,  74.0f);
    b.tempo(60.0f,  76.0f);
    b.tempo(108.0f, 73.0f);
    b.tempo(144.0f, 62.0f);
    b.tempo(156.0f, 50.0f);

    // --- INTRO (Bars 1..4, beats 0..12): Satie-like warm rocking waltz cradle ---
    b.lh_waltz3(0.0f, Gb2, Bb3, Db4, F4, 0.34f); // Gbmaj7
    b.lh_waltz3(3.0f, F2,  Ab3, Db4, F4, 0.33f); // Db/F
    b.lh_waltz3(6.0f, Gb2, Bb3, Db4, F4, 0.35f); // Gbmaj7
    b.lh_waltz3(9.0f, Db2, Ab3, C4,  F4, 0.34f); // Dbmaj7

    // --- SECTION A (Bars 5..20, beats 12..60): Intimate lyrical waltz melody ---
    // Bars 5..8 (12..24)
    b.lh_waltz3(12.0f, Gb2, Bb3, Db4, F4, 0.37f);
    b.n(12.0f, 2.0f, F5,  0.56f);
    b.n(14.0f, 1.0f, Eb5, 0.50f);

    b.lh_waltz3(15.0f, F2, Ab3, Db4, F4, 0.36f);
    b.n(15.0f, 2.0f, Db5, 0.55f);
    b.n(17.0f, 1.0f, Ab4, 0.47f);

    b.lh_waltz3(18.0f, Eb2, Gb3, Bb3, Db4, 0.37f); // Ebm7
    b.n(18.0f, 1.5f, Bb4, 0.52f);
    b.n(19.5f, 0.5f, C5,  0.50f);
    b.n(20.0f, 1.0f, Db5, 0.55f);

    b.lh_waltz3(21.0f, Ab2, Gb3, C4, Eb4, 0.36f); // Ab7 -> Db
    b.n(21.0f, 2.8f, C5, 0.52f);

    // Bars 9..12 (24..36)
    b.lh_waltz3(24.0f, Gb2, Bb3, Db4, F4, 0.38f);
    b.n(24.0f, 2.0f, F5,  0.58f);
    b.n(26.0f, 1.0f, Gb5, 0.56f);

    b.lh_waltz3(27.0f, F2, Ab3, C4, F4, 0.38f); // Fm7
    b.n(27.0f, 2.0f, Ab5, 0.64f); // warm soaring sixth!
    b.n(29.0f, 1.0f, F5,  0.55f);

    b.lh_waltz3(30.0f, Bb1, F3, Ab3, Db4, 0.38f); // Bbm9
    b.n(30.0f, 1.5f, Eb5, 0.57f);
    b.n(31.5f, 0.5f, Db5, 0.52f);
    b.n(32.0f, 1.0f, C5,  0.50f);

    b.lh_waltz3(33.0f, Gb2, Bb3, Db4, Eb4, 0.36f); // Gb6
    b.n(33.0f, 2.8f, Db5, 0.54f);

    // Bars 13..20 (36..60): Varied repeat with gentle harp & inner counter-voice
    b.pad(36.0f, 11.5f, {Gb2, Db3, Bb3}, 0.38f);
    b.pad(48.0f, 11.5f, {Db2, Ab2, F3},  0.40f);

    b.lh_waltz3(36.0f, Gb2, Bb3, Db4, F4, 0.39f);
    b.roll(36.0f, 2.0f, {Ab4, F5}, 0.59f, 0.04f);
    b.n(38.0f, 1.0f, Eb5, 0.53f);

    b.lh_waltz3(39.0f, F2, Ab3, Db4, F4, 0.38f);
    b.roll(39.0f, 2.0f, {F4, Db5}, 0.57f, 0.04f);
    b.n(41.0f, 1.0f, Ab4, 0.49f);
    b.n(40.0f, 1.8f, Ab5, 0.32f, Instrument::harp_harm, 0.25f);

    b.lh_waltz3(42.0f, Eb2, Gb3, Bb3, Db4, 0.39f);
    b.n(42.0f, 1.0f, Bb4, 0.54f);
    b.n(43.0f, 1.0f, Db5, 0.58f);
    b.n(44.0f, 1.0f, F5,  0.62f);

    b.lh_waltz3(45.0f, Ab2, Gb3, Bb3, Eb4, 0.38f); // Ab9sus4
    b.n(45.0f, 2.0f, Eb5, 0.57f);
    b.n(47.0f, 1.0f, Db5, 0.52f);

    b.lh_waltz3(48.0f, Db2, Ab3, C4, F4, 0.39f); // Dbmaj7
    b.roll(48.0f, 2.0f, {Ab4, F5}, 0.60f, 0.04f);
    b.n(50.0f, 1.0f, Eb5, 0.54f);

    b.lh_waltz3(51.0f, Bb1, F3, Ab3, C4, 0.39f); // Bbm9
    b.n(51.0f, 2.0f, C5,  0.56f);
    b.n(53.0f, 1.0f, Db5, 0.54f);

    b.lh_waltz3(54.0f, Gb2, Gb3, Bb3, Eb4, 0.40f); // Gbm6 (nostalgic minor iv: Gb-Bbb(A)-Eb!)
    b.n(54.0f, 2.0f, Eb5, 0.60f);
    b.n(56.0f, 1.0f, Db5, 0.53f);

    b.lh_waltz3(57.0f, Db2, F3, Ab3, Db4, 0.37f);
    b.n(57.0f, 2.8f, Ab4, 0.52f);
    b.n(58.0f, 2.0f, F5,  0.32f, Instrument::celesta, -0.20f);

    // --- SECTION B (Bars 21..36, beats 60..108): Warm Hearth Glow in Bbm9 / Gbmaj9 ---
    b.pad(60.0f, 11.5f, {Bb1, F2, Db3, Ab3}, 0.48f);
    b.pad(72.0f, 11.5f, {Gb2, Db3, Bb3, F4}, 0.50f);
    b.pad(84.0f, 11.5f, {Eb2, Bb2, Gb3, Db4}, 0.48f);
    b.pad(96.0f, 11.5f, {Ab1, Eb2, Db3, F3}, 0.46f);

    // Bars 21..24 (60..72)
    b.lh_waltz3(60.0f, Bb1, F3, Ab3, C4, 0.41f);
    b.n(60.0f, 2.0f, F5,  0.62f);
    b.n(62.0f, 1.0f, Gb5, 0.58f);

    b.lh_waltz3(63.0f, Ab1, F3, Ab3, C4, 0.40f); // Fm/Ab
    b.n(63.0f, 2.0f, Ab5, 0.66f);
    b.n(65.0f, 1.0f, F5,  0.58f);

    b.lh_waltz3(66.0f, Gb2, F3, Bb3, Db4, 0.41f); // Gbmaj7
    b.roll(66.0f, 2.0f, {Db5, Bb5}, 0.70f, 0.04f);
    b.n(68.0f, 1.0f, Ab5, 0.62f);

    b.lh_waltz3(69.0f, F2, F3, Ab3, Db4, 0.40f); // Db/F
    b.n(69.0f, 2.8f, F5, 0.60f);
    b.n(70.0f, 2.0f, Db6, 0.34f, Instrument::harp_harm, 0.28f);

    // Bars 25..28 (72..84)
    b.lh_waltz3(72.0f, Gb2, F3, Bb3, C4, 0.42f); // Gbmaj7(#11)
    b.n(72.0f, 1.5f, C5,  0.58f);
    b.n(73.5f, 0.5f, Db5, 0.58f);
    b.n(74.0f, 1.0f, F5,  0.63f);

    b.lh_waltz3(75.0f, Db2, F3, Ab3, C4, 0.41f); // Dbmaj7
    b.n(75.0f, 2.0f, Ab5, 0.66f);
    b.n(77.0f, 1.0f, F5,  0.57f);

    b.lh_waltz3(78.0f, Eb2, Gb3, Bb3, Db4, 0.41f); // Ebm7
    b.n(78.0f, 1.5f, Gb5, 0.62f);
    b.n(79.5f, 0.5f, F5,  0.56f);
    b.n(80.0f, 1.0f, Eb5, 0.54f);

    b.lh_waltz3(81.0f, Ab2, Gb3, Bb3, Db4, 0.39f); // Ab9sus4
    b.n(81.0f, 2.8f, Eb5, 0.56f);

    // Bars 29..36 (84..108): Gentle raindrop dialog (harp + celesta + piano)
    b.lh_waltz3(84.0f, Eb2, Gb3, Bb3, Db4, 0.39f);
    b.n(84.0f, 2.0f, Db5, 0.56f);
    b.n(86.0f, 1.0f, Bb4, 0.50f);
    b.n(85.0f, 1.8f, F5,  0.34f, Instrument::celesta, 0.24f);

    b.lh_waltz3(87.0f, F2, Ab3, C4, Eb4, 0.39f);
    b.n(87.0f, 2.0f, C5,  0.56f);
    b.n(89.0f, 1.0f, Db5, 0.54f);

    b.lh_waltz3(90.0f, Gb2, Bb3, Db4, F4, 0.40f);
    b.n(90.0f, 2.0f, F5,  0.62f);
    b.n(92.0f, 1.0f, Eb5, 0.55f);
    b.n(91.0f, 1.8f, Bb5, 0.33f, Instrument::celesta, -0.22f);

    b.lh_waltz3(93.0f, G2, Bb3, Db4, Eb4, 0.38f); // Edim/G passing warmth
    b.n(93.0f, 2.8f, Db5, 0.56f);

    b.lh_waltz3(96.0f, Ab2, F3, Ab3, Db4, 0.39f); // Db/Ab
    b.n(96.0f, 2.0f, F5,  0.58f);
    b.n(98.0f, 1.0f, Eb5, 0.52f);

    b.lh_waltz3(99.0f, Ab2, Gb3, Bb3, Db4, 0.37f); // Ab9sus4
    b.n(99.0f, 2.8f, Db5, 0.53f);

    b.lh_waltz3(102.0f, Ab2, Gb3, C4, Eb4, 0.36f); // Ab7
    b.n(102.0f, 2.0f, C5,  0.49f);
    b.n(104.0f, 1.0f, Bb4, 0.45f);

    b.lh_waltz3(105.0f, Db2, F3, Ab3, C4, 0.35f);
    b.n(105.0f, 2.8f, Ab4, 0.47f);

    // --- REPRISE & CODA (Bars 37..52, beats 108..156, pp -> ppp): Raindrops on eaves ---
    b.pad(108.0f, 23.0f, {Gb2, Db3, Bb3}, 0.32f);
    b.pad(132.0f, 22.0f, {Db2, Ab2, F3},  0.28f);

    b.lh_waltz3(108.0f, Gb2, Bb3, Db4, F4, 0.34f);
    b.n(108.0f, 2.0f, F5,  0.48f);
    b.n(110.0f, 1.0f, Eb5, 0.44f);
    b.n(108.0f, 2.2f, F6,  0.25f, Instrument::celesta, 0.28f);

    b.lh_waltz3(111.0f, F2, Ab3, Db4, F4, 0.33f);
    b.n(111.0f, 2.0f, Db5, 0.47f);
    b.n(113.0f, 1.0f, Ab4, 0.41f);

    b.lh_waltz3(114.0f, Eb2, Gb3, Bb3, Db4, 0.33f);
    b.n(114.0f, 1.5f, Bb4, 0.45f);
    b.n(115.5f, 0.5f, C5,  0.43f);
    b.n(116.0f, 1.0f, Db5, 0.46f);

    b.lh_waltz3(117.0f, Ab2, Gb3, C4, Eb4, 0.32f);
    b.n(117.0f, 2.8f, C5, 0.44f);

    b.lh_waltz3(120.0f, Gb2, Bb3, Db4, F4, 0.33f);
    b.n(120.0f, 2.0f, F5,  0.49f);
    b.n(122.0f, 1.0f, Eb5, 0.45f);

    b.lh_waltz3(123.0f, Bb1, F3, Ab3, Db4, 0.33f);
    b.n(123.0f, 2.0f, Db5, 0.47f);
    b.n(125.0f, 1.0f, C5,  0.43f);

    b.lh_waltz3(126.0f, Gb2, Bb3, Db4, Eb4, 0.32f);
    b.n(126.0f, 2.0f, Bb4, 0.44f);
    b.n(128.0f, 1.0f, Ab4, 0.40f);

    b.lh_waltz3(129.0f, Ab2, Gb3, Bb3, Db4, 0.31f);
    b.n(129.0f, 2.8f, Eb5, 0.43f);

    // Final fading coda bars (132..156)
    b.ped(132.0f, 138.0f);
    b.roll(132.0f, 5.5f, {Gb2, Db3, Bb3, F4, Ab4}, 0.33f, 0.08f);
    b.n(135.0f, 2.5f, Db5, 0.38f);
    b.n(136.5f, 2.0f, F5,  0.28f, Instrument::celesta, -0.20f);

    b.ped(138.0f, 144.0f);
    b.roll(138.0f, 5.5f, {Db2, Ab2, F3, Eb4, Ab4}, 0.32f, 0.08f);
    b.n(141.0f, 2.5f, C5, 0.36f);

    b.ped(144.0f, 150.0f);
    b.roll(144.0f, 5.5f, {Gb2, Db3, A3, Eb4, Gb4}, 0.32f, 0.08f); // Gbm6 sigh
    b.n(147.0f, 2.5f, Db5, 0.35f);

    b.ped(150.0f, 156.0f);
    b.roll(150.0f, 6.0f, {Db2, Ab2, F3, Ab3, Eb4, F4, Db5}, 0.35f, 0.09f);
    b.n(152.5f, 3.5f, Ab5, 0.25f, Instrument::celesta, 0.22f);

    return b.finish();
}

// ============================================================================
// TRACK 3: "Drifting Beneath Quiet Stars" (E Major / C#m9, 4/4, ~56 BPM)
// Sunset, twilight & starry night sky — Subwoofer-Lullaby-inspired serenity (~2:25)
// ============================================================================
inline ScorePiece compose_starlight_valley() {
    using namespace pitch;
    ScoreBuilder b;
    b.p.id = MusicTrack::starlight_valley;
    b.p.slug = "starlight_valley";
    b.p.title = "Drifting Beneath Quiet Stars";
    b.p.base_bpm = 56.0f;
    b.p.total_beats = 128.0f; // 32 spacious bars of 4/4
    b.p.tail_seconds = 7.0f;
    b.p.hall_wet = 0.40f;

    b.tempo(0.0f,   54.0f);
    b.tempo(32.0f,  57.0f);
    b.tempo(64.0f,  58.0f);
    b.tempo(96.0f,  55.0f);
    b.tempo(120.0f, 47.0f);
    b.tempo(128.0f, 42.0f);

    // --- SECTION A (Bars 1..8, beats 0..32): Breathing warm analog pad + sparse starry piano ---
    auto star_cycle_pad = [&](float base, float v) {
        b.pad(base + 0.0f,  7.6f, {Cs2, Gs2, E3, B3, Ds4}, v);       // C#m9
        b.pad(base + 8.0f,  7.6f, {A1,  E2,  Cs3, Gs3, B3}, v);      // Amaj9
        b.pad(base + 16.0f, 7.6f, {E2,  B2,  Gs3, B3, Fs4}, v);      // Emaj9
        b.pad(base + 24.0f, 7.6f, {B1,  Fs2, Cs3, E3, Gs3}, v * 0.94f); // B13sus4
    };
    star_cycle_pad(0.0f, 0.46f);

    // Sparse luminous piano droplets floating with generous breathing space!
    b.ped(0.0f, 8.0f);
    b.roll(2.0f, 4.5f, {Gs3, Ds4, Gs4}, 0.36f, 0.08f);
    b.n(4.5f, 3.0f,Fs5, 0.42f);
    b.n(6.0f, 2.5f, E5, 0.39f);
    b.n(6.5f, 2.5f, B5, 0.26f, Instrument::celesta, 0.32f);

    b.ped(8.0f, 16.0f);
    b.roll(9.5f, 4.5f, {E3, B3, Cs4, Gs4}, 0.37f, 0.08f);
    b.n(12.0f, 2.2f, Ds5, 0.43f);
    b.n(14.0f, 2.2f, Cs5, 0.40f);
    b.n(14.5f, 2.5f, Gs5, 0.27f, Instrument::celesta, -0.28f);

    b.ped(16.0f, 24.0f);
    b.roll(17.5f, 4.5f, {B3,Fs4, Gs4, B4}, 0.38f, 0.08f);
    b.n(20.0f, 2.5f, Gs5, 0.46f);
    b.n(22.0f, 2.0f, Fs5, 0.42f);
    b.n(23.0f, 1.8f, E5,  0.39f);

    b.ped(24.0f, 32.0f);
    b.roll(25.0f, 5.0f, {Fs3, B3, E4, Fs4}, 0.36f, 0.08f);
    b.n(28.0f, 3.5f, Ds5, 0.40f);
    b.n(29.5f, 2.8f, B5,  0.28f, Instrument::celesta, 0.25f);

    // --- SECTION B (Bars 9..16, beats 32..64): Flowing nocturnal melody ---
    star_cycle_pad(32.0f, 0.50f);

    // Bars 9..10: C#m9
    b.lh_flow4(32.0f, Cs2, Gs2, E3, Ds4, 0.37f);
    b.n(32.0f, 1.5f, Gs4, 0.50f);
    b.n(33.5f, 0.5f, B4,  0.48f);
    b.n(34.0f, 2.0f, Ds5, 0.56f);
    b.lh_flow4(36.0f, Gs2, Ds3, B3, Fs4, 0.36f); // G#m7
    b.n(36.0f, 1.5f, E5,  0.55f);
    b.n(37.5f, 0.5f, Ds5, 0.50f);
    b.n(38.0f, 2.0f, B4,  0.48f);

    // Bars 11..12: Amaj9
    b.lh_flow4(40.0f, A1, E2, Cs3, B3, 0.38f);
    b.n(40.0f, 1.0f, Cs5, 0.53f);
    b.n(41.0f, 1.0f, E5,  0.58f);
    b.n(42.0f, 2.0f, Gs5, 0.63f);
    b.lh_flow4(44.0f, A1, E2, B2, Gs3, 0.37f);
    b.n(44.0f, 2.0f, Fs5, 0.57f);
    b.n(46.0f, 2.0f, E5,  0.52f);
    b.n(46.5f, 2.2f, B5,  0.30f, Instrument::celesta, 0.30f);

    // Bars 13..14: Emaj9 -> G#m11
    b.lh_flow4(48.0f, E2, B2, Gs3, Fs4, 0.38f);
    b.n(48.0f, 1.5f, B4,  0.52f);
    b.n(49.5f, 0.5f, E5,  0.56f);
    b.n(50.0f, 2.0f, B5,  0.65f); // starlight high B5!
    b.lh_flow4(52.0f, Gs2, Ds3, Fs3, B3, 0.37f);
    b.n(52.0f, 1.5f, Gs5, 0.58f);
    b.n(53.5f, 0.5f, Fs5, 0.53f);
    b.n(54.0f, 2.0f, E5,  0.51f);

    // Bars 15..16: F#m11 -> B13sus4
    b.lh_flow4(56.0f, Fs2, Cs3, A3, E4, 0.38f);
    b.n(56.0f, 1.5f, Fs5, 0.56f);
    b.n(57.5f, 0.5f, E5,  0.52f);
    b.n(58.0f, 2.0f, Cs5, 0.50f);
    b.lh_flow4(60.0f, B1, Fs2, E3, Gs3, 0.36f);
    b.roll(60.0f, 3.8f, {Fs4, B4, Ds5}, 0.50f, 0.06f);

    // --- SECTION C (Bars 17..24, beats 64..96): Celestial Wonder (Dmaj7(#11) modal color!) ---
    b.pad(64.0f, 7.6f, {Fs2, Cs3, A3, E4},  0.50f); // F#m11
    b.pad(72.0f, 7.6f, {D2,  A2,  Fs3, Cs4}, 0.52f); // Dmaj7(#11) — magical bVII Lydian shift!
    b.pad(80.0f, 7.6f, {A1,  E2,  Cs3, Gs3}, 0.50f); // Amaj9
    b.pad(88.0f, 7.6f, {B1,  Fs2, Cs3, E3},  0.46f); // B9sus4

    b.lh_flow4(64.0f, Fs2, Cs3, A3, E4, 0.40f);
    b.n(64.0f, 1.5f, E5,  0.58f);
    b.n(65.5f, 0.5f, Fs5, 0.58f);
    b.n(66.0f, 2.0f, Gs5, 0.64f);

    b.lh_flow4(68.0f, Cs2, Gs2, E3, B3, 0.39f);
    b.n(68.0f, 2.0f, E5,  0.56f);
    b.n(70.0f, 2.0f, Cs5, 0.52f);

    // Magical Dmaj7(#11): D - A - C# - F# - G#!
    b.lh_flow4(72.0f, D2, A2, Fs3, Cs4, 0.42f);
    b.roll(72.0f, 2.0f, {A4, Gs5}, 0.66f, 0.05f);
    b.n(74.0f, 2.0f, Fs5, 0.62f);
    b.n(73.0f, 2.5f, A5,  0.34f, Instrument::celesta, -0.25f);

    b.lh_flow4(76.0f, D2, A2, E3, Cs4, 0.40f);
    b.n(76.0f, 2.0f, E5,  0.58f);
    b.n(78.0f, 2.0f, Cs5, 0.54f);
    b.n(78.5f, 2.2f, Fs5, 0.33f, Instrument::harp_harm, 0.25f);

    b.lh_flow4(80.0f, A1, E2, Cs3, Gs3, 0.40f);
    b.roll(80.0f, 2.0f, {Gs4, E5}, 0.60f, 0.05f);
    b.n(82.0f, 1.0f, Ds5, 0.55f);
    b.n(83.0f, 1.0f, Cs5, 0.53f);

    b.lh_flow4(84.0f, Fs2, Cs3, A3, E4, 0.39f);
    b.n(84.0f, 2.0f, B4,  0.52f);
    b.n(86.0f, 2.0f, Cs5, 0.54f);

    b.lh_flow4(88.0f, B1, Fs2, Cs3, E3, 0.38f);
    b.roll(88.0f, 3.8f, {E4, Gs4, Cs5}, 0.52f, 0.06f);
    b.ped(92.0f, 96.0f);
    b.roll(92.0f, 3.8f, {Fs3, B3, Ds4, B4}, 0.46f, 0.06f);

    // --- CODA (Bars 25..32, beats 96..128): Dissolving into quiet constellations ---
    b.pad(96.0f,  15.5f, {Cs2, Gs2, E3, B3}, 0.36f);
    b.pad(112.0f, 15.5f, {E2,  B2,  Gs3, Fs4}, 0.32f);

    // Constellation celesta & harp echoes over deep chords
    b.ped(96.0f, 104.0f);
    b.roll(96.0f, 6.0f, {Cs3, Gs3, Ds4, E4}, 0.34f, 0.08f);
    b.n(98.5f,  2.5f, Gs5, 0.33f, Instrument::celesta, -0.30f);
    b.n(100.5f, 2.5f, Fs5, 0.31f, Instrument::celesta,  0.28f);
    b.n(102.0f, 2.5f, E5,  0.30f, Instrument::harp_harm, 0.0f);

    b.ped(104.0f, 112.0f);
    b.roll(104.0f, 6.0f, {A2, E3, B3, Cs4}, 0.33f, 0.08f);
    b.n(106.5f, 2.5f, E5,  0.32f, Instrument::celesta,  0.26f);
    b.n(108.5f, 2.5f, Ds5, 0.29f, Instrument::celesta, -0.24f);
    b.n(110.0f, 2.5f, B4,  0.34f);

    b.ped(112.0f, 120.0f);
    b.roll(112.0f, 6.5f, {A2, E3, C4, Fs4}, 0.33f, 0.08f); // Am6 nocturnal sigh!
    b.n(114.5f, 3.0f, E5,  0.36f);
    b.n(117.0f, 2.8f, Ds5, 0.33f);

    b.ped(120.0f, 128.0f);
    b.roll(120.0f, 8.0f, {E2, B2, Gs3, B3, Fs4, Gs4, E5}, 0.36f, 0.09f);
    b.n(123.0f, 4.5f, B5, 0.26f, Instrument::celesta, -0.22f);
    b.n(125.0f, 4.0f, E6, 0.23f, Instrument::celesta,  0.26f);

    return b.finish();
}

// ============================================================================
// TRACK 4: "Echoes in Deep Stone" (A Dorian / F#m, 6/8, ~54 BPM)
// Underground caverns, crystal grottos & subterranean lakes (~2:20)
// ============================================================================
inline ScorePiece compose_crystal_caverns() {
    using namespace pitch;
    ScoreBuilder b;
    b.p.id = MusicTrack::crystal_caverns;
    b.p.slug = "crystal_caverns";
    b.p.title = "Echoes in Deep Stone";
    b.p.base_bpm = 54.0f;
    b.p.total_beats = 120.0f; // 40 compound 6/8 bars (3 quarter-beats per bar)
    b.p.tail_seconds = 7.0f;
    b.p.hall_wet = 0.44f;

    b.tempo(0.0f,   52.0f);
    b.tempo(24.0f,  55.0f);
    b.tempo(60.0f,  56.0f);
    b.tempo(96.0f,  52.0f);
    b.tempo(114.0f, 44.0f);
    b.tempo(120.0f, 40.0f);

    // --- INTRO (Bars 1..8, beats 0..24): Shimmering crystal arpeggios in A Dorian ---
    b.pad(0.0f,  11.6f, {A1, E2, A2}, 0.38f);
    b.pad(12.0f, 11.6f, {F1, C2, A2}, 0.38f);

    b.arp_6_8(0.0f,  A3, E4, B4, C5, B4, E4, 0.34f, Instrument::celesta);   // Am9
    b.arp_6_8(3.0f,  G3, E4, B4, D5, B4, E4, 0.33f, Instrument::harp_harm); // Em7/G
    b.arp_6_8(6.0f,  Fs3,D4, A4, E5, A4, D4, 0.35f, Instrument::celesta);   // Dadd9/F# (Dorian F#!)
    b.arp_6_8(9.0f,  F3, C4, A4, E5, A4, C4, 0.34f, Instrument::harp_harm); // Fmaj7

    b.arp_6_8(12.0f, A3, E4, B4, C5, E5, B4, 0.35f, Instrument::harp_harm);
    b.arp_6_8(15.0f, G3, D4, B4, E5, B4, D4, 0.34f, Instrument::celesta);
    b.arp_6_8(18.0f, D3, A3, F4, C5, A4, F4, 0.34f, Instrument::harp_harm); // Dm9
    b.arp_6_8(21.0f, E3, B3, E4, A4, Gs4,E4, 0.33f, Instrument::celesta);   // E7sus4 -> E

    // --- SECTION A (Bars 9..20, beats 24..60): Deep stone felt piano & Dorian mystery ---
    b.pad(24.0f, 11.6f, {A1, E2, C3, E3}, 0.46f);
    b.pad(36.0f, 11.6f, {F1, C2, A2, E3}, 0.47f);
    b.pad(48.0f, 11.6f, {D2, A2, F3, C4}, 0.45f);

    // Bar 9..12 (24..36)
    b.ped(24.0f, 27.0f);
    b.arp_6_8(24.0f, A2, E3, B3, C4, B3, E3, 0.36f, Instrument::felt_piano);
    b.n(24.0f, 2.0f, E5, 0.56f);
    b.n(26.0f, 1.0f, G5, 0.52f);

    b.ped(27.0f, 30.0f);
    b.arp_6_8(27.0f, G2, E3, B3, D4, B3, E3, 0.35f, Instrument::felt_piano);
    b.n(27.0f, 2.0f,Fs5, 0.58f); // luminous Dorian sixth!
    b.n(29.0f, 1.0f, E5, 0.52f);

    b.ped(30.0f, 33.0f);
    b.arp_6_8(30.0f, Fs2, D3, A3, E4, A3, D3, 0.36f, Instrument::felt_piano);
    b.n(30.0f, 2.0f, D5, 0.54f);
    b.n(32.0f, 1.0f, A4, 0.48f);

    b.ped(33.0f, 36.0f);
    b.arp_6_8(33.0f, F2, C3, A3, E4, A3, C3, 0.36f, Instrument::felt_piano);
    b.n(33.0f, 2.8f, C5, 0.55f);
    b.n(34.5f, 1.8f, E5, 0.30f, Instrument::celesta, 0.30f);

    // Bars 13..16 (36..48)
    b.ped(36.0f, 39.0f);
    b.arp_6_8(36.0f, F2, C3, G3, A3, C4, G3, 0.37f, Instrument::felt_piano); // Fmaj9
    b.n(36.0f, 1.5f, E5, 0.58f);
    b.n(37.5f, 1.5f, G5, 0.62f);

    b.ped(39.0f, 42.0f);
    b.arp_6_8(39.0f, E2, C3, G3, B3, G3, C3, 0.36f, Instrument::felt_piano); // Cmaj7/E
    b.n(39.0f, 2.0f, A5, 0.65f);
    b.n(41.0f, 1.0f, G5, 0.56f);

    b.ped(42.0f, 45.0f);
    b.arp_6_8(42.0f, D2, A2, F3, C4, A3, F3, 0.37f, Instrument::felt_piano); // Dm11
    b.n(42.0f, 2.0f, F5, 0.58f);
    b.n(44.0f, 1.0f, E5, 0.52f);

    b.ped(45.0f, 48.0f);
    b.arp_6_8(45.0f, E2, B2, Gs3, D4, B3, Gs3, 0.35f, Instrument::felt_piano);
    b.n(45.0f, 2.8f, E5, 0.54f);

    // Bars 17..20 (48..60): Echoing answer between low piano & high crystal celesta
    b.ped(48.0f, 54.0f);
    b.roll(48.0f, 5.5f, {D2, A2, F3, C4, E4}, 0.39f, 0.06f);
    b.n(49.5f, 2.0f, A5, 0.36f, Instrument::celesta, -0.28f);
    b.n(51.0f, 2.0f, G5, 0.35f, Instrument::celesta,  0.28f);
    b.n(52.5f, 2.0f, F5, 0.34f, Instrument::harp_harm, 0.0f);

    b.ped(54.0f, 60.0f);
    b.roll(54.0f, 5.5f, {A1, E2, B2, C3, G3, C4}, 0.39f, 0.06f);
    b.n(55.5f, 2.0f, E5, 0.36f, Instrument::celesta,  0.26f);
    b.n(57.0f, 2.5f, B4, 0.46f);

    // --- SECTION B (Bars 21..32, beats 60..96): Subterranean Cathedral Glow (Fmaj9 -> C -> G -> Am9) ---
    b.pad(60.0f, 11.6f, {F1, C2, A2, E3}, 0.52f);
    b.pad(72.0f, 11.6f, {C2, G2, E3, B3}, 0.52f);
    b.pad(84.0f, 11.6f, {D2, A2, F3, C4}, 0.48f);

    b.ped(60.0f, 66.0f);
    b.arp_6_8(60.0f, F2, C3, G3, A3, E4, A3, 0.40f, Instrument::felt_piano);
    b.arp_6_8(63.0f, F2, C3, G3, A3, E4, C4, 0.38f, Instrument::harp_harm);
    b.roll(60.0f, 3.0f, {C5, A5}, 0.66f, 0.045f);
    b.n(63.0f, 2.8f, G5, 0.61f);

    b.ped(66.0f, 72.0f);
    b.arp_6_8(66.0f, G2, D3, A3, B3, G4, D4, 0.40f, Instrument::felt_piano);
    b.roll(66.0f, 3.0f, {B4, G5}, 0.64f, 0.045f);
    b.n(69.0f, 1.5f, F5, 0.58f);
    b.n(70.5f, 1.5f, D5, 0.54f);

    b.ped(72.0f, 78.0f);
    b.arp_6_8(72.0f, C2, G2, D3, E3, B3, G3, 0.41f, Instrument::felt_piano);
    b.roll(72.0f, 3.0f, {G4, E5}, 0.63f, 0.045f);
    b.n(75.0f, 2.8f, D5, 0.58f);
    b.n(75.0f, 2.5f, B5, 0.33f, Instrument::celesta, 0.25f);

    b.ped(78.0f, 84.0f);
    b.arp_6_8(78.0f, A1, E2, B2, C3, G3, E3, 0.40f, Instrument::felt_piano);
    b.n(78.0f, 3.0f, C5, 0.58f);
    b.n(81.0f, 2.8f, B4, 0.53f);

    b.ped(84.0f, 90.0f);
    b.arp_6_8(84.0f, D2, A2, E3, F3, C4, A3, 0.39f, Instrument::felt_piano);
    b.n(84.0f, 2.0f, A4, 0.54f);
    b.n(86.0f, 1.0f, C5, 0.54f);
    b.n(87.0f, 2.8f, E5, 0.58f);

    b.ped(90.0f, 96.0f);
    b.arp_6_8(90.0f, E2, B2, Fs3, Gs3, D4, B3, 0.37f, Instrument::felt_piano);
    b.n(90.0f, 3.0f, E5, 0.54f);
    b.n(93.0f, 2.8f, D5, 0.48f);

    // --- CODA (Bars 33..40, beats 96..120): Crystal reflections fading into the cavern ---
    b.pad(96.0f,  11.6f, {A1, E2, B2, C3},  0.35f);
    b.pad(108.0f, 12.0f, {A1, E2, B2, Cs3}, 0.30f); // Picardy / Aadd9 glimmer at the very end!

    b.ped(96.0f, 102.0f);
    b.arp_6_8(96.0f, A3, E4, B4, C5, B4, E4, 0.32f, Instrument::celesta);
    b.roll(96.0f, 5.5f, {A2, E3, C4}, 0.34f, 0.08f);

    b.ped(102.0f, 108.0f);
    b.arp_6_8(102.0f, F3, C4, G4, A4, G4, C4, 0.30f, Instrument::harp_harm);
    b.roll(102.0f, 5.5f, {F2, C3, A3, E4}, 0.33f, 0.08f);

    b.ped(108.0f, 120.0f);
    b.roll(108.0f, 11.5f, {A1, E2, E3, B3, Cs4, E4, A4}, 0.36f, 0.10f);
    b.n(111.5f, 4.0f, E5,  0.28f, Instrument::celesta, -0.24f);
    b.n(114.0f, 4.5f, B5,  0.25f, Instrument::celesta,  0.24f);
    b.n(116.5f, 4.0f, Cs6, 0.22f, Instrument::celesta,  0.0f);

    return b.finish();
}

// ============================================================================
// TRACK 5: "Where Clouds Touch the Pines" (G Major / E Minor, 4/4, ~60 BPM)
// Snowy peaks, pine ridges, glaciers & vast sky vistas — Mice-on-Venus warmth (~2:24)
// ============================================================================
inline ScorePiece compose_snowfall_peaks() {
    using namespace pitch;
    ScoreBuilder b;
    b.p.id = MusicTrack::snowfall_peaks;
    b.p.slug = "snowfall_peaks";
    b.p.title = "Where Clouds Touch the Pines";
    b.p.base_bpm = 60.0f;
    b.p.total_beats = 136.0f; // 34 bars of 4/4
    b.p.tail_seconds = 6.8f;
    b.p.hall_wet = 0.37f;

    b.tempo(0.0f,   58.0f);
    b.tempo(16.0f,  61.0f);
    b.tempo(64.0f,  63.0f);
    b.tempo(104.0f, 58.0f);
    b.tempo(128.0f, 48.0f);
    b.tempo(136.0f, 42.0f);

    // --- INTRO (Bars 1..4, beats 0..16): Crisp alpine open fifths & tenths ---
    b.ped(0.0f, 4.0f);
    b.roll(0.0f, 3.8f, {G2, D3, B3, A4}, 0.35f, 0.07f);
    b.n(2.0f, 1.8f, B4, 0.40f);
    b.n(3.0f, 1.2f, D5, 0.42f);

    b.ped(4.0f, 8.0f);
    b.roll(4.0f, 3.8f, {Fs2, D3, A3,Fs4}, 0.35f, 0.07f);
    b.n(6.0f, 1.8f, A4, 0.40f);
    b.n(7.0f, 1.2f, B4, 0.41f);

    b.ped(8.0f, 12.0f);
    b.roll(8.0f, 3.8f, {E2, B2, G3, Fs4}, 0.36f, 0.07f);
    b.n(10.0f, 1.8f, G4, 0.41f);
    b.n(11.0f, 1.2f, B4, 0.43f);

    b.ped(12.0f, 16.0f);
    b.roll(12.0f, 3.8f, {C2, G2, E3, D4,Fs4}, 0.36f, 0.07f); // Cmaj9(#11)
    b.n(14.0f, 2.0f, A4, 0.40f);

    // --- SECTION A (Bars 5..12, beats 16..48): Noble Horizon Theme ---
    // Bar 5 (16): Gmaj9
    b.lh_flow4(16.0f, G2, D3, B3, A3, 0.38f);
    b.n(16.0f, 1.5f, D5, 0.56f);
    b.n(17.5f, 0.5f, E5, 0.54f);
    b.n(18.0f, 1.5f, A5, 0.64f);
    b.n(19.5f, 0.6f, G5, 0.56f);

    // Bar 6 (20): Dadd9/F#
    b.lh_flow4(20.0f, Fs2, D3, A3, E4, 0.37f);
    b.n(20.0f, 1.5f,Fs5, 0.58f);
    b.n(21.5f, 0.5f, D5, 0.51f);
    b.n(22.0f, 2.0f, A4, 0.50f);

    // Bar 7 (24): Em11
    b.lh_flow4(24.0f, E2, B2, G3, D4, 0.39f);
    b.n(24.0f, 1.0f, B4, 0.54f);
    b.n(25.0f, 1.0f, E5, 0.59f);
    b.n(26.0f, 1.5f, G5, 0.64f);
    b.n(27.5f, 0.6f,Fs5, 0.56f);

    // Bar 8 (28): Cmaj9
    b.lh_flow4(28.0f, C2, G2, E3, B3, 0.38f);
    b.n(28.0f, 2.0f, E5, 0.58f);
    b.n(30.0f, 2.0f, D5, 0.53f);

    // Bar 9 (32): G/B
    b.lh_flow4(32.0f, B1, G2, D3, G3, 0.38f);
    b.n(32.0f, 1.0f, D5, 0.55f);
    b.n(33.0f, 1.0f, G5, 0.62f);
    b.n(34.0f, 1.5f,Fs5, 0.58f);
    b.n(35.5f, 0.6f, D5, 0.52f);

    // Bar 10 (36): Cmaj9
    b.lh_flow4(36.0f, C2, G2, E3, D4, 0.39f);
    b.n(36.0f, 1.5f, E5, 0.59f);
    b.n(37.5f, 0.5f, G5, 0.61f);
    b.n(38.0f, 2.0f, B5, 0.66f);

    // Bar 11 (40): Cm6 (Heart-melting minor iv: C - G - A - Eb!)
    b.lh_flow4(40.0f, C2, G2, Eb3, A3, 0.40f);
    b.roll(40.0f, 1.5f, {C5, A5}, 0.65f, 0.045f);
    b.n(41.5f, 0.5f, G5,  0.58f);
    b.n(42.0f, 1.0f, Eb5, 0.58f);
    b.n(43.0f, 1.0f, D5,  0.53f);

    // Bar 12 (44): Gadd9
    b.lh_flow4(44.0f, G2, D3, A3, B3, 0.37f);
    b.n(44.0f, 3.6f, B4, 0.53f);
    b.n(45.5f, 2.2f, D5, 0.34f, Instrument::harp_harm, 0.24f);
    b.n(46.5f, 2.0f, A5, 0.32f, Instrument::harp_harm, -0.22f);

    // --- SECTION B (Bars 13..24, beats 48..96): Full Orchestral Pad Chorale Above the Clouds ---
    b.pad(48.0f, 7.6f, {E2, B2, G3, D4},  0.48f); // Em7
    b.pad(56.0f, 7.6f, {C2, G2, E3, B3},  0.50f); // Cmaj7
    b.pad(64.0f, 7.6f, {G1, D2, B2, G3},  0.52f); // G
    b.pad(72.0f, 7.6f, {D2, A2, Fs3, C4}, 0.48f); // D7sus/D9
    b.pad(80.0f, 7.6f, {C2, G2, E3, B3},  0.52f); // Cmaj9
    b.pad(88.0f, 7.6f, {C2, G2, Eb3, A3}, 0.50f); // Cm6 -> D9sus4

    // Bars 13..14 (48..56): Em9 -> Bm7/D
    b.lh_flow4(48.0f, E2, B2, G3,Fs4, 0.41f);
    b.n(48.0f, 1.0f,Fs5, 0.60f);
    b.n(49.0f, 1.0f, G5, 0.63f);
    b.n(50.0f, 2.0f, B5, 0.69f);
    b.lh_flow4(52.0f, D2, B2,Fs3, A3, 0.40f);
    b.n(52.0f, 2.0f, A5, 0.64f);
    b.n(54.0f, 2.0f,Fs5, 0.58f);

    // Bars 15..16 (56..64): Cmaj9 -> G/B
    b.lh_flow4(56.0f, C2, G2, E3, D4, 0.42f);
    b.roll(56.0f, 1.5f, {B4, G5}, 0.66f, 0.04f);
    b.n(57.5f, 0.5f, A5, 0.64f);
    b.n(58.0f, 2.0f, B5, 0.70f);
    b.lh_flow4(60.0f, B1, G2, D3, G3, 0.40f);
    b.n(60.0f, 2.0f, D5, 0.58f);
    b.n(62.0f, 2.0f, G5, 0.62f);

    // Bars 17..18 (64..72): Gmaj9 -> Em11 (Summit Climax — D6!)
    b.lh_flow4(64.0f, G1, D2, B2, A3, 0.44f);
    b.roll(64.0f, 1.5f, {B4, B5}, 0.72f, 0.04f);
    b.n(65.5f, 0.5f, C6, 0.70f);
    b.roll(66.0f, 2.0f, {D5, D6}, 0.76f, 0.04f);
    b.n(66.0f, 2.5f, D6, 0.35f, Instrument::celesta, 0.25f);

    b.lh_flow4(68.0f, E2, B2, G3, D4, 0.42f);
    b.roll(68.0f, 2.0f, {B4, B5}, 0.69f, 0.04f);
    b.n(70.0f, 1.0f, A5, 0.63f);
    b.n(71.0f, 1.0f, G5, 0.60f);

    // Bars 19..20 (72..80): Am11 -> D9sus4
    b.lh_flow4(72.0f, A1, E2, C3, G3, 0.42f);
    b.roll(72.0f, 2.0f, {C5, A5}, 0.66f, 0.04f);
    b.n(74.0f, 1.0f, G5, 0.60f);
    b.n(75.0f, 1.0f, E5, 0.57f);

    b.lh_flow4(76.0f, D2, A2, G3, C4, 0.40f);
    b.roll(76.0f, 2.0f, {A4,Fs5}, 0.62f, 0.045f);
    b.n(78.0f, 2.0f, D5, 0.56f);

    // Bars 21..24 (80..96): Cmaj9 -> Cm6 -> G/D -> D9sus4
    b.lh_flow4(80.0f, C2, G2, E3, B3, 0.42f);
    b.n(80.0f, 1.5f, E5, 0.62f);
    b.n(81.5f, 0.5f, G5, 0.63f);
    b.n(82.0f, 2.0f, B5, 0.68f);

    b.lh_flow4(84.0f, G1, D2, B2, G3, 0.40f);
    b.n(84.0f, 2.0f, A5, 0.62f);
    b.n(86.0f, 2.0f, G5, 0.58f);

    b.lh_flow4(88.0f, C2, G2, Eb3, A3, 0.41f); // Cm6
    b.roll(88.0f, 2.0f, {C5, A5}, 0.65f, 0.045f);
    b.n(90.0f, 1.0f, G5,  0.58f);
    b.n(91.0f, 1.0f, Eb5, 0.56f);

    b.lh_flow4(92.0f, D2, A2, C3, G3, 0.38f);
    b.roll(92.0f, 3.8f, {G4, A4, D5}, 0.54f, 0.06f);

    // --- REPRISE & SNOWFLAKE CODA (Bars 25..34, beats 96..136, mp -> ppp) ---
    b.pad(96.0f,  19.5f, {G2, D3, B3}, 0.34f);
    b.pad(116.0f, 19.5f, {G2, D3, A3, B3}, 0.30f);

    b.ped(96.0f, 100.0f);
    b.roll(96.0f, 3.8f, {G3, D4, A4}, 0.36f, 0.06f);
    b.n(96.2f, 1.5f, D5, 0.48f);
    b.n(97.5f, 0.5f, E5, 0.46f);
    b.n(98.0f, 2.0f, A5, 0.52f);
    b.n(98.0f, 2.2f, A5, 0.28f, Instrument::celesta, 0.26f);

    b.ped(100.0f, 104.0f);
    b.roll(100.0f, 3.8f, {Fs3, D4, A4}, 0.35f, 0.06f);
    b.n(100.2f, 2.0f,Fs5, 0.48f);
    b.n(102.0f, 1.8f, D5, 0.44f);

    b.ped(104.0f, 108.0f);
    b.roll(104.0f, 3.8f, {E3, B3, G4}, 0.35f, 0.06f);
    b.n(104.2f, 2.0f, G5, 0.49f);
    b.n(106.0f, 1.8f,Fs5, 0.45f);
    b.n(106.0f, 2.2f, B5, 0.27f, Instrument::celesta, -0.24f);

    b.ped(108.0f, 112.0f);
    b.roll(108.0f, 3.8f, {C3, G3, E4, B4}, 0.35f, 0.06f);
    b.n(108.2f, 3.5f, E5, 0.46f);

    b.ped(112.0f, 116.0f);
    b.roll(112.0f, 3.8f, {C3, G3, D4,Fs4}, 0.34f, 0.07f); // Cmaj9(#11)
    b.n(113.5f, 2.2f, A5, 0.34f, Instrument::harp_harm, 0.22f);

    b.ped(116.0f, 120.0f);
    b.roll(116.0f, 3.8f, {G2, D3, B3, A4}, 0.34f, 0.07f);
    b.n(117.5f, 2.2f, G5, 0.33f, Instrument::harp_harm, -0.22f);

    b.ped(120.0f, 124.0f);
    b.roll(120.0f, 3.8f, {C2, G2, Eb3, A3, D4}, 0.34f, 0.07f); // Cm6(9)
    b.n(121.0f, 2.5f, G4, 0.40f);

    b.ped(124.0f, 128.0f);
    b.roll(124.0f, 3.8f, {G2, D3, A3, B3, D4}, 0.33f, 0.07f);
    b.n(126.0f, 2.2f, A5, 0.27f, Instrument::celesta, -0.20f);

    // Bars 33..34 (128..136): Final crystalline Gadd9 snowflake chord
    b.ped(128.0f, 136.0f);
    b.roll(128.0f, 8.0f, {G1, D2, D3, A3, B3, G4, A4, D5, G5}, 0.37f, 0.09f);
    b.n(131.0f, 4.5f, B5, 0.25f, Instrument::celesta, 0.24f);
    b.n(133.0f, 4.0f, D6, 0.22f, Instrument::celesta, -0.18f);

    return b.finish();
}

inline std::array<ScorePiece, music_track_count> build_voxgie_soundtrack() {
    return {
        compose_morning_meadows(),
        compose_wooden_hearth(),
        compose_starlight_valley(),
        compose_crystal_caverns(),
        compose_snowfall_peaks()
    };
}

} // namespace voxgie::music
