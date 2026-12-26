#pragma once
#include <algorithm>
#include <cstdint>

namespace sfim {

/** MIDI 1.0 channel-voice event at a sample offset within the current block. */
struct MidiEvent {
    int offset = 0;
    uint8_t status = 0, data1 = 0, data2 = 0;

    static uint8_t withChannel(uint8_t message, int channel) {
        return uint8_t((message & 0xF0u) | (std::clamp(channel, 1, 16) - 1));
    }
    int channel() const { return int(status & 0x0Fu) + 1; }

    // Channel is appended to preserve the original (note, value, offset) call shape.
    static MidiEvent noteOn(int note, int vel, int offset = 0, int channel = 1) {
        return {offset, withChannel(0x90, channel), uint8_t(std::clamp(note, 0, 127)), uint8_t(std::clamp(vel, 0, 127))};
    }
    static MidiEvent noteOff(int note, int offset = 0, int channel = 1) {
        return {offset, withChannel(0x80, channel), uint8_t(std::clamp(note, 0, 127)), 0};
    }
    static MidiEvent controller(int cc, int value, int offset = 0, int channel = 1) {
        return {offset, withChannel(0xB0, channel), uint8_t(std::clamp(cc, 0, 127)), uint8_t(std::clamp(value, 0, 127))};
    }
    static MidiEvent pitchBend(int value14, int offset = 0, int channel = 1) {
        const int value = std::clamp(value14, 0, 16383);
        return {offset, withChannel(0xE0, channel), uint8_t(value & 127), uint8_t((value >> 7) & 127)};
    }
    static MidiEvent programChange(int program, int offset = 0, int channel = 1) {
        return {offset, withChannel(0xC0, channel), uint8_t(std::clamp(program, 0, 127)), 0};
    }
};

} // namespace sfim
