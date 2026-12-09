#include "voxgie/assets.hpp"
#include "materials.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <sstream>

namespace voxgie {
namespace {

std::uint32_t read_be32(const std::uint8_t* p) noexcept {
    return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) |
           (std::uint32_t(p[2]) << 8) | std::uint32_t(p[3]);
}

struct HuffTable {
    std::array<int, 16> counts{};
    std::array<int, 320> symbols{};
    int max_bits = 0;

    bool build(const int* lengths, int num_syms) noexcept {
        counts.fill(0);
        symbols.fill(0);
        max_bits = 0;
        for (int i = 0; i < num_syms; ++i) {
            const int len = lengths[i];
            if (len < 0 || len > 15) return false;
            if (len > 0) {
                ++counts[std::size_t(len)];
                if (len > max_bits) max_bits = len;
            }
        }
        int left = 1;
        for (int bits = 1; bits <= 15; ++bits) {
            left <<= 1;
            left -= counts[std::size_t(bits)];
            if (left < 0) return false;
        }
        std::array<int, 16> offs{};
        int sum = 0;
        for (int bits = 1; bits < 15; ++bits) {
            offs[std::size_t(bits)] = sum;
            sum += counts[std::size_t(bits)];
        }
        offs[15] = sum;
        for (int sym = 0; sym < num_syms; ++sym) {
            const int len = lengths[sym];
            if (len != 0) {
                const int idx = offs[std::size_t(len)]++;
                if (idx < 0 || idx >= int(symbols.size())) return false;
                symbols[std::size_t(idx)] = sym;
            }
        }
        return true;
    }
};

struct BitReader {
    const std::uint8_t* data = nullptr;
    std::size_t size = 0;
    std::size_t byte_pos = 0;
    std::uint32_t bit_buf = 0;
    int bit_cnt = 0;

    bool ensure(int n) noexcept {
        while (bit_cnt < n) {
            if (byte_pos >= size) return false;
            bit_buf |= std::uint32_t(data[byte_pos++]) << bit_cnt;
            bit_cnt += 8;
        }
        return true;
    }

    bool read_bits(int n, std::uint32_t& out) noexcept {
        if (n == 0) { out = 0; return true; }
        if (!ensure(n)) return false;
        out = bit_buf & ((1u << n) - 1u);
        bit_buf >>= n;
        bit_cnt -= n;
        return true;
    }

    void align_byte() noexcept {
        bit_buf = 0;
        bit_cnt = 0;
    }

    bool decode(const HuffTable& h, int& out_sym) noexcept {
        int code = 0;
        int first = 0;
        int index = 0;
        for (int len = 1; len <= h.max_bits; ++len) {
            std::uint32_t bit = 0;
            if (!read_bits(1, bit)) return false;
            code |= int(bit);
            const int cnt = h.counts[std::size_t(len)];
            if (code - cnt < first) {
                out_sym = h.symbols[std::size_t(index + (code - first))];
                return true;
            }
            index += cnt;
            first += cnt;
            first <<= 1;
            code <<= 1;
        }
        return false;
    }
};

bool inflate_zlib(const std::vector<std::uint8_t>& zdata,
                  std::size_t expected_size,
                  std::vector<std::uint8_t>& out) noexcept {
    if (zdata.size() < 6) return false;
    const std::uint8_t cmf = zdata[0];
    const std::uint8_t flg = zdata[1];
    if ((cmf & 0x0Fu) != 8u || ((cmf >> 4) > 7u)) return false;
    if (((std::uint32_t(cmf) * 256u + std::uint32_t(flg)) % 31u) != 0u) return false;
    if ((flg & 0x20u) != 0u) return false; // preset dictionary not used in PNG

    out.clear();
    out.reserve(expected_size);
    const std::size_t max_out = std::max<std::size_t>(expected_size + 64u, 64u * 1024u * 1024u);

    BitReader br{zdata.data() + 2, zdata.size() - 6, 0, 0, 0};

    static constexpr int len_base[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static constexpr int len_extra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static constexpr int dist_base[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
        1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static constexpr int dist_extra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static constexpr int cl_order[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    std::uint32_t bfinal = 0;
    do {
        std::uint32_t btype = 0;
        if (!br.read_bits(1, bfinal) || !br.read_bits(2, btype)) return false;
        if (btype == 0u) {
            br.align_byte();
            if (br.byte_pos + 4 > br.size) return false;
            const std::uint16_t len = std::uint16_t(br.data[br.byte_pos]) |
                                      (std::uint16_t(br.data[br.byte_pos + 1]) << 8);
            const std::uint16_t nlen = std::uint16_t(br.data[br.byte_pos + 2]) |
                                       (std::uint16_t(br.data[br.byte_pos + 3]) << 8);
            br.byte_pos += 4;
            if ((len ^ 0xFFFFu) != nlen) return false;
            if (br.byte_pos + len > br.size || out.size() + len > max_out) return false;
            out.insert(out.end(), br.data + br.byte_pos, br.data + br.byte_pos + len);
            br.byte_pos += len;
        } else if (btype == 1u || btype == 2u) {
            HuffTable litlen_tab{}, dist_tab{};
            if (btype == 1u) {
                std::array<int, 288> ll{};
                for (int i = 0; i <= 143; ++i) ll[std::size_t(i)] = 8;
                for (int i = 144; i <= 255; ++i) ll[std::size_t(i)] = 9;
                for (int i = 256; i <= 279; ++i) ll[std::size_t(i)] = 7;
                for (int i = 280; i <= 287; ++i) ll[std::size_t(i)] = 8;
                std::array<int, 32> dl{};
                dl.fill(5);
                if (!litlen_tab.build(ll.data(), 288) || !dist_tab.build(dl.data(), 32)) return false;
            } else {
                std::uint32_t hlit = 0, hdist = 0, hclen = 0;
                if (!br.read_bits(5, hlit) || !br.read_bits(5, hdist) || !br.read_bits(4, hclen)) return false;
                hlit += 257u;
                hdist += 1u;
                hclen += 4u;
                if (hlit > 286u || hdist > 30u) return false;
                std::array<int, 19> cl_lens{};
                for (std::uint32_t i = 0; i < hclen; ++i) {
                    std::uint32_t v = 0;
                    if (!br.read_bits(3, v)) return false;
                    cl_lens[std::size_t(cl_order[i])] = int(v);
                }
                HuffTable cl_tab{};
                if (!cl_tab.build(cl_lens.data(), 19)) return false;
                std::array<int, 320> lens{};
                const int total = int(hlit + hdist);
                int idx = 0;
                while (idx < total) {
                    int sym = 0;
                    if (!br.decode(cl_tab, sym)) return false;
                    if (sym < 16) {
                        lens[std::size_t(idx++)] = sym;
                    } else if (sym == 16) {
                        if (idx == 0) return false;
                        std::uint32_t rep = 0;
                        if (!br.read_bits(2, rep)) return false;
                        const int prev = lens[std::size_t(idx - 1)];
                        for (std::uint32_t r = 0; r < rep + 3u; ++r) {
                            if (idx >= total) return false;
                            lens[std::size_t(idx++)] = prev;
                        }
                    } else if (sym == 17 || sym == 18) {
                        std::uint32_t rep = 0;
                        if (!br.read_bits(sym == 17 ? 3 : 7, rep)) return false;
                        const std::uint32_t count = rep + (sym == 17 ? 3u : 11u);
                        for (std::uint32_t r = 0; r < count; ++r) {
                            if (idx >= total) return false;
                            lens[std::size_t(idx++)] = 0;
                        }
                    } else {
                        return false;
                    }
                }
                if (!litlen_tab.build(lens.data(), int(hlit)) ||
                    !dist_tab.build(lens.data() + hlit, int(hdist))) {
                    return false;
                }
            }

            while (true) {
                int sym = 0;
                if (!br.decode(litlen_tab, sym)) return false;
                if (sym < 256) {
                    if (out.size() >= max_out) return false;
                    out.push_back(static_cast<std::uint8_t>(sym));
                } else if (sym == 256) {
                    break;
                } else if (sym <= 285) {
                    const int li = sym - 257;
                    std::uint32_t eb = 0;
                    if (!br.read_bits(len_extra[li], eb)) return false;
                    const std::size_t length = std::size_t(len_base[li]) + eb;
                    int dsym = 0;
                    if (!br.decode(dist_tab, dsym) || dsym < 0 || dsym >= 30) return false;
                    std::uint32_t deb = 0;
                    if (!br.read_bits(dist_extra[dsym], deb)) return false;
                    const std::size_t dist = std::size_t(dist_base[dsym]) + deb;
                    if (dist == 0 || dist > out.size() || out.size() + length > max_out) return false;
                    for (std::size_t k = 0; k < length; ++k) {
                        out.push_back(out[out.size() - dist]);
                    }
                } else {
                    return false;
                }
            }
        } else {
            return false;
        }
    } while (bfinal == 0u);

    return out.size() == expected_size;
}

std::uint8_t paeth(int a, int b, int c) noexcept {
    const int p = a + b - c;
    const int pa = std::abs(p - a);
    const int pb = std::abs(p - b);
    const int pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return static_cast<std::uint8_t>(a);
    if (pb <= pc) return static_cast<std::uint8_t>(b);
    return static_cast<std::uint8_t>(c);
}

std::string trim_copy(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r')) sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
    return std::string(sv);
}

} // namespace

bool load_png_rgba(const std::filesystem::path& path, RgbaImage& out) noexcept {
    try {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in) return false;
        const auto fsize = in.tellg();
        if (fsize < 33 || fsize > 32 * 1024 * 1024) return false;
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(fsize));
        in.seekg(0);
        in.read(reinterpret_cast<char*>(bytes.data()), fsize);
        if (!in) return false;

        static constexpr std::uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
        if (std::memcmp(bytes.data(), sig, 8) != 0) return false;

        std::uint32_t width = 0, height = 0;
        std::uint8_t bit_depth = 0, color_type = 0, interlace = 0;
        bool have_ihdr = false;
        std::array<std::uint8_t, 256 * 3> plte{};
        std::size_t plte_entries = 0;
        std::array<std::uint8_t, 256> trns_alpha{};
        trns_alpha.fill(255);
        int trns_gray = -1;
        int trns_r = -1, trns_g = -1, trns_b = -1;
        std::vector<std::uint8_t> idat;

        std::size_t pos = 8;
        while (pos + 12 <= bytes.size()) {
            const std::uint32_t len = read_be32(bytes.data() + pos);
            const char* type = reinterpret_cast<const char*>(bytes.data() + pos + 4);
            pos += 8;
            if (len > bytes.size() - pos - 4) return false;
            const std::uint8_t* cdata = bytes.data() + pos;
            if (std::memcmp(type, "IHDR", 4) == 0) {
                if (len != 13) return false;
                width = read_be32(cdata);
                height = read_be32(cdata + 4);
                bit_depth = cdata[8];
                color_type = cdata[9];
                const std::uint8_t comp = cdata[10];
                const std::uint8_t filt = cdata[11];
                interlace = cdata[12];
                if (width == 0 || height == 0 || width > 4096 || height > 4096) return false;
                if (bit_depth != 8 || comp != 0 || filt != 0 || interlace != 0) return false;
                if (!(color_type == 0 || color_type == 2 || color_type == 3 || color_type == 4 || color_type == 6))
                    return false;
                have_ihdr = true;
            } else if (std::memcmp(type, "PLTE", 4) == 0) {
                if (len % 3 != 0 || len > 768) return false;
                plte_entries = len / 3;
                std::memcpy(plte.data(), cdata, len);
            } else if (std::memcmp(type, "tRNS", 4) == 0) {
                if (color_type == 3) {
                    const std::size_t n = std::min<std::size_t>(len, 256);
                    std::memcpy(trns_alpha.data(), cdata, n);
                } else if (color_type == 0 && len >= 2) {
                    trns_gray = cdata[1];
                } else if (color_type == 2 && len >= 6) {
                    trns_r = cdata[1];
                    trns_g = cdata[3];
                    trns_b = cdata[5];
                }
            } else if (std::memcmp(type, "IDAT", 4) == 0) {
                idat.insert(idat.end(), cdata, cdata + len);
            } else if (std::memcmp(type, "IEND", 4) == 0) {
                break;
            }
            pos += std::size_t(len) + 4u;
        }
        if (!have_ihdr || idat.empty()) return false;
        if (color_type == 3 && plte_entries == 0) return false;

        const std::size_t bpp = (color_type == 6) ? 4 :
                                (color_type == 2) ? 3 :
                                (color_type == 4) ? 2 : 1;
        const std::size_t stride = std::size_t(width) * bpp;
        const std::size_t raw_size = std::size_t(height) * (1u + stride);
        std::vector<std::uint8_t> raw;
        if (!inflate_zlib(idat, raw_size, raw)) return false;

        std::vector<std::uint8_t> recon(std::size_t(height) * stride, 0);
        for (std::uint32_t y = 0; y < height; ++y) {
            const std::uint8_t ftype = raw[std::size_t(y) * (1u + stride)];
            const std::uint8_t* src = raw.data() + std::size_t(y) * (1u + stride) + 1u;
            std::uint8_t* dst = recon.data() + std::size_t(y) * stride;
            const std::uint8_t* prev = (y > 0) ? (dst - stride) : nullptr;
            for (std::size_t x = 0; x < stride; ++x) {
                const int a = (x >= bpp) ? dst[x - bpp] : 0;
                const int b = prev ? prev[x] : 0;
                const int c = (prev && x >= bpp) ? prev[x - bpp] : 0;
                switch (ftype) {
                    case 0: dst[x] = src[x]; break;
                    case 1: dst[x] = static_cast<std::uint8_t>(src[x] + a); break;
                    case 2: dst[x] = static_cast<std::uint8_t>(src[x] + b); break;
                    case 3: dst[x] = static_cast<std::uint8_t>(src[x] + ((a + b) >> 1)); break;
                    case 4: dst[x] = static_cast<std::uint8_t>(src[x] + paeth(a, b, c)); break;
                    default: return false;
                }
            }
        }

        out.width = width;
        out.height = height;
        out.pixels.resize(std::size_t(width) * std::size_t(height) * 4u);
        const std::size_t total_px = std::size_t(width) * std::size_t(height);
        for (std::size_t i = 0; i < total_px; ++i) {
            std::uint8_t r = 0, g = 0, b = 0, a = 255;
            if (color_type == 6) {
                r = recon[i * 4 + 0]; g = recon[i * 4 + 1]; b = recon[i * 4 + 2]; a = recon[i * 4 + 3];
            } else if (color_type == 2) {
                r = recon[i * 3 + 0]; g = recon[i * 3 + 1]; b = recon[i * 3 + 2];
                if (int(r) == trns_r && int(g) == trns_g && int(b) == trns_b) a = 0;
            } else if (color_type == 0) {
                r = g = b = recon[i];
                if (int(r) == trns_gray) a = 0;
            } else if (color_type == 4) {
                r = g = b = recon[i * 2 + 0];
                a = recon[i * 2 + 1];
            } else if (color_type == 3) {
                const std::size_t idx = recon[i];
                if (idx >= plte_entries) return false;
                r = plte[idx * 3 + 0]; g = plte[idx * 3 + 1]; b = plte[idx * 3 + 2];
                a = trns_alpha[idx];
            }
            out.pixels[i * 4 + 0] = r;
            out.pixels[i * 4 + 1] = g;
            out.pixels[i * 4 + 2] = b;
            out.pixels[i * 4 + 3] = a;
        }
        return true;
    } catch (...) {
        return false;
    }
}

AssetPaths AssetPaths::discover(std::string_view argv0) {
    AssetPaths out;
    std::error_code ec;
    std::vector<std::filesystem::path> roots;
    const auto cwd = std::filesystem::current_path(ec);
    if (!ec && !cwd.empty()) {
        roots.push_back(cwd);
        if (cwd.has_parent_path()) roots.push_back(cwd.parent_path());
    }
    if (!argv0.empty()) {
        const auto exe = std::filesystem::weakly_canonical(std::filesystem::path(argv0), ec);
        const auto exe_dir = (!ec && !exe.empty()) ? exe.parent_path() : std::filesystem::path(argv0).parent_path();
        if (!exe_dir.empty()) {
            roots.push_back(exe_dir);
            if (exe_dir.has_parent_path()) roots.push_back(exe_dir.parent_path());
        }
    }
    for (const auto& r : roots) {
        if (out.assets_dir.empty() && std::filesystem::is_directory(r / "assets", ec)) {
            out.assets_dir = r / "assets";
        }
        if (out.resourcepacks_dir.empty() && std::filesystem::is_directory(r / "resourcepacks", ec)) {
            out.resourcepacks_dir = r / "resourcepacks";
        }
    }
    if (out.resourcepacks_dir.empty() && !out.assets_dir.empty()) {
        out.resourcepacks_dir = out.assets_dir.parent_path() / "resourcepacks";
    }
    return out;
}

std::filesystem::path AssetPaths::resolve_pack_dir(std::string_view pack_id) const {
    if (pack_id.empty() || pack_id == "default" || resourcepacks_dir.empty()) return {};
    for (char c : pack_id) {
        if (c == '/' || c == '\\' || c == ':') return {};
    }
    if (pack_id == "." || pack_id == "..") return {};
    std::error_code ec;
    const auto candidate = resourcepacks_dir / std::string(pack_id);
    return std::filesystem::is_directory(candidate, ec) ? candidate : std::filesystem::path{};
}

std::vector<ResourcePackInfo> discover_resource_packs(const std::filesystem::path& resourcepacks_dir) {
    std::vector<ResourcePackInfo> packs;
    packs.push_back({"", "BUILT-IN + ASSETS", "0.0.8", "Default VoxGie assets", {}});
    std::error_code ec;
    if (resourcepacks_dir.empty() || !std::filesystem::is_directory(resourcepacks_dir, ec)) return packs;

    std::vector<std::filesystem::path> dirs;
    for (const auto& entry : std::filesystem::directory_iterator(resourcepacks_dir, ec)) {
        if (entry.is_directory(ec)) dirs.push_back(entry.path());
    }
    std::sort(dirs.begin(), dirs.end());
    for (const auto& dir : dirs) {
        ResourcePackInfo info;
        info.id = dir.filename().string();
        info.name = info.id;
        info.root_dir = dir;
        std::ifstream cfg(dir / "pack.cfg");
        std::string line;
        while (cfg && std::getline(cfg, line)) {
            const auto s = trim_copy(line);
            if (s.empty() || s.front() == '#') continue;
            const auto eq = s.find('=');
            if (eq == std::string::npos) continue;
            const auto k = trim_copy(std::string_view(s).substr(0, eq));
            const auto v = trim_copy(std::string_view(s).substr(eq + 1));
            if (k == "name" && !v.empty()) info.name = v;
            else if (k == "version") info.version = v;
            else if (k == "description") info.description = v;
        }
        packs.push_back(std::move(info));
    }
    return packs;
}

MaterialAtlas::MaterialAtlas() {
    reset_to_builtin();
}

std::vector<MaterialDescriptor> MaterialAtlas::default_descriptors() {
    return {
        {1,  0,  "grass",         "grass.png"},
        {2,  1,  "dirt",          "dirt.png"},
        {3,  2,  "stone",         "stone.png"},
        {4,  3,  "sand",          "sand.png"},
        {5,  4,  "gravel",        "gravel.png"},
        {6,  5,  "oak_bark",      "bark.png"},
        {7,  6,  "oak_wood",      "wood.png"},
        {8,  7,  "oak_leaves",    "leaves.png"},
        {9,  8,  "spruce_bark",   "spruce_bark.png"},
        {10, 9,  "spruce_wood",   "spruce_wood.png"},
        {11, 10, "spruce_leaves", "spruce_leaves.png"},
        {12, 11, "pine_bark",     "pine_bark.png"},
        {13, 12, "pine_wood",     "pine_wood.png"},
        {14, 13, "pine_leaves",   "pine_leaves.png"},
        {15, 14, "birch_bark",    "birch_bark.png"},
        {16, 15, "birch_wood",    "birch_wood.png"},
        {17, 16, "birch_leaves",  "birch_leaves.png"},
        {18, 17, "maple_bark",    "maple_bark.png"},
        {19, 18, "maple_wood",    "maple_wood.png"},
        {20, 19, "maple_leaves",  "maple_leaves.png"},
        {21, 20, "snow",          "snow.png"},
        {22, 21, "red_lamp",      "red_lamp.png"},
        {23, 22, "green_lamp",    "green_lamp.png"},
        {24, 23, "blue_lamp",     "blue_lamp.png"},
        {25, 24, "water",         "water.png"},
        {26, 25, "clay",          "clay.png"},
        {27, 26, "silt",          "silt.png"},
        {28, 27, "peat",          "peat.png"},
        {29, 28, "moss",          "moss.png"},
        {30, 29, "podzol",        "podzol.png"},
        {31, 30, "limestone",     "limestone.png"},
        {32, 31, "sandstone",     "sandstone.png"},
        {33, 32, "terracotta",    "terracotta.png"},
        {34, 33, "slate",         "slate.png"},
        {35, 34, "granite",                 "granite.png"},
        {36, 35, "basalt",                  "basalt.png"},
        {37, 36, "ice",                     "ice.png"},
        {38, 37, "willow_bark",             "willow_bark.png"},
        {39, 38, "willow_wood",             "willow_wood.png"},
        {40, 39, "willow_leaves",           "willow_leaves.png"},
        {41, 40, "acacia_bark",             "acacia_bark.png"},
        {42, 41, "acacia_wood",             "acacia_wood.png"},
        {43, 42, "acacia_leaves",           "acacia_leaves.png"},
        {44, 43, "redwood_bark",            "redwood_bark.png"},
        {45, 44, "redwood_wood",            "redwood_wood.png"},
        {46, 45, "redwood_leaves",          "redwood_leaves.png"},
        {47, 46, "cherry_bark",             "cherry_bark.png"},
        {48, 47, "cherry_wood",             "cherry_wood.png"},
        {49, 48, "cherry_leaves",           "cherry_leaves.png"},
        {50, 49, "jungle_bark",             "jungle_bark.png"},
        {51, 50, "jungle_wood",             "jungle_wood.png"},
        {52, 51, "jungle_leaves",           "jungle_leaves.png"},
        {53, 52, "larch_leaves",            "larch_leaves.png"},
        {54, 53, "dead_bark",               "dead_bark.png"},
        {55, 54, "dead_wood",               "dead_wood.png"},
        {56, 55, "bush_leaves",             "bush_leaves.png"},
        {57, 56, "flowering_bush_leaves",   "flowering_bush_leaves.png"},
        {58, 57, "berry_bush_leaves",       "berry_bush_leaves.png"},
        {59, 58, "dry_grass",               "dry_grass.png"},
        {60, 59, "red_sand",                "red_sand.png"},
        {61, 60, "loam",                    "loam.png"},
        {62, 61, "tuff",                    "tuff.png"},
        {63, 62, "obsidian",                "obsidian.png"},
    };
}

bool MaterialAtlas::parse_materials_manifest(const std::filesystem::path& cfg_path,
                                             std::vector<MaterialDescriptor>& out) {
    std::ifstream in(cfg_path);
    if (!in) return false;
    std::vector<MaterialDescriptor> parsed;
    std::string line;
    while (std::getline(in, line)) {
        const auto s = trim_copy(line);
        if (s.empty() || s.front() == '#') continue;
        std::istringstream iss(s);
        int id = 0, layer = 0;
        std::string slug, tex;
        if (!(iss >> id >> layer >> slug >> tex)) continue;
        if (id < 1 || id > int(max_voxel_id_limit) || layer < 0 || layer >= int(kMaxLayers)) continue;
        parsed.push_back({static_cast<Voxel>(id), static_cast<std::uint16_t>(layer), slug, tex});
    }
    if (parsed.empty()) return false;
    // Merge/override on top of existing descriptors so base materials 1..63 stay intact
    // even when a pack or mod manifest only appends new voxel IDs (e.g. 64..500)!
    std::vector<MaterialDescriptor> merged = out.empty() ? default_descriptors() : out;
    for (const auto& item : parsed) {
        auto it = std::find_if(merged.begin(), merged.end(), [&](const MaterialDescriptor& d) {
            return d.id == item.id;
        });
        if (it != merged.end()) *it = item;
        else merged.push_back(item);
    }
    std::sort(merged.begin(), merged.end(), [](const MaterialDescriptor& a, const MaterialDescriptor& b) {
        return a.id < b.id;
    });
    out = std::move(merged);
    return true;
}

void MaterialAtlas::rebuild_lookup_and_storage() {
    std::size_t needed_layers = kDefaultLayers;
    Voxel highest_id = max_material;
    for (const auto& d : descriptors_) {
        if (d.id > highest_id && d.id <= max_voxel_id_limit) highest_id = d.id;
        if (std::size_t(d.layer) + 1u > needed_layers && std::size_t(d.layer) < kMaxLayers) {
            needed_layers = std::size_t(d.layer) + 1u;
        }
    }
    layers_ = needed_layers;
    max_id_ = highest_id;
    id_to_layer_.assign(std::size_t(max_id_) + 1u, 0u);
    for (std::size_t i = 1; i <= max_id_; ++i) {
        id_to_layer_[i] = static_cast<std::uint16_t>((i - 1u) < layers_ ? (i - 1u) : 2u);
    }
    for (const auto& d : descriptors_) {
        if (d.id >= 1 && d.id <= max_id_ && std::size_t(d.layer) < layers_) {
            id_to_layer_[d.id] = d.layer;
        }
    }
    pixels_.resize(layers_ * kLayerPixels);
    const std::size_t builtin_copy = std::min<std::size_t>(material_pixels.size(), pixels_.size());
    std::copy_n(material_pixels.begin(), builtin_copy, pixels_.begin());
    // Fill any extended layers (>= kDefaultLayers) with a clean procedural stone fallback until PNG loads
    for (std::size_t l = kDefaultLayers; l < layers_; ++l) {
        const std::uint32_t* stone_src = material_pixels.data() + 2u * kLayerPixels;
        std::uint32_t* dst = pixels_.data() + l * kLayerPixels;
        const std::uint32_t tint_r = 180u + std::uint32_t((l * 37u) % 70u);
        const std::uint32_t tint_g = 180u + std::uint32_t((l * 53u) % 70u);
        const std::uint32_t tint_b = 180u + std::uint32_t((l * 71u) % 70u);
        for (std::size_t p = 0; p < kLayerPixels; ++p) {
            const std::uint32_t sp = stone_src[p];
            const std::uint32_t r = std::min<std::uint32_t>(255u, ((sp & 0xFFu) * tint_r) >> 8);
            const std::uint32_t g = std::min<std::uint32_t>(255u, (((sp >> 8) & 0xFFu) * tint_g) >> 8);
            const std::uint32_t b = std::min<std::uint32_t>(255u, (((sp >> 16) & 0xFFu) * tint_b) >> 8);
            dst[p] = r | (g << 8) | (b << 16) | 0xFF000000u;
        }
    }
}

void MaterialAtlas::reset_to_builtin() {
    external_loaded_ = 0;
    pack_loaded_ = 0;
    descriptors_ = default_descriptors();
    rebuild_lookup_and_storage();
}

void MaterialAtlas::load(const std::filesystem::path& assets_dir,
                         const std::filesystem::path& pack_dir) {
    external_loaded_ = 0;
    pack_loaded_ = 0;
    descriptors_ = default_descriptors();
    if (!assets_dir.empty()) {
        (void)parse_materials_manifest(assets_dir / "materials" / "materials.cfg", descriptors_);
    }
    if (!pack_dir.empty()) {
        (void)parse_materials_manifest(pack_dir / "materials" / "materials.cfg", descriptors_);
    }
    rebuild_lookup_and_storage();
    if (max_id_ > runtime_max_material()) {
        set_runtime_max_material(max_id_);
    }

    auto apply_dir = [&](const std::filesystem::path& mat_dir, std::size_t& counter) {
        std::error_code ec;
        if (mat_dir.empty() || !std::filesystem::is_directory(mat_dir, ec)) return;
        for (const auto& d : descriptors_) {
            if (d.layer >= layers_) continue;
            RgbaImage img;
            if (load_png_rgba(mat_dir / d.texture_file, img) &&
                img.width == kLayerWidth && img.height == kLayerHeight &&
                img.pixels.size() == kLayerBytes) {
                std::uint32_t* dst = pixels_.data() + std::size_t(d.layer) * kLayerPixels;
                for (std::size_t i = 0; i < kLayerPixels; ++i) {
                    dst[i] = std::uint32_t(img.pixels[i * 4 + 0]) |
                             (std::uint32_t(img.pixels[i * 4 + 1]) << 8) |
                             (std::uint32_t(img.pixels[i * 4 + 2]) << 16) |
                             (std::uint32_t(img.pixels[i * 4 + 3]) << 24);
                }
                ++counter;
            }
        }
    };

    if (!assets_dir.empty()) apply_dir(assets_dir / "materials", external_loaded_);
    if (!pack_dir.empty()) apply_dir(pack_dir / "materials", pack_loaded_);
}

std::size_t MaterialAtlas::layer_for_material(Voxel mat) const noexcept {
    if (mat >= 1 && std::size_t(mat) < id_to_layer_.size()) {
        return id_to_layer_[std::size_t(mat)];
    }
    return 0;
}

const std::uint32_t* MaterialAtlas::layer_pixels(std::size_t layer) const noexcept {
    if (layer >= layers_) layer = 0;
    return pixels_.data() + layer * kLayerPixels;
}

} // namespace voxgie
