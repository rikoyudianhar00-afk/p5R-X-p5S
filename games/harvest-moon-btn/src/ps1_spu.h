#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace btn::ps1 {

class Spu {
public:
    static constexpr int kVoiceCount = 24;
    static constexpr size_t kRamBytes = 512 * 1024;
    static constexpr int kSampleRate = 44100;

    struct Voice {
        uint16_t volume_left = 0;
        uint16_t volume_right = 0;
        uint16_t pitch = 0x1000;
        uint16_t start = 0;
        uint16_t adsr = 0;
        bool active = false;
        uint32_t cursor = 0;
    };

    Spu();
    void reset();
    void write_voice_register(int voice, int offset, uint16_t value);
    void write_control(uint16_t value);
    void write_ram(uint32_t address, const uint8_t* data, size_t size);
    void key_on(uint32_t mask);
    void key_off(uint32_t mask);
    void mix(int16_t* stereo, size_t frames);
    const Voice& voice(int i) const { return voices_[size_t(i)]; }
    bool enabled() const { return enabled_; }

private:
    std::array<Voice, kVoiceCount> voices_{};
    std::vector<uint8_t> ram_;
    bool enabled_ = false;
};

} // namespace btn::ps1
