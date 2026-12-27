// Native Instruments NCW (lossless sample compression) decoder.
// Layout follows the reverse-engineered description in github.com/monomadic/ncw
// (FORMAT.md, MIT OR Apache-2.0). No code is copied; test fixtures from that project
// are used to check the output sample for sample.
#include "MeasurementEngine/AudioFile.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace sfim {
namespace {
constexpr uint32_t kBlock = 512;
constexpr size_t kHeader = 120;
uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }
} // namespace

bool isNcwFile(const std::string& path) {
    std::ifstream f(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
    unsigned char m[8]{};
    if (!f.read(reinterpret_cast<char*>(m), 8)) return false;
    static constexpr unsigned char a[8] = {0x01, 0xA8, 0x9E, 0xD6, 0x31, 0x01, 0, 0};
    static constexpr unsigned char b[8] = {0x01, 0xA8, 0x9E, 0xD6, 0x30, 0x01, 0, 0};
    return std::memcmp(m, a, 8) == 0 || std::memcmp(m, b, 8) == 0;
}

bool loadNcw(const std::string& path, AudioData& out, std::string& error) {
    const auto fail = [&](const char* what) { error = std::string("NCW: ") + what + ": " + path; return false; };
    if (!isNcwFile(path)) return fail("not an NCW file (or it is encrypted)");
    std::ifstream f(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary | std::ios::ate);
    if (!f) return fail("cannot open");
    const auto size = static_cast<long long>(f.tellg());
    if (size < static_cast<long long>(kHeader) || size > 1024LL * 1024 * 1024) return fail("bad file size");
    std::vector<uint8_t> d(static_cast<size_t>(size));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(d.data()), size)) return fail("read failed");

    const uint32_t channels = le16(&d[8]), bits = le16(&d[10]), rate = le32(&d[12]), frames = le32(&d[16]);
    const uint32_t tableAt = le32(&d[20]), dataAt = le32(&d[24]), dataSize = le32(&d[28]);
    if (channels < 1 || channels > 8) return fail("unsupported channel count");
    if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return fail("unsupported bit depth");
    if (rate < 1000 || rate > 768000 || frames == 0 || frames > 100'000'000u) return fail("unsupported rate or length");
    const uint32_t blocks = (frames + kBlock - 1) / kBlock;
    if (tableAt < kHeader || dataAt < tableAt || dataAt - tableAt != (uint64_t(blocks) + 1) * 4
        || uint64_t(dataAt) + dataSize > d.size()) return fail("damaged block table");
    // Every sub-block has a 16 byte header, so a tiny file cannot claim a huge length.
    if (uint64_t(blocks) * channels * 16 > dataSize) return fail("truncated data");

    out.sampleRate = rate;
    out.channels.assign(channels, std::vector<float>(frames));
    std::vector<int32_t> block(size_t(channels) * kBlock);
    const float scale = 1.0f / static_cast<float>(1ull << (bits - 1));
    for (uint32_t b = 0; b < blocks; ++b) {
        const uint32_t rel = le32(&d[tableAt + size_t(b) * 4]), next = le32(&d[tableAt + size_t(b + 1) * 4]);
        if (rel > next || next > dataSize) return fail("damaged block offsets");
        size_t at = size_t(dataAt) + rel;
        const size_t end = size_t(dataAt) + next;
        uint16_t flags = 0;
        for (uint32_t c = 0; c < channels; ++c) {
            if (at + 16 > end) return fail("truncated block");
            const uint8_t* h = &d[at];
            if (h[0] != 0x16 || h[1] != 0x0C || h[2] != 0x9A || h[3] != 0x3E) return fail("bad block signature");
            const uint32_t base = le32(h + 4);
            const auto width = static_cast<int16_t>(le16(h + 8));
            const uint16_t blockFlags = le16(h + 10);
            if (c == 0) flags = blockFlags;
            const int w = width < 0 ? -int(width) : int(width);
            // Widths 0 and 1 are never written by Kontakt and their meaning is unknown.
            if (w < 2 || w > 32) return fail("unsupported block width");
            at += 16;
            const size_t bytes = size_t(w) * kBlock / 8;
            if (at + bytes > end) return fail("truncated block");
            const uint8_t* src = &d[at];
            uint64_t acc = 0;
            int have = 0;
            uint32_t current = base;
            int32_t* dst = &block[size_t(c) * kBlock];
            for (uint32_t i = 0; i < kBlock; ++i) {
                while (have < w) { acc |= uint64_t(*src++) << have; have += 8; }
                uint32_t v = static_cast<uint32_t>(acc & ((1ull << w) - 1));
                acc >>= w;
                have -= w;
                if (w < 32 && (v & (1u << (w - 1)))) v |= ~((1u << w) - 1);
                if (width > 0) { dst[i] = static_cast<int32_t>(current); current += v; } // delta coded
                else dst[i] = static_cast<int32_t>(v);                                   // raw
            }
            at += bytes;
        }
        const bool isFloat = (flags & 2) != 0;
        if (isFloat && bits != 32) return fail("float flag on integer file");
        if (flags & 1) { // mid/side
            if (channels != 2) return fail("mid/side block in a non-stereo file");
            for (uint32_t i = 0; i < kBlock; ++i) {
                const uint32_t m = static_cast<uint32_t>(block[i]), s = static_cast<uint32_t>(block[kBlock + i]);
                if (isFloat) {
                    const float fm = std::bit_cast<float>(m), fs = std::bit_cast<float>(s);
                    block[i] = std::bit_cast<int32_t>(fm + fs);
                    block[kBlock + i] = std::bit_cast<int32_t>(fm - fs);
                } else {
                    block[i] = static_cast<int32_t>(m + s);
                    block[kBlock + i] = static_cast<int32_t>(m - s);
                }
            }
        }
        const uint32_t count = std::min(kBlock, frames - b * kBlock);
        for (uint32_t c = 0; c < channels; ++c)
            for (uint32_t i = 0; i < count; ++i) {
                const int32_t v = block[size_t(c) * kBlock + i];
                float x = isFloat ? std::bit_cast<float>(v) : static_cast<float>(v) * scale;
                if (!std::isfinite(x)) x = 0.0f;
                out.channels[c][size_t(b) * kBlock + i] = x;
            }
    }
    return true;
}

} // namespace sfim
