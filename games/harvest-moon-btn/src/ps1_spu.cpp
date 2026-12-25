#include "ps1_spu.h"

#include <algorithm>
#include <cstring>

namespace btn::ps1 {

Spu::Spu() : ram_(kRamBytes) { reset(); }

void Spu::reset() {
    for (auto& v : voices_) v = Voice{};
    std::fill(ram_.begin(), ram_.end(), 0);
    enabled_ = false;
}

void Spu::write_voice_register(int voice, int offset, uint16_t value) {
    if (voice < 0 || voice >= kVoiceCount) return;
    Voice& v = voices_[size_t(voice)];
    switch (offset) {
    case 0x0: v.volume_left = value; break;
    case 0x2: v.volume_right = value; break;
    case 0x4: v.pitch = value ? value : 1; break;
    case 0x6: v.start = value; v.cursor = 0; break;
    case 0x8: v.adsr = value; break;
    default: break;
    }
}

void Spu::write_control(uint16_t value) { enabled_ = (value & 0x40) != 0; }

void Spu::write_ram(uint32_t address, const uint8_t* data, size_t size) {
    if (!data || address >= ram_.size()) return;
    const size_t n = std::min(size, ram_.size() - address);
    std::memcpy(ram_.data() + address, data, n);
}

void Spu::key_on(uint32_t mask) {
    for (int i = 0; i < kVoiceCount; ++i)
        if (mask & (1u << i)) { voices_[size_t(i)].active = true; voices_[size_t(i)].cursor = 0; }
}

void Spu::key_off(uint32_t mask) {
    for (int i = 0; i < kVoiceCount; ++i)
        if (mask & (1u << i)) voices_[size_t(i)].active = false;
}

void Spu::mix(int16_t* stereo, size_t frames) {
    if (!stereo || !enabled_) return;
    for (size_t f = 0; f < frames; ++f) {
        int left = 0, right = 0;
        for (auto& v : voices_) {
            if (!v.active) continue;
            const size_t at = (size_t(v.start) * 8 + (v.cursor >> 12)) % ram_.size();
            const int sample = int(int8_t(ram_[at])) * 256;
            left += sample * int16_t(v.volume_left) / 0x3FFF;
            right += sample * int16_t(v.volume_right) / 0x3FFF;
            v.cursor += v.pitch;
        }
        const auto clamp = [](int x) { return int16_t(std::clamp(x, -32768, 32767)); };
        stereo[f * 2] = clamp(int(stereo[f * 2]) + left);
        stereo[f * 2 + 1] = clamp(int(stereo[f * 2 + 1]) + right);
    }
}

} // namespace btn::ps1
