#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace sfim {

/** Small self-contained SHA-256 implementation used for portable audio asset identity. */
class Sha256 {
public:
    Sha256() { reset(); }
    void reset() {
        state_ = {0x6a09e667u,0xbb67ae85u,0x3c6ef372u,0xa54ff53au,
                  0x510e527fu,0x9b05688cu,0x1f83d9abu,0x5be0cd19u};
        bitCount_ = 0; buffered_ = 0; finished_ = false;
    }
    void update(const void* input, size_t bytes) {
        if (finished_ || !input || bytes == 0) return;
        const auto* p = static_cast<const uint8_t*>(input);
        bitCount_ += uint64_t(bytes) * 8u;
        while (bytes) {
            const size_t take = (bytes < block_.size() - buffered_) ? bytes : block_.size() - buffered_;
            for (size_t i = 0; i < take; ++i) block_[buffered_ + i] = p[i];
            buffered_ += take; p += take; bytes -= take;
            if (buffered_ == block_.size()) { transform(block_.data()); buffered_ = 0; }
        }
    }
    std::array<uint8_t, 32> finish() {
        if (!finished_) {
            const uint64_t originalBits = bitCount_;
            block_[buffered_++] = 0x80;
            if (buffered_ > 56) {
                while (buffered_ < 64) block_[buffered_++] = 0;
                transform(block_.data()); buffered_ = 0;
            }
            while (buffered_ < 56) block_[buffered_++] = 0;
            for (int i = 7; i >= 0; --i) block_[buffered_++] = uint8_t(originalBits >> (i * 8));
            transform(block_.data()); buffered_ = 0; finished_ = true;
        }
        std::array<uint8_t, 32> out{};
        for (size_t i = 0; i < state_.size(); ++i)
            for (int j = 0; j < 4; ++j) out[i * 4 + size_t(j)] = uint8_t(state_[i] >> (24 - j * 8));
        return out;
    }
    static std::string hex(const std::array<uint8_t, 32>& digest) {
        std::ostringstream s; s << std::hex << std::setfill('0');
        for (const auto b : digest) s << std::setw(2) << unsigned(b);
        return s.str();
    }
    static std::string digest(std::string_view text) {
        Sha256 h; h.update(text.data(), text.size()); return hex(h.finish());
    }
private:
    static uint32_t rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }
    void transform(const uint8_t* data) {
        static constexpr uint32_t k[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
        };
        uint32_t w[64]{};
        for (size_t i = 0; i < 16; ++i)
            w[i] = (uint32_t(data[i*4]) << 24) | (uint32_t(data[i*4+1]) << 16)
                 | (uint32_t(data[i*4+2]) << 8) | uint32_t(data[i*4+3]);
        for (size_t i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i-15],7) ^ rotr(w[i-15],18) ^ (w[i-15] >> 3);
            const uint32_t s1 = rotr(w[i-2],17) ^ rotr(w[i-2],19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        uint32_t a=state_[0],b=state_[1],c=state_[2],d=state_[3],e=state_[4],f=state_[5],g=state_[6],h=state_[7];
        for (size_t i = 0; i < 64; ++i) {
            const uint32_t s1=rotr(e,6)^rotr(e,11)^rotr(e,25), ch=(e&f)^(~e&g);
            const uint32_t t1=h+s1+ch+k[i]+w[i];
            const uint32_t s0=rotr(a,2)^rotr(a,13)^rotr(a,22), maj=(a&b)^(a&c)^(b&c);
            const uint32_t t2=s0+maj;
            h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
        }
        state_[0]+=a; state_[1]+=b; state_[2]+=c; state_[3]+=d;
        state_[4]+=e; state_[5]+=f; state_[6]+=g; state_[7]+=h;
    }
    std::array<uint32_t,8> state_{};
    std::array<uint8_t,64> block_{};
    uint64_t bitCount_ = 0;
    size_t buffered_ = 0;
    bool finished_ = false;
};

inline bool sha256File(const std::string& utf8Path, std::string& digest, uint64_t* sizeBytes = nullptr) {
    const std::filesystem::path path(std::u8string(utf8Path.begin(), utf8Path.end()));
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    Sha256 hash;
    std::vector<char> buffer(64 * 1024); // heap: Windows threads default to a 1 MiB stack
    uint64_t total = 0;
    while (in) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const auto got = in.gcount();
        if (got > 0) { hash.update(buffer.data(), static_cast<size_t>(got)); total += static_cast<uint64_t>(got); }
    }
    if (!in.eof()) return false;
    digest = Sha256::hex(hash.finish());
    if (sizeBytes) *sizeBytes = total;
    return true;
}

inline bool isSha256Hex(const std::string& value) {
    if (value.size() != 64) return false;
    for (const char c : value)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

} // namespace sfim
