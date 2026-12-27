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
    packet_.clear();
    packet_expected_ = 0;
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
    draw_rect(x, y, width, height, rgb24_to_555(rgb24));
}

void Gpu::draw_rect(int x, int y, int width, int height, uint16_t color) {
    for (int yy = std::max(0, y); yy < std::min(kHeight, y + height); ++yy)
        for (int xx = std::max(0, x); xx < std::min(kWidth, x + width); ++xx)
            put_pixel(xx, yy, color);
}

void Gpu::draw_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color) {
    const int min_x = std::max(0, std::min({x0, x1, x2}));
    const int max_x = std::min(kWidth - 1, std::max({x0, x1, x2}));
    const int min_y = std::max(0, std::min({y0, y1, y2}));
    const int max_y = std::min(kHeight - 1, std::max({y0, y1, y2}));
    const int area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (area == 0) return;
    for (int y = min_y; y <= max_y; ++y) for (int x = min_x; x <= max_x; ++x) {
        const int w0 = (x1 - x0) * (y - y0) - (y1 - y0) * (x - x0);
        const int w1 = (x2 - x1) * (y - y1) - (y2 - y1) * (x - x1);
        const int w2 = (x0 - x2) * (y - y2) - (y0 - y2) * (x - x2);
        if ((area > 0 && w0 >= 0 && w1 >= 0 && w2 >= 0) ||
            (area < 0 && w0 <= 0 && w1 <= 0 && w2 <= 0)) put_pixel(x, y, color);
    }
}

void Gpu::dma_upload(int x, int y, int width, int height, const uint32_t* words, size_t count) {
    if (!words || width <= 0 || height <= 0) return;
    size_t word = 0;
    for (int yy = 0; yy < height; ++yy) for (int xx = 0; xx < width; xx += 2) {
        if (word >= count) return;
        const uint32_t packed = words[word++];
        put_pixel(x + xx, y + yy, uint16_t(packed & 0xFFFF));
        if (xx + 1 < width) put_pixel(x + xx + 1, y + yy, uint16_t(packed >> 16));
    }
}

void Gpu::write_gp0(uint32_t command) {
    ++command_count_;
    if (packet_.empty()) {
        const uint8_t op = uint8_t(command >> 24);
        packet_expected_ = op == 0x02 ? 3 : op == 0x20 ? 4 : op == 0x28 ? 5 :
            op == 0x60 ? 3 : op == 0xa0 ? 3 : 1;
    }
    packet_.push_back(command);
    if (packet_.size() == 3 && (packet_[0] >> 24) == 0xa0) {
        const int width = int(packet_[2] & 0x3ffu), height = int((packet_[2] >> 16) & 0x1ffu);
        packet_expected_ = 3 + (size_t(width) * size_t(height) + 1) / 2;
    }
    if (packet_.size() >= packet_expected_) finish_packet();
}

void Gpu::finish_packet() {
    if (packet_.empty()) return;
    const uint8_t op = uint8_t(packet_[0] >> 24);
    const uint16_t color = rgb24_to_555(packet_[0] & 0x00ffffffu);
    auto coord = [](uint32_t word, int& x, int& y) {
        x = int(word & 0x7ffu); if (x & 0x400) x -= 0x800;
        y = int((word >> 16) & 0x7ffu); if (y & 0x400) y -= 0x800;
    };
    if (op == 0x02 && packet_.size() == 3) {
        int x, y; coord(packet_[1], x, y);
        draw_rect(x, y, int(packet_[2] & 0x3ffu), int((packet_[2] >> 16) & 0x1ffu), color);
    } else if (op == 0x60 && packet_.size() == 3) {
        int x, y; coord(packet_[1], x, y);
        draw_rect(x, y, int(packet_[2] & 0x3ffu), int((packet_[2] >> 16) & 0x1ffu), color);
    } else if (op == 0x20 && packet_.size() >= 4) {
        int x0, y0, x1, y1, x2, y2;
        coord(packet_[1], x0, y0); coord(packet_[2], x1, y1); coord(packet_[3], x2, y2);
        draw_triangle(x0, y0, x1, y1, x2, y2, color);
    } else if (op == 0x28 && packet_.size() >= 5) {
        int x0, y0, x1, y1, x2, y2, x3, y3;
        coord(packet_[1], x0, y0); coord(packet_[2], x1, y1); coord(packet_[3], x2, y2); coord(packet_[4], x3, y3);
        draw_triangle(x0, y0, x1, y1, x2, y2, color);
        draw_triangle(x0, y0, x2, y2, x3, y3, color);
    } else if (op == 0xa0 && packet_.size() >= 3) {
        int x, y; coord(packet_[1], x, y);
        const int width = int(packet_[2] & 0x3ffu), height = int((packet_[2] >> 16) & 0x1ffu);
        for (int row = 0; row < height; ++row) for (int col = 0; col < width; ++col) {
            const size_t n = size_t(row * width + col) / 2;
            if (3 + n >= packet_.size()) break;
            const uint16_t px = uint16_t((packet_[3 + n] >> ((col & 1) * 16)) & 0xffffu);
            put_pixel(x + col, y + row, px);
        }
    }
    packet_.clear();
    packet_expected_ = 0;
}

void Gpu::write_gp1(uint32_t command) {
    const uint8_t op = uint8_t(command >> 24);
    if (op == 0x00) reset();
    else if (op == 0x01) { vram_.fill(0); packet_.clear(); packet_expected_ = 0; }
}

} // namespace btn::ps1
