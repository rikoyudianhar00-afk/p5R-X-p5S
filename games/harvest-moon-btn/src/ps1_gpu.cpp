#include "ps1_gpu.h"

#include <algorithm>

namespace btn::ps1 {

namespace {
uint16_t rgb24_to_555(uint32_t rgb) {
    const uint16_t r = (rgb >> 19) & 0x1F;
    const uint16_t g = (rgb >> 11) & 0x1F;
    const uint16_t b = (rgb >> 3) & 0x1F;
    return uint16_t(r | (g << 5) | (b << 10));
}
}

Gpu::Gpu() { reset(); }

void Gpu::reset() {
    vram_.fill(0);
    status_ = 0x1C000000u;
    command_count_ = 0;
}

void Gpu::put_pixel(int x, int y, uint16_t color) {
    if (x < 0 || y < 0 || x >= kWidth || y >= kHeight) return;
    vram_[size_t(y) * kWidth + size_t(x)] = color;
}

uint16_t Gpu::pixel(int x, int y) const {
    if (x < 0 || y < 0 || x >= kWidth || y >= kHeight) return 0;
    return vram_[size_t(y) * kWidth + size_t(x)];
}

void Gpu::fill_rect(int x, int y, int width, int height, uint32_t rgb24) {
    const uint16_t color = rgb24_to_555(rgb24);
    for (int yy = std::max(0, y); yy < std::min(kHeight, y + height); ++yy)
        for (int xx = std::max(0, x); xx < std::min(kWidth, x + width); ++xx)
            put_pixel(xx, yy, color);
}

void Gpu::dma_upload(int x, int y, int width, int height, const uint32_t* words, size_t count) {
    if (!words || width <= 0 || height <= 0) return;
    size_t word = 0;
    for (int yy = 0; yy < height; ++yy) {
        for (int xx = 0; xx < width; xx += 2) {
            if (word >= count) return;
            const uint32_t packed = words[word++];
            put_pixel(x + xx, y + yy, uint16_t(packed & 0xFFFF));
            if (xx + 1 < width) put_pixel(x + xx + 1, y + yy, uint16_t(packed >> 16));
        }
    }
}

void Gpu::write_gp0(uint32_t command) {
    ++command_count_;
    const uint8_t op = uint8_t(command >> 24);
    // Core commands needed by the first bring-up tests: VRAM fill and reset/no-op.
    if (op == 0x02) {
        const int x = int(command & 0x3FF);
        const int y = int((command >> 10) & 0x1FF);
        // A complete GP0 fill consumes two following words. The public MVP exposes
        // fill_rect directly; this packet marks the command as accepted for now.
        (void)x; (void)y;
    } else if (op == 0x00) {
        // NOP / cache clear family.
    }
}

void Gpu::write_gp1(uint32_t command) {
    const uint8_t op = uint8_t(command >> 24);
    if (op == 0x00) reset();
    if (op == 0x01) vram_.fill(0);
}

} // namespace btn::ps1
