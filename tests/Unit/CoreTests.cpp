#include "TestFramework.h"
#include "Core/Common.h"
#include "Core/Sha256.h"
#include "Core/Json.h"
#include "MeasurementEngine/AudioFile.h"
#include "MeasurementEngine/Mapping.h"
#include "MIDI/MidiEvent.h"
#include "Presets/PresetLibrary.h"
#include "SynthesisEngine/Parameters.h"
#include <fstream>
#include <limits>

using namespace sfim;

TEST(Unit, JsonRoundTripAndRejection) {
    Json j = Json::object();
    j.set("a", 1.5).set("s", "q\"\\\n\xED\x94\xBC").set("b", true);
    Json out; std::string err;
    CHECK(Json::parse(j.dump(), out, err));
    CHECK(out["s"].str() == "q\"\\\n\xED\x94\xBC");
    CHECK_NEAR(out["a"].num(), 1.5, 1e-9);
    for (const char* bad : {"{", "[1,]", "{\"a\":}", "1 2", "\"x", "nan", ""}) CHECK(!Json::parse(bad, out, err));
    for (const auto& bad : {R"("\q")", R"("\uD800")", R"("\uDC00")",
                            R"("\uD800\u0041")", "[01]", "[.5]", "[1.]", "[+1]", "[1e]"})
        CHECK(!Json::parse(bad, out, err));
    const std::string control = std::string("\"a\n b\"");
    CHECK(!Json::parse(control, out, err));
    // Kept outside CHECK: MSVC rejects surrogate escapes in a stringized raw literal (C3850).
    const std::string surrogatePair = R"("\uD83D\uDE03")";
    CHECK(Json::parse(surrogatePair, out, err));
    CHECK(out.str() == "\xF0\x9F\x98\x83");
    CHECK(err.empty());
    Json unchanged(42);
    CHECK(!Json::parse("[1,]", unchanged, err));
    CHECK_NEAR(unchanged.num(), 42, 0);
    CHECK(!Json::parse(std::string(5000, '['), out, err));
}

TEST(Unit, ProfileSerializationAndIntegrity) {
    const auto p = makeDefaultPiano();
    std::string err;
    CHECK(p.validate(err));
    const auto text = p.serialize();
    InstrumentProfile q;
    CHECK(InstrumentProfile::deserialize(text, q, err));
    CHECK(q.notes.size() == p.notes.size());
    CHECK_NEAR(q.notes[10].f0, p.notes[10].f0, 1e-3);
    CHECK_NEAR(q.notes[10].bridgeCoupling, p.notes[10].bridgeCoupling, 1e-7);
    auto corrupt = text;
    corrupt[corrupt.size() / 2] ^= 1;
    CHECK(!InstrumentProfile::deserialize(corrupt, q, err));
    CHECK(!InstrumentProfile::deserialize("garbage", q, err));
    auto invalid = p;
    invalid.notes[0].f0 = -1;
    CHECK(!invalid.validate(err));
    invalid = p; invalid.mechanical.pedalHz = std::numeric_limits<float>::quiet_NaN();
    CHECK(!invalid.validate(err));
    invalid = p; invalid.qualityScore = 1.5f;
    CHECK(!invalid.validate(err));
    invalid = p; invalid.notes[0].bridgeCoupling = 0.05f;
    CHECK(!invalid.validate(err));
    invalid = p; invalid.name = "bad\nname";
    CHECK(!invalid.validate(err));
}

TEST(Unit, AllBuiltInInstrumentsAreValid) {
    std::string err;
    for (const auto& p : {makeDefaultPiano(), makeElectricPiano(), makeDrawbarOrgan(), makeNylonGuitar()})
        CHECK(p.validate(err));
}

TEST(Unit, ProfileInterpolationCoversKeyboard) {
    const auto p = makeDefaultPiano();
    NoteModel m;
    for (int key = 0; key < 128; ++key)
        for (const float v : {0.01f, 0.5f, 1.0f}) {
            p.build(key, v, 0, m);
            CHECK(m.partialCount > 0);
            CHECK(std::isfinite(m.f0) && m.f0 > 0);
        }
    p.build(69, 0.6f, 0, m);
    CHECK_NEAR(1200 * std::log2(m.f0 / 440.0), 0, 8);
}

TEST(Unit, NoteNamesAndFileNames) {
    CHECK(parseNoteName("C4") == 60);
    CHECK(parseNoteName("A0") == 21);
    CHECK(parseNoteName("F#3") == 54);
    CHECK(parseNoteName("Bb2") == 46);
    CHECK(parseNoteName("C-1") == 0);
    CHECK(parseNoteName("H2") == -1);
    CHECK(parseNoteName("close") == -1);
    const auto s = mappingFromFileName("Piano_C#4_v100_rr2.wav");
    CHECK(s.midi == 61); CHECK(s.loVel == 100); CHECK(s.roundRobin == 1); CHECK(!s.release);
    CHECK(mappingFromFileName("rel_A3.wav").release);
    std::vector<SampleRef> v{mappingFromFileName("C4_v1.wav"), mappingFromFileName("C4_v2.wav")};
    assignLayerRanges(v);
    CHECK(v[0].hiVel < v[1].hiVel); CHECK(v[1].hiVel == 127);
}

TEST(Unit, SfzAndCsvMapping) {
    const auto dir = tempDir("sfz");
    {
        std::ofstream f(dir + "/a.sfz");
        f << "// c\n<control> default_path=My Samples\\\n<global> lovel=1\n<group> hivel=64 seq_position=2\n"
             "<region> sample=Grand C4.wav key=c4\n<region> sample=x.wav lokey=62 pitch_keycenter=D4 lovel=65 hivel=127 trigger=release\n";
    }
    std::vector<SampleRef> v; std::vector<std::string> w; std::string err;
    CHECK(parseSfz(dir + "/a.sfz", v, w, err));
    CHECK(v.size() == 2);
    if (v.size() == 2) {
        CHECK(v[0].midi == 60); CHECK(v[0].hiVel == 64); CHECK(v[0].roundRobin == 1);
        CHECK(v[0].path.find("My Samples") != std::string::npos);
        CHECK(v[1].midi == 62); CHECK(v[1].release); CHECK(v[1].loVel == 65);
    }
    CHECK(saveMappingCsv(dir + "/m.csv", v, err));
    std::vector<SampleRef> back;
    CHECK(loadMappingCsv(dir + "/m.csv", back, err));
    CHECK(back.size() == v.size() && back[1].path == v[1].path && back[1].release);
}

TEST(Unit, PresetLibraryOperations) {
    PresetLibrary lib;
    lib.setDirectory(tempDir("presets"));
    const int builtIn = int(lib.all().size());
    CHECK(builtIn == 4);
    std::string err;
    CHECK(!lib.remove(0, err));
    CHECK(lib.duplicate(0, err));
    CHECK(int(lib.all().size()) == builtIn + 1);
    CHECK(lib.rename(builtIn, "My Grand", err));
    CHECK(lib.search("my gr", "", false).size() == 1);
    CHECK(lib.toggleFavorite(builtIn, err));
    CHECK(lib.search("", "", true).size() == 1);
    CHECK(lib.search("", "Organ", false).size() == 1);
    InstrumentProfile p;
    CHECK(lib.load(builtIn, p, err));
    CHECK(p.name == "My Grand");
    CHECK(lib.rename(builtIn, "My Grand", err)); // no-op rename is safe
    CHECK(lib.remove(builtIn, err));
    CHECK(int(lib.all().size()) == builtIn);
    auto unusual = makeDefaultPiano(); unusual.name = "CON";
    CHECK(lib.add(unusual, err));
    unusual.name = std::string(78, 'a') + "피아노"; // never split a UTF-8 character at the filename limit
    CHECK(lib.add(unusual, err));
    CHECK(int(lib.all().size()) == builtIn + 2);
}

TEST(Unit, WavRoundTripAndBadInput) {
    const auto dir = tempDir("wav");
    AudioData a; a.sampleRate = 48000; a.channels = {{0.0f, 0.5f, -0.25f}, {1.0f, -1.0f, 0.125f}};
    AudioData b; std::string err;
    CHECK(writeWav(dir + "/a.wav", a, err));
    CHECK(loadWavOrAiff(dir + "/a.wav", b, err));
    CHECK(b.channels == a.channels && b.sampleRate == 48000);
    { std::ofstream f(dir + "/bad.wav", std::ios::binary); f << "RIFF" << std::string(100, 'x'); }
    CHECK(!loadWavOrAiff(dir + "/bad.wav", b, err));
    CHECK(!loadWavOrAiff(dir + "/missing.wav", b, err));
    AudioData mismatched; mismatched.sampleRate = 48000; mismatched.channels = {{0.1f, 0.2f}, {0.3f}};
    CHECK(!writeWav(dir + "/mismatched.wav", mismatched, err));
    const auto safeMono = mismatched.mono();
    CHECK(safeMono.size() == 2);
    CHECK_NEAR(safeMono[0], 0.2, 1e-6);
    CHECK_NEAR(safeMono[1], 0.1, 1e-6);
    AudioData nonFinite; nonFinite.sampleRate = 48000; nonFinite.channels = {{0.25f, std::numeric_limits<float>::quiet_NaN()}};
    CHECK(writeWav(dir + "/sanitized.wav", nonFinite, err));
    CHECK(loadWavOrAiff(dir + "/sanitized.wav", b, err));
    CHECK(b.channels[0].size() == 2 && std::isfinite(b.channels[0][1]));
    CHECK_NEAR(b.channels[0][0], 0.25, 1e-6);
    CHECK_NEAR(b.channels[0][1], 0.0, 1e-6);
}

TEST(Unit, ParametersClampAndRejectNan) {
    Parameters p;
    p.set(Param::Brightness, 5.0f);
    CHECK_NEAR(p.get(Param::Brightness), 1.0, 0);
    p.set(Param::Brightness, std::nanf(""));
    CHECK_NEAR(p.get(Param::Brightness), 1.0, 0);
    p.set(static_cast<Param>(-1), 0.75f);
    p.set(static_cast<Param>(kNumParams), 0.75f);
    CHECK_NEAR(p.get(static_cast<Param>(-1)), 0.0, 0);
    CHECK_NEAR(p.get(static_cast<Param>(kNumParams)), 0.0, 0);
}

TEST(Unit, MidiEventChannelAndDataAreClamped) {
    const auto on = MidiEvent::noteOn(200, -4, 17, 16);
    CHECK(on.status == 0x9F);
    CHECK(on.channel() == 16);
    CHECK(on.data1 == 127 && on.data2 == 0);
    const auto off = MidiEvent::noteOff(-4, 0, 0);
    CHECK(off.status == 0x80 && off.channel() == 1 && off.data1 == 0);
    const auto cc = MidiEvent::controller(140, 150, 0, 7);
    CHECK(cc.status == 0xB6 && cc.channel() == 7 && cc.data1 == 127 && cc.data2 == 127);
    const auto bend = MidiEvent::pitchBend(20000, 0, 3);
    CHECK(bend.status == 0xE2 && bend.channel() == 3);
    CHECK((int(bend.data1) | (int(bend.data2) << 7)) == 16383);
}

TEST(Unit, SpscQueue) {
    SpscQueue<int, 4> q;
    for (int i = 0; i < 4; ++i) CHECK(q.push(i));
    CHECK(!q.push(9));
    int v = -1;
    for (int i = 0; i < 4; ++i) { CHECK(q.pop(v)); CHECK(v == i); }
    CHECK(!q.pop(v));
}

TEST(Unit, Sha256MatchesKnownVectors) {
    CHECK(Sha256::digest("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(Sha256::digest("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(isSha256Hex(Sha256::digest("SFIM")));
    CHECK(!isSha256Hex("ABC"));
}

TEST(Unit, SfzPreprocessorSlicesAndOffsets) {
    const auto dir = tempDir("sfz_pre");
    std::filesystem::create_directories(dir + "/inc");
    {
        std::ofstream f(dir + "/inc/regions.sfz");
        f << "<region> sample=$DIR/*take.wav key=$KEY offset=100 end=999 /* slice */\n"
             "<region> sample=$DIR/*take.wav key=61 end=-1\n";
    }
    {
        std::ofstream f(dir + "/main.sfz");
        f << "\xEF\xBB\xBF/* header\n   comment */\n#define $DIR samples\n#define $KEY c4\n"
             "<control> note_offset=2\n#include \"inc/regions.sfz\"\n";
    }
    std::vector<SampleRef> v; std::vector<std::string> w; std::string err;
    CHECK(parseSfz(dir + "/main.sfz", v, w, err));
    CHECK(v.size() == 1); // end=-1 disables the second region
    if (v.size() == 1) {
        CHECK(v[0].midi == 62);
        CHECK(v[0].offset == 100); CHECK(v[0].end == 999);
        CHECK(v[0].path.find("*take.wav") != std::string::npos);
    }
    CHECK(saveMappingCsv(dir + "/m.csv", v, err));
    std::vector<SampleRef> back;
    CHECK(loadMappingCsv(dir + "/m.csv", back, err));
    CHECK(back.size() == 1 && back[0].offset == 100 && back[0].end == 999 && back[0].path == v[0].path);
    { std::ofstream f(dir + "/old.csv"); f << "midi,lovel,hivel,rr,release,pedal,mic,path\n60,1,127,0,0,0,,a,b.wav\n"; }
    CHECK(loadMappingCsv(dir + "/old.csv", back, err));
    CHECK(back.size() == 1 && back[0].path == "a,b.wav" && back[0].end == -1);
}

#if SFIM_HAVE_OPUS
TEST(Unit, OpusDecoding) {
    const std::string path = std::string(SFIM_FIXTURE_DIR) + "/tone.opus";
    AudioData a; std::string err;
    CHECK(isOpusFile(path));
    CHECK(loadAudioFile(path, a, err));
    CHECK(a.sampleRate == 48000 && a.channels.size() == 2);
    CHECK(a.frames() > 14000 && a.frames() < 15000); // 0.3 s
    float peak = 0;
    for (const float v : a.channels.empty() ? std::vector<float>{} : a.channels[0]) peak = std::max(peak, std::abs(v));
    CHECK(peak > 0.3f && peak < 0.7f);
    const auto dir = tempDir("opus_bad");
    { std::ofstream f(dir + "/bad.opus", std::ios::binary); f << "OggS" << std::string(24, '\0') << "OpusHead" << std::string(64, 'x'); }
    CHECK(!loadAudioFile(dir + "/bad.opus", a, err));
    CHECK(!err.empty());
}
#endif
