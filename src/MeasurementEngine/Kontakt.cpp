// Kontakt instrument (.nki) mapping import.
//
// The file structures were learned from ConvertWithMoss by Juergen Mossgraber
// (github.com/git-moss/ConvertWithMoss, LGPL-3.0); this is an independent C++
// implementation of the parts needed to measure samples. See docs/THIRD_PARTY.md.
//
// Nothing here decrypts anything: protected instruments and archives are reported and skipped.
#include "MeasurementEngine/Kontakt.h"
#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <zlib.h>

namespace fs = std::filesystem;

namespace sfim {
namespace {

using Bytes = std::span<const uint8_t>;
struct Failure : std::runtime_error { using std::runtime_error::runtime_error; };
constexpr const char* kProtected = "암호화(정품 인증 보호)된 Kontakt 악기는 읽지 않습니다";
constexpr size_t kMaxBlock = 256u * 1024u * 1024u;

fs::path u8p(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string str(const fs::path& p) { const auto u = p.u8string(); return {u.begin(), u.end()}; }
std::string lower(std::string s) { for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }

/** Bounds-checked reader. */
struct Cursor {
    Bytes d;
    size_t i = 0;
    bool big = false;
    size_t left() const { return d.size() - i; }
    Bytes take(size_t n) {
        if (n > left()) throw Failure("파일이 잘렸거나 지원하지 않는 구조입니다");
        const Bytes b = d.subspan(i, n);
        i += n;
        return b;
    }
    void skip(size_t n) { take(n); }
    uint64_t number(size_t n) {
        const Bytes b = take(n);
        uint64_t v = 0;
        for (size_t k = 0; k < n; ++k) v |= uint64_t(b[k]) << (8 * (big ? n - 1 - k : k));
        return v;
    }
    uint8_t u8() { return take(1)[0]; }
    uint16_t u16() { return static_cast<uint16_t>(number(2)); }
    uint32_t u32() { return static_cast<uint32_t>(number(4)); }
    uint64_t u64() { return number(8); }
    float f32() { return std::bit_cast<float>(u32()); }
    bool match(const char* text) { const size_t n = std::strlen(text); const Bytes b = take(n); return std::memcmp(b.data(), text, n) == 0; }
};

void appendUtf8(std::string& s, uint32_t c) {
    if (c < 0x80) s += char(c);
    else if (c < 0x800) { s += char(0xC0 | (c >> 6)); s += char(0x80 | (c & 63)); }
    else if (c < 0x10000) { s += char(0xE0 | (c >> 12)); s += char(0x80 | ((c >> 6) & 63)); s += char(0x80 | (c & 63)); }
    else { s += char(0xF0 | (c >> 18)); s += char(0x80 | ((c >> 12) & 63)); s += char(0x80 | ((c >> 6) & 63)); s += char(0x80 | (c & 63)); }
}

std::string utf16(Bytes b, bool big = false) {
    std::string s;
    for (size_t i = 0; i + 1 < b.size(); i += 2) {
        uint32_t c = big ? (b[i] << 8) | b[i + 1] : (b[i + 1] << 8) | b[i];
        if (c == 0) break;
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < b.size()) {
            const uint32_t low = big ? (b[i + 2] << 8) | b[i + 3] : (b[i + 3] << 8) | b[i + 2];
            if (low >= 0xDC00 && low < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00); i += 2; }
        }
        appendUtf8(s, c);
    }
    return s;
}

std::string sizedString(Cursor& c) {
    const uint32_t n = c.u32();
    if (n > 32768) throw Failure("문자열 길이가 비정상입니다");
    return utf16(c.take(size_t(n) * 2));
}

std::vector<uint8_t> readFile(const fs::path& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) throw Failure("파일을 열 수 없습니다");
    const auto size = static_cast<long long>(f.tellg());
    if (size <= 0 || size > 1536LL * 1024 * 1024) throw Failure("파일 크기를 처리할 수 없습니다 (최대 1.5 GB)");
    std::vector<uint8_t> d(static_cast<size_t>(size));
    f.seekg(0);
    if (!f.read(reinterpret_cast<char*>(d.data()), size)) throw Failure("파일 읽기 실패");
    return d;
}

std::vector<uint8_t> fastLz(Bytes in, size_t expected) {
    if (expected > kMaxBlock || in.empty()) throw Failure("압축 블록 크기가 비정상입니다");
    const int level = (in[0] >> 5) + 1;
    if (level > 2) throw Failure("지원하지 않는 압축 방식입니다");
    std::vector<uint8_t> out;
    out.reserve(expected);
    size_t ip = 0;
    const auto next = [&]() -> size_t {
        if (ip >= in.size()) throw Failure("압축 데이터가 손상되었습니다");
        return in[ip++];
    };
    size_t ctrl = next() & 31;
    for (;;) {
        if (ctrl >= 32) {
            size_t length = (ctrl >> 5) - 1;
            const size_t high = (ctrl & 31) << 8;
            if (length == 6) {
                if (level == 1) length += next();
                else for (size_t code = 255; code == 255;) { code = next(); length += code; }
            }
            const size_t low = next();
            size_t distance = high + low + 1;
            if (level == 2 && low == 255 && high == (31u << 8)) {
                const size_t a = next(), b = next();
                distance = (a << 8) + b + 8191 + 1;
            }
            length += 3;
            if (distance > out.size() || out.size() + length > expected) throw Failure("압축 데이터가 손상되었습니다");
            for (size_t k = 0; k < length; ++k) out.push_back(out[out.size() - distance]);
        } else {
            const size_t count = ctrl + 1;
            if (count > in.size() - ip || out.size() + count > expected) throw Failure("압축 데이터가 손상되었습니다");
            out.insert(out.end(), in.begin() + ptrdiff_t(ip), in.begin() + ptrdiff_t(ip + count));
            ip += count;
        }
        if (ip >= in.size()) break;
        ctrl = in[ip++];
    }
    if (out.size() != expected) throw Failure("압축 해제 크기가 맞지 않습니다");
    return out;
}

std::string inflateText(Bytes in) {
    z_stream z{};
    if (inflateInit(&z) != Z_OK) throw Failure("zlib 초기화 실패");
    std::string out;
    std::vector<char> chunk(65536);
    z.next_in = const_cast<Bytef*>(in.data());
    z.avail_in = static_cast<uInt>(std::min(in.size(), kMaxBlock));
    int code = Z_OK;
    while (code == Z_OK) {
        z.next_out = reinterpret_cast<Bytef*>(chunk.data());
        z.avail_out = static_cast<uInt>(chunk.size());
        code = inflate(&z, Z_NO_FLUSH);
        out.append(chunk.data(), chunk.size() - z.avail_out);
        if (out.size() > kMaxBlock) break;
    }
    inflateEnd(&z);
    if (code != Z_STREAM_END) throw Failure("XML 압축을 풀 수 없습니다 (손상 또는 보호된 파일)");
    return out;
}

// ---- common intermediate form ------------------------------------------------------------------
struct Zone {
    int root = -1, lowVel = 1, highVel = 127, roundRobin = 0;
    bool release = false, pedal = false;
    long long start = 0, trimEnd = -1, frames = 0, stop = 0;
    std::string file; ///< path as written in the instrument
};

struct Instrument {
    std::vector<Zone> zones;
    std::map<std::string, fs::path> embedded; ///< lower-case file name -> unpacked monolith sample
    int muted = 0;
};

// ---- Kontakt 4.2+ / 5+ binary preset chunks ----------------------------------------------------
enum ChunkId { kBank = 0x03, kGroup = 0x04, kScript = 0x06, kFxSends = 0x17, kProgram = 0x28, kContainer = 0x29,
               kVoiceGroups = 0x32, kGroupList = 0x33, kZoneList = 0x34, kStartCriteria = 0x38, kArray8 = 0x3A,
               kFileList = 0x3D, kInsertBus = 0x45, kSaveSettings = 0x47, kFileListEx = 0x4B, kQuickBrowse = 0x4E };

struct Chunk {
    int id = -1, version = 0;
    Bytes data;
    std::vector<Chunk> children;
};

Chunk readChunk(Cursor& c, int depth, int& budget);

void readStructure(Chunk& out, Cursor& c, size_t objectSize, int depth, int& budget) {
    if (c.u8() == 0) {
        out.data = c.take(std::min(c.left(), objectSize ? objectSize - 1 : 0));
        return;
    }
    out.version = c.u16();
    c.skip(c.u32()); // private data
    out.data = c.take(c.u32());
    Cursor children{c.take(c.u32())};
    while (children.left()) out.children.push_back(readChunk(children, depth + 1, budget));
}

Chunk readChunk(Cursor& c, int depth, int& budget) {
    if (depth > 24 || --budget < 0) throw Failure("프리셋 구조가 너무 깊거나 큽니다");
    Chunk out;
    out.id = c.u16();
    const uint32_t size = c.u32();
    Cursor body{c.take(size)};
    switch (out.id) {
        case kGroupList:
        case kZoneList: {
            const uint32_t count = body.u32();
            if (count > body.left()) throw Failure("배열 길이가 비정상입니다");
            for (uint32_t i = 0; i < count; ++i) {
                if (--budget < 0) throw Failure("프리셋 구조가 너무 큽니다");
                Chunk item;
                item.id = out.id == kZoneList ? static_cast<int>(body.u32()) : kGroup; // zones: group index
                readStructure(item, body, size, depth + 1, budget);
                out.children.push_back(std::move(item));
            }
            break;
        }
        case kBank: case kContainer: case kProgram: case kScript: case kFxSends: case kVoiceGroups:
        case kArray8: case kInsertBus: case kSaveSettings: case kQuickBrowse:
            readStructure(out, body, size, depth, budget);
            break;
        default:
            out.data = body.take(size);
            break;
    }
    return out;
}

std::string readPathEntry(Cursor& c) {
    std::string path;
    const uint32_t segments = c.u32();
    if (segments > 256) throw Failure("파일 목록이 손상되었습니다");
    for (uint32_t s = 0; s < segments; ++s) {
        switch (c.u8()) {
            case 0: { const Bytes b = c.take(2); std::string drive(b.begin(), b.end());
                      while (!drive.empty() && (drive.back() == ' ' || drive.back() == '\0')) drive.pop_back();
                      path += drive.empty() ? "/" : drive + ":/"; break; }
            case 1: { const auto drive = sizedString(c); path += drive.empty() ? "/" : drive + ":/"; break; }
            case 2: path += sizedString(c) + '/'; break;
            case 3: path += "../"; break;
            case 4: case 9: path += sizedString(c); break;
            case 6: break;
            case 8: path += sizedString(c) + '/'; break; // inside an .nkx archive
            default: throw Failure("지원하지 않는 파일 경로 형식입니다");
        }
    }
    return path;
}

std::vector<std::string> readFileList(const Chunk& chunk) {
    Cursor c{chunk.data};
    std::vector<std::string> files;
    const auto plain = [&](std::vector<std::string>& into) {
        if (!c.left()) return;
        const uint32_t n = c.u32();
        if (n > c.left()) throw Failure("파일 목록이 손상되었습니다");
        for (uint32_t i = 0; i < n; ++i) into.push_back(readPathEntry(c));
    };
    int version = 0;
    if (chunk.id == kFileListEx) {
        version = c.u16();
        if (version < 2 || version > 3) throw Failure("지원하지 않는 파일 목록 버전입니다");
    }
    if (version == 3) {
        const uint32_t n = c.u32();
        c.skip(8);
        if (n > c.left()) throw Failure("파일 목록이 손상되었습니다");
        for (uint32_t i = 0; i + 1 < n; ++i) {
            files.push_back(readPathEntry(c));
            if (c.left()) c.skip(28);
        }
        return files;
    }
    std::vector<std::string> special;
    plain(special);
    plain(files);
    return files;
}

void collect(const std::vector<Chunk>& chunks, int id, std::vector<const Chunk*>& out) {
    for (const auto& c : chunks) {
        if (c.id == id) out.push_back(&c);
        else collect(c.children, id, out);
    }
}

struct Group {
    bool release = false, muted = false, soloed = false, pedal = false;
    int roundRobin = 0;
};

Group readGroup(const Chunk& chunk) {
    Group g;
    Cursor c{chunk.data};
    g.pedal = lower(sizedString(c)).find("pedal") != std::string::npos;
    c.skip(12 + 2); // volume, pan, tune, key tracking, reverse
    g.release = c.u8() != 0;
    c.skip(1 + 4 + 2 + 4 + 4);
    g.muted = c.u8() != 0;
    g.soloed = c.u8() != 0;
    for (const auto& child : chunk.children) {
        if (child.id != kStartCriteria || child.data.empty()) continue;
        const size_t count = child.data[0];
        for (size_t i = 0; i < count && 1 + (i + 1) * 34 <= child.data.size(); ++i) {
            Cursor s{child.data.subspan(1 + i * 34, 34)};
            s.skip(1);
            if (s.u16() != 0x70) break;
            const uint32_t mode = s.u32();
            s.skip(14);
            if (mode == 3 || mode == 4) { g.roundRobin = s.u16(); break; } // cycle round robin / random
        }
    }
    return g;
}

void readPreset(Bytes preset, Instrument& out) {
    Cursor c{preset};
    std::vector<Chunk> top;
    int budget = 2'000'000;
    while (c.left()) top.push_back(readChunk(c, 0, budget));

    std::vector<std::string> files;
    for (const int id : {kFileList, kFileListEx})
        for (const auto& chunk : top)
            if (chunk.id == id && files.empty()) files = readFileList(chunk);

    std::vector<const Chunk*> programs;
    collect(top, kProgram, programs);
    if (programs.empty()) throw Failure("프리셋에서 프로그램을 찾지 못했습니다");
    for (const Chunk* program : programs) {
        std::vector<Group> groups;
        for (const auto& child : program->children)
            if (child.id == kGroupList)
                for (const auto& g : child.children) {
                    if (g.version > 0x9C) throw Failure("지원하지 않는 새 버전의 그룹 구조입니다");
                    groups.push_back(readGroup(g));
                }
        const bool solo = std::any_of(groups.begin(), groups.end(), [](const Group& g) { return g.soloed; });
        for (const auto& child : program->children) {
            if (child.id != kZoneList) continue;
            for (const auto& z : child.children) {
                if (z.version > 0x9C) throw Failure("지원하지 않는 새 버전의 존 구조입니다");
                Cursor d{z.data};
                Zone zone;
                zone.start = d.u32();
                zone.trimEnd = d.u32();
                d.skip(4);
                zone.lowVel = d.u16();
                zone.highVel = d.u16();
                d.skip(4 + 8); // key range, crossfades
                zone.root = d.u16();
                d.skip(12);    // volume, pan, tune
                if (z.version >= 0x9A) d.skip(1);
                d.skip(1 + 4);
                if (!d.left()) continue;
                const auto file = static_cast<int32_t>(d.u32());
                d.skip(4 + 4 + 1);
                zone.frames = d.u32();
                if (file < 0) continue;
                if (size_t(file) >= files.size()) throw Failure("존이 목록에 없는 샘플을 가리킵니다");
                if (z.id < 0 || size_t(z.id) >= groups.size()) throw Failure("존이 없는 그룹을 가리킵니다");
                const Group& g = groups[size_t(z.id)];
                if (solo ? !g.soloed : g.muted) { ++out.muted; continue; }
                zone.file = files[size_t(file)];
                zone.release = g.release;
                zone.pedal = g.pedal;
                zone.roundRobin = g.roundRobin;
                out.zones.push_back(std::move(zone));
            }
        }
    }
}

// ---- NI container (Kontakt 5+) -----------------------------------------------------------------
struct Container {
    Bytes preset;
    bool encrypted = false, authorised = false;
    std::vector<std::vector<uint8_t>> storage; ///< decompressed sub trees (preset points into them)
    int budget = 10000;
};

void readItem(Cursor& in, Container& out, int depth);

void readDataChunk(Cursor& in, Container& out, int depth) {
    if (depth > 64 || --out.budget < 0) throw Failure("컨테이너 구조가 너무 깊습니다");
    const uint64_t size = in.u64();
    if (size < 20 || size - 8 > in.left()) throw Failure("컨테이너가 손상되었습니다");
    Cursor c{in.take(size_t(size - 8))};
    c.skip(4);
    const uint32_t type = c.u32();
    c.skip(4);
    if (type == 1) return; // terminator
    readDataChunk(c, out, depth + 1);
    if (type == 106 && c.left() >= 12) { // authorisation: a non-empty serial list marks protected content
        c.skip(8);
        out.authorised = out.authorised || c.u32() > 0;
    } else if (type == 116 && c.left() >= 5) { // encryption item
        c.skip(4);
        out.encrypted = out.encrypted || c.u8() != 0;
    } else if (type == 109) {
        c.skip(4 + 4);
        if (c.u32() != 1) throw Failure("지원하지 않는 프리셋 컨테이너입니다");
        const uint32_t n = c.u32();
        c.skip(4);
        out.preset = c.take(n);
    } else if (type == 115) {
        c.skip(4);
        if (c.u8() == 0) { readItem(c, out, depth + 1); return; }
        const uint32_t plain = c.u32(), packed = c.u32();
        try {
            out.storage.push_back(fastLz(c.take(packed), plain));
        } catch (const Failure&) {
            out.encrypted = true;
            return;
        }
        Cursor sub{Bytes(out.storage.back())}; // the buffer stays put when storage grows (vectors are moved)
        readItem(sub, out, depth + 1);
    }
}

void readItem(Cursor& in, Container& out, int depth) {
    if (depth > 64 || --out.budget < 0) throw Failure("컨테이너 구조가 너무 깊습니다");
    const uint64_t size = in.u64();
    if (size < 40 || size - 8 > in.left()) throw Failure("컨테이너가 손상되었습니다");
    Cursor c{in.take(size_t(size - 8))};
    if (c.u32() != 1 || !c.match("hsin")) throw Failure("NI 컨테이너가 아닙니다");
    c.skip(8 + 16);
    readDataChunk(c, out, depth + 1);
    c.skip(4);
    const uint32_t children = c.u32();
    for (uint32_t i = 0; i < children; ++i) {
        c.skip(12);
        readItem(c, out, depth + 1);
    }
}

void readContainer(Bytes data, Instrument& out) {
    Cursor c{data};
    Container container;
    readItem(c, container, 0);
    if (container.encrypted) throw Failure(kProtected);
    if (container.preset.empty()) throw Failure(container.authorised ? kProtected : "프리셋 데이터가 없습니다");
    try {
        readPreset(container.preset, out);
    } catch (const Failure&) {
        if (container.authorised) throw Failure(kProtected);
        throw;
    }
}

// ---- Kontakt 1-4 XML ---------------------------------------------------------------------------
struct Element {
    std::string name;
    std::map<std::string, std::string> attributes;
    std::vector<Element> children;
    const Element* child(const char* n) const {
        for (const auto& c : children) if (c.name == n) return &c;
        return nullptr;
    }
    /** <V name="..." value="..."/> pairs of a child such as Parameters or Sample. */
    std::map<std::string, std::string> values(const char* n) const {
        std::map<std::string, std::string> v;
        if (const Element* e = child(n))
            for (const auto& c : e->children) {
                const auto k = c.attributes.find("name"), x = c.attributes.find("value");
                if (c.name == "V" && k != c.attributes.end() && x != c.attributes.end()) v[k->second] = x->second;
            }
        return v;
    }
};

std::string unescape(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        const size_t end = s[i] == '&' ? s.find(';', i) : std::string::npos;
        if (end == std::string::npos || end - i > 10) { out += s[i]; continue; }
        const std::string e = s.substr(i + 1, end - i - 1);
        if (e == "amp") out += '&';
        else if (e == "lt") out += '<';
        else if (e == "gt") out += '>';
        else if (e == "quot") out += '"';
        else if (e == "apos") out += '\'';
        else if (e.size() > 1 && e[0] == '#') {
            const bool hex = e[1] == 'x';
            appendUtf8(out, static_cast<uint32_t>(std::strtoul(e.c_str() + (hex ? 2 : 1), nullptr, hex ? 16 : 10)));
        } else out += s.substr(i, end - i + 1);
        i = end;
    }
    return out;
}

/** Elements and attributes only; text content is not used by Kontakt instruments. */
Element parseXml(const std::string& s) {
    Element root;
    std::vector<Element*> stack{&root};
    size_t i = 0;
    int count = 0;
    while ((i = s.find('<', i)) != std::string::npos) {
        ++i;
        if (i >= s.size()) break;
        if (s[i] == '?' || s[i] == '!') {
            const size_t end = s.compare(i, 3, "!--") == 0 ? s.find("-->", i) : s.find('>', i);
            if (end == std::string::npos) break;
            i = end;
            continue;
        }
        if (s[i] == '/') { if (stack.size() > 1) stack.pop_back(); continue; }
        Element e;
        while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i])) && s[i] != '>' && s[i] != '/') e.name += s[i++];
        bool closed = false;
        while (i < s.size() && s[i] != '>') {
            if (s[i] == '/') { closed = true; ++i; continue; }
            if (std::isspace(static_cast<unsigned char>(s[i]))) { ++i; continue; }
            std::string key;
            while (i < s.size() && s[i] != '=' && s[i] != '>' && s[i] != '/') key += s[i++];
            if (i + 1 >= s.size() || s[i] != '=') continue;
            const char quote = s[i + 1];
            const size_t end = s.find(quote, i + 2);
            if ((quote != '"' && quote != '\'') || end == std::string::npos) throw Failure("XML이 손상되었습니다");
            while (!key.empty() && std::isspace(static_cast<unsigned char>(key.back()))) key.pop_back();
            e.attributes[key] = unescape(s.substr(i + 2, end - i - 2));
            i = end + 1;
        }
        if (++count > 2'000'000 || stack.size() > 64) throw Failure("XML이 너무 큽니다");
        auto& siblings = stack.back()->children;
        siblings.push_back(std::move(e));
        if (!closed) stack.push_back(&siblings.back()); // only the innermost vector grows while it is open
    }
    return root;
}

/** Kontakt 2 writes sample paths as "@d003pcmF...name". */
std::string decodeSamplePath(const std::string& s) {
    if (s.empty() || s[0] != '@') { std::string p = s; std::replace(p.begin(), p.end(), '\\', '/'); return p; }
    std::string path;
    size_t i = 1;
    const auto sized = [&]() {
        if (i + 3 > s.size()) throw Failure("샘플 경로를 해석할 수 없습니다");
        const int n = std::atoi(s.substr(i, 3).c_str());
        i += 3;
        if (n < 0 || i + size_t(n) > s.size()) throw Failure("샘플 경로를 해석할 수 없습니다");
        const std::string v = s.substr(i, size_t(n));
        i += size_t(n);
        return v;
    };
    while (i < s.size()) {
        const char id = s[i++];
        if (id == 'v') { const auto disc = sized(); path += (disc.find(':') == std::string::npos ? "/" : "") + disc + "/"; }
        else if (id == 'b') path += "../";
        else if (id == 'd') path += sized() + "/";
        else if (id == 'm') { sized(); path.clear(); } // library name
        else if (id == 'F' || id == 'f') {
            const size_t fixed = id == 'f' ? 6 : 11;
            if (i + fixed > s.size()) throw Failure("샘플 경로를 해석할 수 없습니다");
            path += s.substr(i + fixed);
            break;
        } else throw Failure("샘플 경로를 해석할 수 없습니다");
    }
    std::string decoded; // %xxxx escapes are UTF-16 code units
    for (size_t k = 0; k < path.size(); ++k) {
        if (path[k] == '%' && k + 4 < path.size() && path.find_first_not_of("0123456789abcdefABCDEF", k + 1) >= k + 5) {
            appendUtf8(decoded, static_cast<uint32_t>(std::strtoul(path.substr(k + 1, 4).c_str(), nullptr, 16)));
            k += 4;
        } else decoded += path[k];
    }
    return decoded;
}

void findElements(const Element& e, const std::string& name, std::vector<const Element*>& out) {
    if (e.name == name) { out.push_back(&e); return; }
    for (const auto& c : e.children) findElements(c, name, out);
}

long long integer(const std::map<std::string, std::string>& v, const char* key, long long fallback) {
    const auto it = v.find(key);
    if (it == v.end() || it->second.empty()) return fallback;
    char* end = nullptr;
    const long long n = std::strtoll(it->second.c_str(), &end, 10);
    return end != it->second.c_str() ? std::clamp(n, -1'000'000'000LL, 1'000'000'000LL) : fallback;
}

void readXml(const std::string& xml, Instrument& out) {
    const Element root = parseXml(xml);
    bool any = false;
    for (const char* prefix : {"K2_", "NiSS_"}) {
        std::vector<const Element*> programs;
        findElements(root, std::string(prefix) + (prefix[0] == 'K' ? "Container" : "Program"), programs);
        if (prefix[0] == 'K' && programs.empty()) findElements(root, "K2_Program", programs);
        for (const Element* top : programs) {
            std::vector<const Element*> owners{top};
            if (!top->child("Groups")) { owners.clear(); findElements(*top, "K2_Program", owners); }
            for (const Element* program : owners) {
                const Element* groups = program->child("Groups");
                const Element* zones = program->child("Zones");
                if (!groups || !zones) continue;
                any = true;
                std::map<long long, Group> byIndex;
                for (const auto& g : groups->children) {
                    const auto p = g.values("Parameters");
                    Group info;
                    const auto yes = [&p](const char* k) { const auto it = p.find(k); return it != p.end() && it->second == "yes"; };
                    info.release = yes("releaseTrigger");
                    info.muted = yes("muted") || yes("mute");
                    info.soloed = yes("soloed") || yes("solo");
                    if (const auto it = g.attributes.find("name"); it != g.attributes.end())
                        info.pedal = lower(it->second).find("pedal") != std::string::npos;
                    // Round robin lives in the group's start criteria, wherever the version nests it.
                    std::vector<const Element*> stack{&g};
                    while (!stack.empty()) {
                        const Element* e = stack.back();
                        stack.pop_back();
                        std::map<std::string, std::string> v;
                        for (const auto& c : e->children) {
                            stack.push_back(&c);
                            const auto k = c.attributes.find("name"), x = c.attributes.find("value");
                            if (c.name == "V" && k != c.attributes.end() && x != c.attributes.end()) v[k->second] = x->second;
                        }
                        if (const auto m = v.find("mode"); m != v.end() && m->second.rfind("cycle", 0) == 0 && v.count("cycleClass"))
                            info.roundRobin = static_cast<int>(std::clamp(integer(v, "cycleClass", 0), 0LL, 127LL));
                    }
                    if (const auto it = g.attributes.find("index"); it != g.attributes.end())
                        byIndex[std::atoll(it->second.c_str())] = info;
                }
                const bool solo = std::any_of(byIndex.begin(), byIndex.end(), [](const auto& g) { return g.second.soloed; });
                for (const auto& z : zones->children) {
                    const auto p = z.values("Parameters");
                    const auto s = z.values("Sample");
                    Group g;
                    if (const auto it = z.attributes.find("groupIdx"); it != z.attributes.end())
                        if (const auto found = byIndex.find(std::atoll(it->second.c_str())); found != byIndex.end()) g = found->second;
                    if (solo ? !g.soloed : g.muted) { ++out.muted; continue; }
                    std::string file;
                    for (const char* key : {"file_ex2", "file_ex", "file"})
                        if (const auto it = s.find(key); file.empty() && it != s.end()) file = it->second;
                    if (file.empty()) continue;
                    Zone zone;
                    zone.file = decodeSamplePath(file);
                    zone.root = static_cast<int>(integer(p, "rootKey", -1));
                    zone.lowVel = static_cast<int>(integer(p, "lowVelocity", 1));
                    zone.highVel = static_cast<int>(integer(p, "highVelocity", 127));
                    zone.start = std::max(0LL, integer(p, "sampleStart", 0));
                    const long long stop = integer(p, "sampleEnd", 0);
                    if (stop > 0) zone.stop = stop;
                    else if (stop < 0) zone.trimEnd = -stop;
                    zone.release = g.release;
                    zone.pedal = g.pedal;
                    zone.roundRobin = g.roundRobin;
                    out.zones.push_back(std::move(zone));
                }
            }
        }
        if (any) break;
    }
    if (!any) throw Failure("Kontakt XML에서 그룹/존을 찾지 못했습니다");
}

// ---- monoliths ---------------------------------------------------------------------------------
bool isSampleName(const std::string& name) {
    const auto n = lower(name);
    for (const char* e : {".wav", ".ncw", ".aif", ".aiff"})
        if (n.size() > std::strlen(e) && n.compare(n.size() - std::strlen(e), std::string::npos, e) == 0) return true;
    return false;
}

void unpack(const std::string& name, Bytes data, const fs::path& cache, Instrument& out) {
    // Only the file name is used: a name from the archive must never choose the directory.
    std::string leaf = name;
    std::replace(leaf.begin(), leaf.end(), '\\', '/');
    leaf = leaf.substr(leaf.find_last_of('/') + 1);
    if (leaf.empty() || leaf == "." || leaf == ".." || leaf.find(':') != std::string::npos) return;
    std::error_code ec;
    fs::create_directories(cache, ec);
    const fs::path target = cache / u8p(leaf);
    std::ofstream o(target, std::ios::binary | std::ios::trunc);
    o.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!o) throw Failure("모노리스의 샘플을 임시 폴더에 풀 수 없습니다");
    out.embedded[lower(leaf)] = target;
}

/** "/\ NI FC MTD  /\" file container (Kontakt 5+ monolith). Returns the instrument inside. */
Bytes readFileContainer(Bytes data, const fs::path& cache, Instrument& out) {
    Cursor c{data};
    if (!c.match("/\\ NI FC MTD  /\\")) throw Failure("모노리스 헤더가 아닙니다");
    c.skip(248 + 8);
    const uint64_t count = c.u64();
    c.skip(8);
    if (count > 100000 || !c.match("/\\ NI FC TOC  /\\")) throw Failure("모노리스 목차가 손상되었습니다");
    c.skip(600);
    std::map<uint64_t, std::pair<std::string, uint64_t>> entries;
    for (uint64_t i = 0; i < count; ++i) {
        const uint64_t index = c.u64();
        c.skip(16);
        std::string name = utf16(c.take(600));
        c.skip(8);
        entries[index] = {std::move(name), c.u64()};
    }
    c.skip(8 + 16);
    if (!c.match("/\\ NI FC TOC  /\\")) throw Failure("모노리스 목차가 손상되었습니다");
    c.skip(592);
    uint64_t previous = 0;
    Bytes instrument;
    for (const auto& [index, entry] : entries) {
        const auto& [name, end] = entry;
        if (end < previous) throw Failure("모노리스 목차가 손상되었습니다");
        const Bytes file = c.take(size_t(end - previous));
        previous = end;
        if (isSampleName(name)) unpack(name, file, cache, out);
        else if (lower(name).ends_with(".nki")) instrument = file;
    }
    if (instrument.empty()) throw Failure("모노리스 안에 NKI가 없습니다");
    return instrument;
}

/** Kontakt 2-4 monolith: directories and sample blocks before the XML. Returns the XML offset. */
size_t readK2Monolith(Cursor c, const fs::path& cache, Instrument& out) {
    std::vector<std::pair<uint32_t, std::string>> names; // directory offset, sample name
    std::set<uint32_t> impulseDirectories;
    std::vector<Bytes> samples;
    for (int guard = 0; guard < 200000; ++guard) {
        const size_t at = c.i;
        const uint32_t magic = c.u32();
        if (magic == 0x5E70AC54) { // directory
            c.skip(10);
            const uint32_t items = c.u32();
            c.skip(4);
            if (items > 100000) throw Failure("모노리스가 손상되었습니다");
            for (uint32_t i = 0; i < items; ++i) {
                const uint16_t length = c.u16();
                const uint32_t pointer = c.u32();
                const uint16_t type = c.u16();
                if (length < 8 || type > 4) throw Failure("모노리스 항목이 손상되었습니다");
                const std::string name = utf16(c.take(length - 8u), c.big);
                if (type == 0 && name == "IR Samples") impulseDirectories.insert(pointer);
                if (isSampleName(name)) names.emplace_back(static_cast<uint32_t>(at), name);
            }
        } else if (magic == 0x2AE905FA) { // wallpaper
            c.skip(14);
            c.skip(size_t(c.u64()));
        } else if (magic == 0x4916E63C) { // the instrument follows
            c.skip(27 + 170);
            break;
        } else if (magic == 0x16CCF80A) { // sample
            c.skip(4 + 2 + 13);
            const uint32_t length = c.u32(), overview = c.u32();
            c.skip(4);
            if (overview == 0) c.skip(length);
            else {
                samples.push_back(c.take(length));
                c.skip(overview);
            }
        } else if (magic == 0x0040179F) { // raw overview data
            c.skip(8);
            const uint64_t bits = c.u32(), channels = c.u32(), points = c.u32();
            c.skip(16);
            const uint64_t bytes = points * channels * 2 * (bits / 8);
            if (bytes > c.left()) throw Failure("모노리스가 손상되었습니다");
            c.skip(size_t(bytes));
        } else throw Failure("지원하지 않는 모노리스 구조입니다");
    }
    size_t next = 0;
    for (const auto& [directory, name] : names) {
        if (impulseDirectories.count(directory)) continue;
        if (next >= samples.size()) break;
        unpack(name, samples[next++], cache, out);
    }
    return c.i;
}

// ---- file formats ------------------------------------------------------------------------------
void readInstrument(Bytes data, const fs::path& cache, Instrument& out) {
    if (data.size() < 36) throw Failure("Kontakt 악기 파일이 아닙니다");
    if (std::memcmp(data.data() + 12, "hsin", 4) == 0) { readContainer(data, out); return; }
    Cursor c{data};
    c.big = true;
    const uint32_t magic = c.u32();
    if (magic == 0x2F5C204E) {
        const Bytes inner = readFileContainer(data, cache, out);
        if (inner.size() >= 4 && std::memcmp(inner.data(), "/\\ N", 4) == 0) throw Failure("중첩된 모노리스는 지원하지 않습니다");
        readInstrument(inner, cache, out);
        return;
    }
    const bool k1Little = magic == 0x5EE56EB3, k1Big = magic == 0xB36EE55E;
    const bool k2Little = magic == 0x1290A87F, k2Big = magic == 0x7FA89012;
    if (!(k1Little || k1Big || k2Little || k2Big)) throw Failure("알 수 없는 Kontakt 파일 형식입니다");
    c.big = k1Big || k2Big;
    const uint32_t second = c.u32();
    if (k1Little || k1Big || second == 0x24) { // Kontakt 1 (and 1.5)
        readXml(inflateText(data.subspan(36)), out);
        return;
    }
    const uint32_t compressed = second;
    const uint16_t headerVersion = c.u16();
    const bool fourTwo = headerVersion == 0x110;
    c.i = 42;
    const bool monolith = c.u32() == 1;
    if (fourTwo) {
        c.i = 182;
        c.skip(4); // CRC
        const uint32_t plain = c.u32();
        c.skip(32);
        const auto preset = fastLz(c.take(compressed), plain);
        readPreset(preset, out);
        return;
    }
    c.i = 170;
    size_t xmlAt = c.i;
    if (monolith) xmlAt = readK2Monolith(c, cache, out);
    if (xmlAt >= data.size()) throw Failure("파일이 잘렸습니다");
    readXml(inflateText(data.subspan(xmlAt)), out);
}

// ---- locating samples --------------------------------------------------------------------------
struct Resolver {
    fs::path base;
    std::map<std::string, fs::path> byName;
    bool indexed = false;
    std::string find(const std::string& written) {
        std::error_code ec;
        const fs::path p = u8p(written);
        const fs::path direct = (p.is_absolute() ? p : base / p).lexically_normal();
        if (fs::is_regular_file(direct, ec)) return str(direct);
        if (!indexed) { // Libraries get moved: search around the instrument by file name.
            indexed = true;
            int visited = 0;
            for (const auto& root : {base, base.parent_path() / "Samples"}) {
                for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
                     it != end && !ec && visited < 200000; it.increment(ec), ++visited)
                    if (it->is_regular_file(ec)) byName.emplace(lower(str(it->path().filename())), it->path());
                ec.clear();
            }
        }
        const auto slash = written.find_last_of('/');
        const auto found = byName.find(lower(written.substr(slash == std::string::npos ? 0 : slash + 1)));
        return found == byName.end() ? std::string() : str(found->second);
    }
};

} // namespace

bool importKontakt(const std::string& nkiPath, std::vector<SampleRef>& out, std::vector<std::string>& warnings,
                   std::string& error, const std::string& cacheDirectory) {
    const fs::path file = u8p(nkiPath);
    const std::string label = str(file.filename());
    try {
        const auto data = readFile(file);
        std::error_code ec;
        const auto stamp = fs::last_write_time(file, ec).time_since_epoch().count();
        const fs::path cache = (cacheDirectory.empty() ? fs::temp_directory_path() / "sfim-kontakt-cache" : u8p(cacheDirectory))
            / std::to_string(std::hash<std::string>{}(nkiPath + '|' + std::to_string(data.size()) + '|' + std::to_string(stamp)));
        Instrument instrument;
        readInstrument(data, cache, instrument);

        Resolver resolver{file.parent_path(), {}, false};
        std::map<std::string, std::string> located;
        std::set<std::string> seen;
        int missing = 0, archived = 0, added = 0;
        std::string firstMissing;
        for (const auto& z : instrument.zones) {
            std::string path;
            const auto leafAt = z.file.find_last_of('/');
            const std::string leaf = z.file.substr(leafAt == std::string::npos ? 0 : leafAt + 1);
            if (const auto it = instrument.embedded.find(lower(leaf)); it != instrument.embedded.end()) path = str(it->second);
            else if (lower(z.file).find(".nkx/") != std::string::npos) { ++archived; continue; }
            else {
                auto cached = located.find(z.file);
                if (cached == located.end()) cached = located.emplace(z.file, resolver.find(z.file)).first;
                path = cached->second;
            }
            if (path.empty()) { if (!missing++) firstMissing = z.file; continue; }

            const SampleRef named = mappingFromFileName(leaf);
            SampleRef r;
            r.path = path;
            r.midi = z.root >= 0 && z.root <= 127 ? z.root : named.midi;
            r.loVel = std::clamp(z.lowVel, 1, 127);
            r.hiVel = std::clamp(z.highVel, r.loVel, 127);
            r.roundRobin = z.roundRobin;
            r.release = z.release || named.release;
            r.pedal = z.pedal || named.pedal;
            r.mic = named.mic;
            r.offset = std::max(0LL, z.start);
            if (z.stop > r.offset && (z.frames == 0 || z.stop < z.frames)) r.end = z.stop - 1;
            else if (z.trimEnd > 0 && z.frames - z.trimEnd > r.offset) r.end = z.frames - z.trimEnd - 1;
            const std::string key = r.path + '|' + std::to_string(r.midi) + '|' + std::to_string(r.loVel) + '|'
                + std::to_string(r.hiVel) + '|' + std::to_string(r.roundRobin) + '|' + std::to_string(r.offset) + '|'
                + std::to_string(r.end) + '|' + std::to_string(r.release);
            if (!seen.insert(key).second) continue;
            out.push_back(std::move(r));
            ++added;
        }
        if (archived) warnings.push_back(label + ": " + std::to_string(archived) + "개 존의 샘플이 NKX 보관 파일 안에 있어 제외했습니다 (보호된 형식은 열지 않습니다)");
        if (missing) warnings.push_back(label + ": " + std::to_string(missing) + "개 존의 샘플 파일을 찾지 못했습니다. 예: " + firstMissing);
        if (instrument.muted) warnings.push_back(label + ": 음소거된 그룹의 존 " + std::to_string(instrument.muted) + "개를 제외했습니다");
        if (!added) throw Failure(archived ? "샘플이 NKX 보관 파일 안에만 있습니다 (지원하지 않음)" : "측정할 수 있는 샘플 존이 없습니다");
        return true;
    } catch (const std::exception& e) {
        error = label + ": " + e.what();
        return false;
    }
}

} // namespace sfim
