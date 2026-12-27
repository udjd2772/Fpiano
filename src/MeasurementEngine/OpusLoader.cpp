#include "MeasurementEngine/AudioFile.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>

#if SFIM_HAVE_OPUS
#include <opusfile.h>
#endif

namespace sfim {
namespace {
std::filesystem::path opusPath(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
}

bool isOpusFile(const std::string& path) {
    std::ifstream in(opusPath(path), std::ios::binary);
    char head[64] = {};
    in.read(head, sizeof head);
    const auto got = static_cast<size_t>(in.gcount());
    if (got < 36 || std::memcmp(head, "OggS", 4) != 0) return false;
    const char magic[] = "OpusHead";
    return std::search(head, head + got, magic, magic + 8) != head + got;
}

bool loadOpus(const std::string& path, AudioData& out, std::string& error) {
#if SFIM_HAVE_OPUS
    std::error_code ec;
    const auto size = std::filesystem::file_size(opusPath(path), ec);
    if (ec) { error = "file not found: " + path; return false; }
    if (size == 0 || size > 512ull * 1024 * 1024) { error = "unsupported file size: " + path; return false; }
    std::vector<unsigned char> bytes(static_cast<size_t>(size));
    std::ifstream in(opusPath(path), std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        error = "read failed: " + path;
        return false;
    }
    int code = 0;
    const std::unique_ptr<OggOpusFile, void (*)(OggOpusFile*)> file(
        op_open_memory(bytes.data(), bytes.size(), &code), op_free);
    if (!file) { error = "not a readable Ogg Opus file (code " + std::to_string(code) + "): " + path; return false; }
    const int channels = op_channel_count(file.get(), -1);
    if (channels < 1 || channels > 32) { error = "unsupported Opus channel layout: " + path; return false; }

    constexpr size_t maxFrames = 48000u * 600u; // 10 minutes
    AudioData decoded;
    decoded.sampleRate = 48000.0;
    decoded.channels.resize(static_cast<size_t>(channels));
    std::vector<float> block(5760u * static_cast<size_t>(channels)); // 120 ms, the largest Opus packet
    for (;;) {
        int link = -1;
        const int n = op_read_float(file.get(), block.data(), static_cast<int>(block.size()), &link);
        if (n == OP_HOLE) continue;
        if (n < 0) { error = "Opus decode failed (code " + std::to_string(n) + "): " + path; return false; }
        if (n == 0) break;
        if (op_channel_count(file.get(), link) != channels) { error = "Opus channel count changes mid-file: " + path; return false; }
        for (int c = 0; c < channels; ++c)
            for (int f = 0; f < n; ++f) {
                const float v = block[static_cast<size_t>(f * channels + c)];
                decoded.channels[static_cast<size_t>(c)].push_back(std::isfinite(v) ? v : 0.0f);
            }
        if (decoded.frames() >= maxFrames) break;
    }
    if (decoded.frames() == 0) { error = "no complete audio frames: " + path; return false; }
    out = std::move(decoded);
    error.clear();
    return true;
#else
    (void) out;
    error = "this build has no Opus support: " + path;
    return false;
#endif
}

bool loadAudioFile(const std::string& path, AudioData& out, std::string& error) {
    if (isNcwFile(path)) return loadNcw(path, out, error);
    return isOpusFile(path) ? loadOpus(path, out, error) : loadWavOrAiff(path, out, error);
}

} // namespace sfim
