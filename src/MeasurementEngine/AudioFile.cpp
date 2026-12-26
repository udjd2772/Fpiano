#include "MeasurementEngine/AudioFile.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace sfim {

std::vector<float> AudioData::mono() const {
    std::vector<float> m(frames(), 0.0f);
    if (channels.empty()) return m;
    const float divisor = static_cast<float>(channels.size());
    for (const auto& c : channels)
        for (size_t i = 0; i < std::min(m.size(), c.size()); ++i)
            if (std::isfinite(c[i])) m[i] += c[i] / divisor;
    return m;
}

static std::filesystem::path u8p(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

namespace {
uint32_t readUint(const uint8_t* p, int bytes, bool big) {
    uint32_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= static_cast<uint32_t>(p[big ? bytes - 1 - i : i]) << (8 * i);
    return v;
}
double extended80(const uint8_t* p) {
    const int exponent = ((p[0] & 0x7F) << 8) | p[1];
    uint64_t mantissa = 0;
    for (int i = 0; i < 8; ++i) mantissa = (mantissa << 8) | p[2 + i];
    return std::ldexp(static_cast<double>(mantissa), exponent - 16383 - 63);
}
bool decode(const uint8_t* d, size_t bytes, int channels, int bits, bool isFloat, bool big, bool unsigned8, AudioData& out) {
    const int width = bits / 8;
    if (width <= 0 || channels <= 0) return false;
    const size_t bytesPerFrame = static_cast<size_t>(width) * static_cast<size_t>(channels);
    if (bytesPerFrame == 0 || bytes % bytesPerFrame != 0) return false;
    const size_t frames = bytes / bytesPerFrame;
    if (frames == 0) return false;
    out.channels.assign(static_cast<size_t>(channels), std::vector<float>(frames));
    for (size_t f = 0; f < frames; ++f) {
        for (int c = 0; c < channels; ++c) {
            const uint8_t* p = d + (f * static_cast<size_t>(channels) + static_cast<size_t>(c)) * static_cast<size_t>(width);
            float v = 0;
            if (isFloat && width == 4) { const uint32_t u = readUint(p, 4, big); std::memcpy(&v, &u, 4); }
            else if (isFloat) {
                uint64_t u = 0;
                for (int i = 0; i < 8; ++i) u |= static_cast<uint64_t>(p[big ? 7 - i : i]) << (8 * i);
                double x; std::memcpy(&x, &u, 8); v = static_cast<float>(x);
            } else if (width == 1) v = unsigned8 ? (static_cast<int>(p[0]) - 128) / 128.0f : static_cast<int8_t>(p[0]) / 128.0f;
            else {
                const uint32_t u = readUint(p, width, big) << (32 - bits);
                v = static_cast<float>(static_cast<int32_t>(u) / 2147483648.0);
            }
            out.channels[static_cast<size_t>(c)][f] = std::isfinite(v) ? v : 0.0f;
        }
    }
    return frames > 0;
}
} // namespace

bool loadWavOrAiff(const std::string& path, AudioData& out, std::string& error) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(u8p(path), ec);
    if (ec) { error = "file not found: " + path; return false; }
    if (size < 44 || size > 1024ull * 1024 * 1024) { error = "unsupported file size: " + path; return false; }
    std::vector<uint8_t> f(static_cast<size_t>(size));
    std::ifstream in(u8p(path), std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(f.data()), static_cast<std::streamsize>(f.size()))) { error = "read failed: " + path; return false; }

    const bool wav = !std::memcmp(f.data(), "RIFF", 4) && !std::memcmp(f.data() + 8, "WAVE", 4);
    const bool aiff = !std::memcmp(f.data(), "FORM", 4) && !std::memcmp(f.data() + 8, "AIFF", 4);
    if (!wav && !aiff) { error = "not a WAV or AIFF file: " + path; return false; }

    int channels = 0, bits = 0, format = 1;
    double rate = 0;
    const uint8_t* data = nullptr;
    size_t dataBytes = 0;
    for (size_t pos = 12; pos + 8 <= f.size();) {
        const uint8_t* h = f.data() + pos;
        const size_t len = readUint(h + 4, 4, aiff);
        const size_t avail = std::min(len, f.size() - pos - 8);
        const uint8_t* body = h + 8;
        if (wav && !std::memcmp(h, "fmt ", 4) && avail >= 16) {
            format = static_cast<int>(readUint(body, 2, false));
            channels = static_cast<int>(readUint(body + 2, 2, false));
            rate = readUint(body + 4, 4, false);
            bits = static_cast<int>(readUint(body + 14, 2, false));
            if (format == 0xFFFE && avail >= 26) format = static_cast<int>(readUint(body + 24, 2, false));
        } else if (wav && !std::memcmp(h, "data", 4)) {
            data = body; dataBytes = avail;
        } else if (aiff && !std::memcmp(h, "COMM", 4) && avail >= 18) {
            channels = static_cast<int>(readUint(body, 2, true));
            bits = static_cast<int>(readUint(body + 6, 2, true));
            rate = extended80(body + 8);
        } else if (aiff && !std::memcmp(h, "SSND", 4) && avail >= 8) {
            const size_t offset = readUint(body, 4, true);
            if (8 + offset < avail) { data = body + 8 + offset; dataBytes = avail - 8 - offset; }
        }
        pos += 8 + len + (len & 1);
    }
    const bool isFloat = wav && format == 3;
    if (!data || channels < 1 || channels > 32 || !(rate >= 8000 && rate <= 768000)
        || (bits != 8 && bits != 16 && bits != 24 && bits != 32 && !(isFloat && bits == 64))
        || (wav && format != 1 && format != 3) || (isFloat && bits != 32 && bits != 64)) {
        error = "unsupported or damaged audio encoding: " + path;
        return false;
    }
    AudioData decoded;
    decoded.sampleRate = rate;
    if (!decode(data, dataBytes, channels, bits, isFloat, aiff, wav, decoded)) {
        error = "no complete audio frames: " + path;
        return false;
    }
    out = std::move(decoded);
    error.clear();
    return true;
}

bool writeWav(const std::string& path, const AudioData& d, std::string& error) {
    if (d.channels.empty() || d.channels.size() > 32) {
        error = "WAV requires 1 to 32 channels";
        return false;
    }
    if (!std::isfinite(d.sampleRate) || d.sampleRate < 8000.0 || d.sampleRate > 768000.0
        || std::floor(d.sampleRate) != d.sampleRate) {
        error = "unsupported WAV sample rate";
        return false;
    }
    const size_t frameCount = d.channels.front().size();
    if (frameCount == 0) { error = "WAV contains no frames"; return false; }
    for (const auto& channel : d.channels) {
        if (channel.size() != frameCount) {
            error = "WAV channels must have equal frame counts";
            return false;
        }
    }
    const uint64_t channelCount = static_cast<uint64_t>(d.channels.size());
    const uint64_t maxDataBytes = uint64_t(UINT32_MAX) - 36u;
    const uint64_t bytesPerFrame = channelCount * 4u;
    if (static_cast<uint64_t>(frameCount) > maxDataBytes / bytesPerFrame) {
        error = "WAV exceeds the RIFF 32-bit size limit";
        return false;
    }
    const uint64_t dataBytes = static_cast<uint64_t>(frameCount) * bytesPerFrame;
    const uint32_t ch = static_cast<uint32_t>(channelCount), rate = static_cast<uint32_t>(d.sampleRate);
    const uint32_t bytes = static_cast<uint32_t>(dataBytes);
    std::ofstream o(u8p(path), std::ios::binary);
    if (!o) { error = "cannot open WAV for writing: " + path; return false; }
    const auto u = [&o](uint32_t v, int n) { for (int i = 0; i < n; ++i) o.put(static_cast<char>((v >> (8 * i)) & 255)); };
    o << "RIFF"; u(36 + bytes, 4); o << "WAVEfmt "; u(16, 4); u(3, 2); u(ch, 2); u(rate, 4);
    u(rate * ch * 4, 4); u(ch * 4, 2); u(32, 2); o << "data"; u(bytes, 4);
    for (size_t f = 0; f < frameCount; ++f)
        for (const auto& c : d.channels) {
            const float sample = std::isfinite(c[f]) ? c[f] : 0.0f;
            uint32_t v;
            std::memcpy(&v, &sample, 4);
            u(v, 4);
        }
    if (!o) { error = "cannot write " + path; return false; }
    error.clear();
    return true;
}

} // namespace sfim
