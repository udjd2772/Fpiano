#include "TestFramework.h"
#include "MeasurementEngine/AudioFile.h"
#include "MeasurementEngine/Kontakt.h"
#include <algorithm>
#include <fstream>
#include <zlib.h>

using namespace sfim;
namespace fs = std::filesystem;

namespace {
const std::string kFixtures = std::string(SFIM_FIXTURE_DIR) + "/kontakt/";
fs::path u8p(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::vector<uint8_t> slurp(const std::string& p) {
    std::ifstream f(u8p(p), std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
void spit(const std::string& p, const std::vector<uint8_t>& d) {
    fs::create_directories(u8p(p).parent_path());
    std::ofstream(u8p(p), std::ios::binary).write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
}
void put(std::vector<uint8_t>& d, uint64_t v, int bytes) { for (int i = 0; i < bytes; ++i) d.push_back(uint8_t(v >> (8 * i))); }
void putBig(std::vector<uint8_t>& d, uint32_t v) { for (int i = 3; i >= 0; --i) d.push_back(uint8_t(v >> (8 * i))); }

std::vector<uint8_t> deflated(const std::string& s) {
    std::vector<uint8_t> out(compressBound(uLong(s.size())));
    uLongf n = uLongf(out.size());
    compress(out.data(), &n, reinterpret_cast<const Bytef*>(s.data()), uLong(s.size()));
    out.resize(n);
    return out;
}

std::string zoneXml(int group, const char* sample, int root, int lo, int hi, int start, int end) {
    const auto v = [](const char* n, const std::string& x) { return std::string("<V name=\"") + n + "\" value=\"" + x + "\"/>"; };
    return "<K2_Zone index=\"0\" groupIdx=\"" + std::to_string(group) + "\"><Parameters>" + v("rootKey", std::to_string(root))
        + v("lowVelocity", std::to_string(lo)) + v("highVelocity", std::to_string(hi)) + v("sampleStart", std::to_string(start))
        + v("sampleEnd", std::to_string(end)) + "</Parameters><Sample>" + v("file_ex2", sample) + "</Sample></K2_Zone>";
}
} // namespace

TEST(Kontakt, NcwMatchesReferenceWav) {
    for (const char* name : {"16-bit-stereo", "24-bit-mono", "testfile-onezero-16-bit-stereo", "testfile-onezero-16-bit-stereo-multiblock"}) {
        AudioData ncw, wav;
        std::string error;
        CHECK(isNcwFile(kFixtures + name + ".ncw"));
        CHECK(loadAudioFile(kFixtures + name + ".ncw", ncw, error));
        CHECK(loadWavOrAiff(kFixtures + name + ".wav", wav, error));
        CHECK(ncw.sampleRate == wav.sampleRate && ncw.channels.size() == wav.channels.size());
        CHECK(ncw.frames() > 0 && ncw.frames() <= wav.frames()); // some references keep the padded last block
        size_t different = 0;
        for (size_t c = 0; c < ncw.channels.size() && c < wav.channels.size(); ++c)
            for (size_t i = 0; i < std::min(ncw.frames(), wav.frames()); ++i) different += ncw.channels[c][i] != wav.channels[c][i];
        CHECK(different == 0);
    }
}

TEST(Kontakt, NcwRejectsDamage) {
    const auto dir = tempDir("ncw_damage");
    const auto good = slurp(kFixtures + "testfile-onezero-16-bit-stereo-multiblock.ncw");
    AudioData audio;
    std::string error;
    for (size_t cut : {size_t(0), size_t(60), size_t(121), good.size() / 2, good.size() - 1}) {
        spit(dir + "/cut.ncw", {good.begin(), good.begin() + ptrdiff_t(cut)});
        CHECK(!loadNcw(dir + "/cut.ncw", audio, error));
    }
    // Every single-byte change either decodes or fails cleanly (run under the sanitizer in CI).
    for (size_t i = 0; i < good.size(); ++i) {
        auto bad = good;
        bad[i] ^= 0xFF;
        spit(dir + "/flip.ncw", bad);
        if (loadNcw(dir + "/flip.ncw", audio, error)) CHECK(audio.frames() <= 100'000'000u);
    }
}

// A real file saved by Kontakt 6.7.1 (template shipped with ConvertWithMoss): NI container,
// FastLZ compressed sub tree and binary preset chunks. Its samples are placeholders here.
TEST(Kontakt, ReadsKontakt6Instrument) {
    const auto dir = tempDir("nki6");
    fs::copy_file(u8p(kFixtures + "Kontakt680Template.nki"), u8p(dir + "/jam.nki"));
    std::vector<SampleRef> zones;
    std::vector<std::string> warnings;
    std::string error;
    CHECK(!importKontakt(dir + "/jam.nki", zones, warnings, error)); // no samples yet
    CHECK(!warnings.empty());

    // The sample names end in _<midi>_<note>, which gives an independent check of the parsed root keys.
    static constexpr const char* notes[] = {"c", "c#", "d", "d#", "e", "f", "f#", "g", "g#", "a", "a#", "h"}; // German note names
    for (int midi = 0; midi < 128; ++midi) {
        char name[64];
        std::snprintf(name, sizeof name, "FM8 Jam_ms0_%03d_%s%d.wav", midi, notes[midi % 12], midi / 12 - 2);
        spit(dir + "/FM8 Jam Samples/" + name, {0});
    }
    warnings.clear();
    CHECK(importKontakt(dir + "/jam.nki", zones, warnings, error));
    CHECK(zones.size() == 61);
    for (const auto& z : zones) {
        const auto file = u8p(z.path).filename().string();
        CHECK(z.midi == std::stoi(file.substr(file.find("_ms0_") + 5, 3)));
        CHECK(z.loVel == 1 && z.hiVel == 127 && !z.release);
    }
}

TEST(Kontakt, RefusesProtectedAndDamagedInstruments) {
    const auto dir = tempDir("nki_protected");
    auto data = slurp(kFixtures + "Kontakt680Template.nki");
    std::vector<SampleRef> zones;
    std::vector<std::string> warnings;
    std::string error;
    // Encryption item: chunk type 116, version 1, flag byte.
    const uint8_t item[] = {'D', 'S', 'I', 'N', 116, 0, 0, 0, 1, 0, 0, 0};
    const auto at = std::search(data.begin(), data.end(), std::begin(item), std::end(item));
    CHECK(at != data.end());
    if (at != data.end()) {
        auto locked = data;
        // The chunk's own five data bytes (version, flag) close the block; its 64-bit size precedes "DSIN".
        const size_t start = size_t(at - data.begin()) - 8;
        size_t length = 0;
        for (int i = 7; i >= 0; --i) length = (length << 8) | data[start + size_t(i)];
        CHECK(start + length <= data.size() && data[start + length - 1] == 0);
        locked[start + length - 1] = 1;
        spit(dir + "/locked.nki", locked);
        CHECK(!importKontakt(dir + "/locked.nki", zones, warnings, error));
        CHECK(error.find("암호화") != std::string::npos);
    }
    for (size_t cut = 0; cut < data.size(); cut += 97) {
        spit(dir + "/cut.nki", {data.begin(), data.begin() + ptrdiff_t(cut)});
        CHECK(!importKontakt(dir + "/cut.nki", zones, warnings, error));
    }
    for (size_t i = 0; i < data.size(); i += 11) {
        auto bad = data;
        bad[i] ^= 0x5A;
        spit(dir + "/flip.nki", bad);
        importKontakt(dir + "/flip.nki", zones, warnings, error); // must not crash
    }
    CHECK(zones.empty());
}

TEST(Kontakt, ReadsXmlInstruments) {
    const auto dir = tempDir("nki2");
    for (const char* n : {"a.wav", "b.wav", "rel.wav", "muted.wav", "한글 음.ncw"}) spit(dir + "/pcm/" + n, {0});
    const auto group = [](int index, const char* params, const char* extra) {
        return "<K2_Group index=\"" + std::to_string(index) + "\" name=\"g\"><Parameters>" + params + "</Parameters>" + extra + "</K2_Group>";
    };
    const std::string xml = "<?xml version=\"1.0\"?><K2_Container><Programs><K2_Program><Groups>"
        + group(0, "", "")
        + group(1, "<V name=\"releaseTrigger\" value=\"yes\"/>", "")
        + group(2, "<V name=\"muted\" value=\"yes\"/>", "")
        + group(3, "", "<GroupStart><StartCriteria><V name=\"mode\" value=\"cycle_round_robin\"/><V name=\"cycleClass\" value=\"1\"/></StartCriteria></GroupStart>")
        + "</Groups><Zones>" + zoneXml(0, "@d003pcmF-0001005000a.wav", 60, 1, 63, 100, 4000)
        + zoneXml(1, "pcm\\rel.wav", 61, 1, 127, 0, 0) + zoneXml(2, "pcm/muted.wav", 62, 1, 127, 0, 0)
        + zoneXml(3, "D:\\Old\\Place\\b.wav", 63, 64, 127, 0, 0) + zoneXml(0, "@d003pcmF-0001020000%d55c%ae00 %c74c.ncw", 64, 1, 127, 0, 0)
        + "</Zones></K2_Program></Programs></K2_Container>";

    // Kontakt 2 layout: 170 byte header, then zlib. Kontakt 1: 36 bytes.
    std::vector<uint8_t> k2;
    putBig(k2, 0x1290A87F);
    k2.resize(170, 0);
    const auto packed = deflated(xml);
    k2.insert(k2.end(), packed.begin(), packed.end());
    std::vector<uint8_t> k1;
    putBig(k1, 0x5EE56EB3);
    put(k1, 0x24, 4);
    k1.resize(36, 0);
    k1.insert(k1.end(), packed.begin(), packed.end());

    for (const auto* file : {&k2, &k1}) {
        spit(dir + "/x.nki", *file);
        std::vector<SampleRef> zones;
        std::vector<std::string> warnings;
        std::string error;
        CHECK(importKontakt(dir + "/x.nki", zones, warnings, error));
        CHECK(zones.size() == 4);
        if (zones.size() != 4) continue;
        CHECK(zones[0].midi == 60 && zones[0].hiVel == 63 && zones[0].offset == 100 && zones[0].end == 3999);
        CHECK(zones[1].release && zones[1].midi == 61);
        CHECK(zones[2].roundRobin == 1 && zones[2].loVel == 64); // found by name although the stored path is stale
        CHECK(zones[3].path.find("한글 음.ncw") != std::string::npos);
    }
}

TEST(Kontakt, UnpacksContainerMonolith) {
    const auto dir = tempDir("nki_mono");
    const auto nki = slurp(kFixtures + "Kontakt680Template.nki");
    const auto sample = slurp(kFixtures + "testfile-onezero-16-bit-stereo.ncw");
    const std::vector<std::pair<std::string, const std::vector<uint8_t>*>> files = {
        {"FM8 Jam_ms0_071_h3.wav", &sample}, {"..\\..\\FM8 Jam_ms0_072_c4.wav", &sample}, {"jam.nki", &nki}};
    const auto text = [](std::vector<uint8_t>& d, const char* s) { while (*s) d.push_back(uint8_t(*s++)); };
    std::vector<uint8_t> m;
    text(m, "/\\ NI FC MTD  /\\");
    m.resize(m.size() + 248, 0);
    m.resize(m.size() + 8, 0xF0);
    put(m, files.size(), 8);
    put(m, 0, 8);
    text(m, "/\\ NI FC TOC  /\\");
    m.resize(m.size() + 600, 0);
    uint64_t end = 0;
    for (size_t i = 0; i < files.size(); ++i) {
        put(m, i, 8);
        m.resize(m.size() + 16, 0);
        std::vector<uint8_t> wide;
        for (char c : files[i].first) put(wide, uint8_t(c), 2);
        wide.resize(600, 0);
        m.insert(m.end(), wide.begin(), wide.end());
        put(m, 0, 8);
        end += files[i].second->size();
        put(m, end, 8);
    }
    m.resize(m.size() + 8, 0xF1);
    m.resize(m.size() + 16, 0);
    text(m, "/\\ NI FC TOC  /\\");
    m.resize(m.size() + 592, 0);
    for (const auto& f : files) m.insert(m.end(), f.second->begin(), f.second->end());
    spit(dir + "/mono.nki", m);

    std::vector<SampleRef> zones;
    std::vector<std::string> warnings;
    std::string error;
    CHECK(importKontakt(dir + "/mono.nki", zones, warnings, error, dir + "/cache"));
    CHECK(zones.size() == 2);
    for (const auto& z : zones) {
        CHECK(z.path.find("cache") != std::string::npos); // a name with "..\" stays inside the cache
        CHECK(u8p(z.path).parent_path().parent_path() == u8p(dir + "/cache"));
        AudioData audio;
        CHECK(loadAudioFile(z.path, audio, error)); // NCW content is recognised by signature, not extension
    }
}
