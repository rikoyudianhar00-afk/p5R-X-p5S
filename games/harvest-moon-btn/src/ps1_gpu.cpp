#include "ps1_gpu.h"

#include <algorithm>
#include <cmath>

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
    draw_mode_ = 0;
    texture_window_x_ = texture_window_y_ = texture_window_mask_x_ = texture_window_mask_y_ = 0;
    draw_area_x0_ = draw_area_y0_ = 0;
    draw_area_x1_ = kWidth - 1; draw_area_y1_ = kHeight - 1;
    draw_offset_x_ = draw_offset_y_ = 0;
    mask_set_ = false;
    mask_check_ = false;
}

void Gpu::put_pixel(int x, int y, uint16_t color) {
    if (x < 0 || y < 0 || x >= kWidth || y >= kHeight) return;
    vram_[size_t(y) * kWidth + size_t(x)] = color;
}

uint16_t Gpu::dither_color(int x, int y, uint16_t color) const {
    if ((draw_mode_ & 0x200u) == 0) return color;
    static constexpr int matrix[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
    const int d = matrix[y & 3][x & 3];
    // The GPU dithers 24-bit intermediate values, then truncates to 5 bits.
    // Re-expand a 5-bit source to the center of its 8-bit bucket before the
    // matrix offset; this avoids the overly strong 5-bit-domain dithering.
    auto q = [d](int v) { return std::clamp(((v << 3) | (v >> 2)) + d, 0, 255) >> 3; };
    return uint16_t(q((color >> 0) & 31) | (q((color >> 5) & 31) << 5) | (q((color >> 10) & 31) << 10) | (color & 0x8000u));
}

void Gpu::put_draw_pixel_rgb(int x, int y, int r, int g, int b, uint16_t flag, bool apply_mask) {
    if (x < 0 || y < 0 || x >= kWidth || y >= kHeight) return;
    const uint16_t old = pixel(x, y);
    if (apply_mask && mask_check_ && (old & 0x8000u)) return;
    static constexpr int matrix[4][4] = {{-4, 0, -3, 1}, {2, -2, 3, -1}, {-3, 1, -4, 0}, {3, -1, 2, -2}};
    const int d = (draw_mode_ & 0x200u) ? matrix[y & 3][x & 3] : 0;
    auto q = [d](int value) { return std::clamp(value + d, 0, 255) >> 3; };
    const uint16_t out = uint16_t(q(r) | (q(g) << 5) | (q(b) << 10) |
        (apply_mask && mask_set_ ? 0x8000u : (flag & 0x8000u)));
    put_pixel(x, y, out);
}

void Gpu::put_draw_pixel(int x, int y, uint16_t color, bool apply_mask) {
    put_draw_pixel_rgb(x, y, ((color & 31) * 255) / 31, (((color >> 5) & 31) * 255) / 31,
                       (((color >> 10) & 31) * 255) / 31, color & 0x8000u, apply_mask);
}

uint16_t Gpu::pixel(int x, int y) const {
    if (x < 0 || y < 0 || x >= kWidth || y >= kHeight) return 0;
    return vram_[size_t(y) * kWidth + size_t(x)];
}

void Gpu::fill_rect(int x, int y, int width, int height, uint32_t rgb24) {
    draw_rect(x, y, width, height, rgb24_to_555(rgb24), false);
}

void Gpu::draw_rect(int x, int y, int width, int height, uint16_t color, bool apply_mask) {
    for (int yy = std::max({0, y, draw_area_y0_}); yy < std::min({kHeight, y + height, draw_area_y1_ + 1}); ++yy)
        for (int xx = std::max({0, x, draw_area_x0_}); xx < std::min({kWidth, x + width, draw_area_x1_ + 1}); ++xx)
            put_draw_pixel(xx, yy, color, apply_mask);
}

uint16_t Gpu::sample_texture(int u, int v, uint16_t clut, int depth) const {
    const int mask_x = int(texture_window_mask_x_) * 8;
    const int mask_y = int(texture_window_mask_y_) * 8;
    if (mask_x) u = (u & ~mask_x) | (int(texture_window_x_) * 8 & mask_x);
    if (mask_y) v = (v & ~mask_y) | (int(texture_window_y_) * 8 & mask_y);
    const int page_x = int(draw_mode_ & 0xfu) * 64;
    const int page_y = int((draw_mode_ >> 4) & 1u) * 256;
    const int tx = (page_x + u) & (kWidth - 1), ty = (page_y + v) & (kHeight - 1);
    uint16_t texel = 0;
    if (depth == 0) {
        const uint16_t word = vram_[size_t(ty) * kWidth + size_t((tx / 4) & (kWidth - 1))];
        const uint8_t index = uint8_t((word >> ((tx & 3) * 4)) & 0xfu);
        const int cx = (clut & 0x3fu) * 16 + index, cy = clut >> 6;
        texel = vram_[size_t(cy & (kHeight - 1)) * kWidth + size_t(cx & (kWidth - 1))];
    } else if (depth == 1) {
        const uint16_t word = vram_[size_t(ty) * kWidth + size_t((tx / 2) & (kWidth - 1))];
        const uint8_t index = uint8_t((word >> ((tx & 1) * 8)) & 0xffu);
        const int cx = (clut & 0x3fu) * 16 + index, cy = clut >> 6;
        texel = vram_[size_t(cy & (kHeight - 1)) * kWidth + size_t(cx & (kWidth - 1))];
    } else {
        texel = vram_[size_t(ty) * kWidth + size_t(tx)];
    }
    return texel;
}

uint16_t Gpu::blend_pixel(uint16_t source, uint16_t destination) const {
    if ((source & 0x8000u) == 0) return source;
    const int mode = int((draw_mode_ >> 5) & 3u);
    auto c = [](uint16_t x, int shift) { return int((x >> shift) & 31); };
    int r, g, b;
    if (mode == 0) { r = (c(source, 0) + c(destination, 0)) / 2; g = (c(source, 5) + c(destination, 5)) / 2; b = (c(source, 10) + c(destination, 10)) / 2; }
    else if (mode == 1) { r = c(source, 0) + c(destination, 0); g = c(source, 5) + c(destination, 5); b = c(source, 10) + c(destination, 10); }
    else if (mode == 2) { r = c(destination, 0) - c(source, 0); g = c(destination, 5) - c(source, 5); b = c(destination, 10) - c(source, 10); }
    else { r = c(destination, 0) + c(source, 0) / 4; g = c(destination, 5) + c(source, 5) / 4; b = c(destination, 10) + c(source, 10) / 4; }
    return uint16_t(std::clamp(r, 0, 31) | (std::clamp(g, 0, 31) << 5) | (std::clamp(b, 0, 31) << 10) | (source & 0x8000u));
}

uint32_t Gpu::blend_rgb(uint32_t source_rgb, uint16_t source_flags, uint16_t destination, bool force_abe) const {
    const int sr = int(source_rgb & 0xffu), sg = int((source_rgb >> 8) & 0xffu), sb = int((source_rgb >> 16) & 0xffu);
    const int dr = ((destination >> 0) & 31) * 255 / 31;
    const int dg = ((destination >> 5) & 31) * 255 / 31;
    const int db = ((destination >> 10) & 31) * 255 / 31;
    if (!force_abe && (source_flags & 0x8000u) == 0)
        return source_rgb | (uint32_t(source_flags & 0x8000u) << 9);
    const int mode = int((draw_mode_ >> 5) & 3u);
    int r, g, b;
    if (mode == 0) { r = (sr + dr) / 2; g = (sg + dg) / 2; b = (sb + db) / 2; }
    else if (mode == 1) { r = sr + dr; g = sg + dg; b = sb + db; }
    else if (mode == 2) { r = dr - sr; g = dg - sg; b = db - sb; }
    else { r = dr + sr / 4; g = dg + sg / 4; b = db + sb / 4; }
    return uint32_t(std::clamp(r, 0, 255)) | (uint32_t(std::clamp(g, 0, 255)) << 8) |
           (uint32_t(std::clamp(b, 0, 255)) << 16) | (uint32_t(source_flags & 0x8000u) << 9);
}

void Gpu::draw_gouraud_triangle(int x0, int y0, int x1, int y1, int x2, int y2,
                                 uint32_t c0, uint32_t c1, uint32_t c2, bool semi_transparent) {
    const int min_x = std::max({0, draw_area_x0_, std::min({x0, x1, x2})});
    const int max_x = std::min({kWidth - 1, draw_area_x1_, std::max({x0, x1, x2})});
    const int min_y = std::max({0, draw_area_y0_, std::min({y0, y1, y2})});
    const int max_y = std::min({kHeight - 1, draw_area_y1_, std::max({y0, y1, y2})});
    const int area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (area == 0) return;
    auto channel = [](uint32_t c, int shift) { return int((c >> shift) & 0xffu); };
    for (int y = min_y; y <= max_y; ++y) for (int x = min_x; x <= max_x; ++x) {
        const int e2 = (x1 - x0) * (y - y0) - (y1 - y0) * (x - x0);
        const int e0 = (x2 - x1) * (y - y1) - (y2 - y1) * (x - x1);
        const int e1 = (x0 - x2) * (y - y2) - (y0 - y2) * (x - x2);
        if (!((area > 0 && e0 >= 0 && e1 >= 0 && e2 >= 0) || (area < 0 && e0 <= 0 && e1 <= 0 && e2 <= 0))) continue;
        auto interp = [&](int shift) { return std::clamp((e0 * channel(c0, shift) + e1 * channel(c1, shift) + e2 * channel(c2, shift)) / area, 0, 255); };
        const int r = interp(0), g = interp(8), b = interp(16);
        if (semi_transparent) {
            const uint32_t blended = blend_rgb(uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16), 0, pixel(x, y), true);
            put_draw_pixel_rgb(x, y, int(blended & 0xffu), int((blended >> 8) & 0xffu), int((blended >> 16) & 0xffu), uint16_t(blended >> 9));
        } else {
            put_draw_pixel_rgb(x, y, r, g, b);
        }
    }
}

void Gpu::draw_textured_triangle(int x0, int y0, int u0, int v0, int x1, int y1, int u1, int v1,
                                 int x2, int y2, int u2, int v2, uint16_t clut, int depth,
                                 uint32_t c0, uint32_t c1, uint32_t c2) {
    const int min_x = std::max({0, draw_area_x0_, std::min({x0, x1, x2})});
    const int max_x = std::min({kWidth - 1, draw_area_x1_, std::max({x0, x1, x2})});
    const int min_y = std::max({0, draw_area_y0_, std::min({y0, y1, y2})});
    const int max_y = std::min({kHeight - 1, draw_area_y1_, std::max({y0, y1, y2})});
    const int area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (area == 0) return;
    auto channel = [](uint32_t c, int shift) { return int((c >> shift) & 0xffu); };
    for (int y = min_y; y <= max_y; ++y) for (int x = min_x; x <= max_x; ++x) {
        const int e2 = (x1 - x0) * (y - y0) - (y1 - y0) * (x - x0);
        const int e0 = (x2 - x1) * (y - y1) - (y2 - y1) * (x - x1);
        const int e1 = (x0 - x2) * (y - y2) - (y0 - y2) * (x - x2);
        if (!((area > 0 && e0 >= 0 && e1 >= 0 && e2 >= 0) || (area < 0 && e0 <= 0 && e1 <= 0 && e2 <= 0))) continue;
        const int u = (e0 * u0 + e1 * u1 + e2 * u2) / area, v = (e0 * v0 + e1 * v1 + e2 * v2) / area;
        uint16_t texel = sample_texture(u, v, clut, depth);
        if ((texel & 0x7fffu) == 0) continue;
        const int r = std::clamp((e0 * channel(c0, 0) + e1 * channel(c1, 0) + e2 * channel(c2, 0)) / area, 0, 255);
        const int g = std::clamp((e0 * channel(c0, 8) + e1 * channel(c1, 8) + e2 * channel(c2, 8)) / area, 0, 255);
        const int b = std::clamp((e0 * channel(c0, 16) + e1 * channel(c1, 16) + e2 * channel(c2, 16)) / area, 0, 255);
        const int tr = std::clamp((((texel >> 0) & 31) * 255 / 31) * r / 128, 0, 255);
        const int tg = std::clamp((((texel >> 5) & 31) * 255 / 31) * g / 128, 0, 255);
        const int tb = std::clamp((((texel >> 10) & 31) * 255 / 31) * b / 128, 0, 255);
        if (texel & 0x8000u) {
            const uint32_t blended = blend_rgb(uint32_t(tr) | (uint32_t(tg) << 8) | (uint32_t(tb) << 16), texel, pixel(x, y));
            put_draw_pixel_rgb(x, y, int(blended & 0xffu), int((blended >> 8) & 0xffu), int((blended >> 16) & 0xffu), uint16_t(blended >> 9));
        } else {
            put_draw_pixel_rgb(x, y, tr, tg, tb, texel & 0x8000u);
        }
    }
}

void Gpu::draw_textured_triangle_perspective(const PerspectiveVertex& a, const PerspectiveVertex& b,
                                             const PerspectiveVertex& c, uint16_t clut, int depth) {
    const int x0 = int(std::lround(a.x)), y0 = int(std::lround(a.y));
    const int x1 = int(std::lround(b.x)), y1 = int(std::lround(b.y));
    const int x2 = int(std::lround(c.x)), y2 = int(std::lround(c.y));
    const int min_x = std::max({0, draw_area_x0_, std::min({x0, x1, x2})});
    const int max_x = std::min({kWidth - 1, draw_area_x1_, std::max({x0, x1, x2})});
    const int min_y = std::max({0, draw_area_y0_, std::min({y0, y1, y2})});
    const int max_y = std::min({kHeight - 1, draw_area_y1_, std::max({y0, y1, y2})});
    const int area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (area == 0 || a.w == 0 || b.w == 0 || c.w == 0) return;
    auto ch = [](uint32_t color, int shift) { return float((color >> shift) & 0xffu); };
    const float rw0 = 1.0f / a.w, rw1 = 1.0f / b.w, rw2 = 1.0f / c.w;
    for (int y = min_y; y <= max_y; ++y) for (int x = min_x; x <= max_x; ++x) {
        const int e2 = (x1 - x0) * (y - y0) - (y1 - y0) * (x - x0);
        const int e0 = (x2 - x1) * (y - y1) - (y2 - y1) * (x - x1);
        const int e1 = (x0 - x2) * (y - y2) - (y0 - y2) * (x - x2);
        if (!((area > 0 && e0 >= 0 && e1 >= 0 && e2 >= 0) || (area < 0 && e0 <= 0 && e1 <= 0 && e2 <= 0))) continue;
        const float p0 = float(e0) / area, p1 = float(e1) / area, p2 = float(e2) / area;
        const float invw = p0 * rw0 + p1 * rw1 + p2 * rw2;
        const int u = int(std::lround((p0 * a.u * rw0 + p1 * b.u * rw1 + p2 * c.u * rw2) / invw));
        const int v = int(std::lround((p0 * a.v * rw0 + p1 * b.v * rw1 + p2 * c.v * rw2) / invw));
        uint16_t texel = sample_texture(u, v, clut, depth);
        if ((texel & 0x7fffu) == 0) continue;
        const float r = std::clamp((p0 * ch(a.color, 0) * rw0 + p1 * ch(b.color, 0) * rw1 + p2 * ch(c.color, 0) * rw2) / invw, 0.0f, 255.0f);
        const float g = std::clamp((p0 * ch(a.color, 8) * rw0 + p1 * ch(b.color, 8) * rw1 + p2 * ch(c.color, 8) * rw2) / invw, 0.0f, 255.0f);
        const float bl = std::clamp((p0 * ch(a.color, 16) * rw0 + p1 * ch(b.color, 16) * rw1 + p2 * ch(c.color, 16) * rw2) / invw, 0.0f, 255.0f);
        const int tr = std::clamp((((texel >> 0) & 31) * 255 / 31) * int(r) / 128, 0, 255);
        const int tg = std::clamp((((texel >> 5) & 31) * 255 / 31) * int(g) / 128, 0, 255);
        const int tb = std::clamp((((texel >> 10) & 31) * 255 / 31) * int(bl) / 128, 0, 255);
        if (texel & 0x8000u) {
            const uint32_t blended = blend_rgb(uint32_t(tr) | (uint32_t(tg) << 8) | (uint32_t(tb) << 16), texel, pixel(x, y));
            put_draw_pixel_rgb(x, y, int(blended & 0xffu), int((blended >> 8) & 0xffu), int((blended >> 16) & 0xffu), uint16_t(blended >> 9));
        } else {
            put_draw_pixel_rgb(x, y, tr, tg, tb, texel & 0x8000u);
        }
    }
}

void Gpu::draw_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t color, bool semi_transparent) {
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
            (area < 0 && w0 <= 0 && w1 <= 0 && w2 <= 0)) {
            const int r = int(color & 0xffu), g = int((color >> 8) & 0xffu), b = int((color >> 16) & 0xffu);
            if (semi_transparent) {
                const uint32_t blended = blend_rgb(color & 0xffffffu, 0, pixel(x, y), true);
                put_draw_pixel_rgb(x, y, int(blended & 0xffu), int((blended >> 8) & 0xffu), int((blended >> 16) & 0xffu), uint16_t(blended >> 9));
            } else {
                put_draw_pixel_rgb(x, y, r, g, b);
            }
        }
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
        packet_expected_ = op == 0x02 ? 3 : op == 0x20 || op == 0x22 ? 4 : op == 0x28 || op == 0x2a ? 5 :
            op == 0x24 || op == 0x25 || op == 0x26 ? 7 : op == 0x2c || op == 0x2d || op == 0x2e ? 9 :
            op == 0x30 || op == 0x32 ? 6 : op == 0x34 || op == 0x35 || op == 0x36 || op == 0x37 ? 9 : op == 0x38 || op == 0x3a ? 8 : op == 0x3c || op == 0x3d || op == 0x3e || op == 0x3f ? 12 :
            op == 0x60 ? 3 : op == 0x64 || op == 0x65 || op == 0x66 ? 4 : op == 0xa0 ? 3 : 1;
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
    if (op == 0xe1) draw_mode_ = packet_[0] & 0x00ffffffu;
    else if (op == 0xe2) {
        texture_window_mask_x_ = uint8_t(packet_[0] & 0x1fu); texture_window_mask_y_ = uint8_t((packet_[0] >> 5) & 0x1fu);
        texture_window_x_ = uint8_t((packet_[0] >> 10) & 0x1fu); texture_window_y_ = uint8_t((packet_[0] >> 15) & 0x1fu);
    } else if (op == 0xe3) {
        draw_area_x0_ = int(packet_[0] & 0x3ffu); draw_area_y0_ = int((packet_[0] >> 10) & 0x1ffu);
    } else if (op == 0xe4) {
        draw_area_x1_ = int(packet_[0] & 0x3ffu); draw_area_y1_ = int((packet_[0] >> 10) & 0x1ffu);
    } else if (op == 0xe5) {
        draw_offset_x_ = int(packet_[0] & 0x7ffu); if (draw_offset_x_ & 0x400) draw_offset_x_ -= 0x800;
        draw_offset_y_ = int((packet_[0] >> 11) & 0x7ffu); if (draw_offset_y_ & 0x400) draw_offset_y_ -= 0x800;
    } else if (op == 0xe6) {
        mask_set_ = (packet_[0] & 1u) != 0;
        mask_check_ = (packet_[0] & 2u) != 0;
    }
    auto coord = [](uint32_t word, int& x, int& y) {
        x = int(word & 0x7ffu); if (x & 0x400) x -= 0x800;
        y = int((word >> 16) & 0x7ffu); if (y & 0x400) y -= 0x800;
    };
    if (op == 0x02 && packet_.size() == 3) {
        int x, y; coord(packet_[1], x, y);
        draw_rect(x, y, int(packet_[2] & 0x3ffu), int((packet_[2] >> 16) & 0x1ffu), color, false);
    } else if (op == 0x60 && packet_.size() == 3) {
        int x, y; coord(packet_[1], x, y);
        draw_rect(x, y, int(packet_[2] & 0x3ffu), int((packet_[2] >> 16) & 0x1ffu), color);
    } else if ((op == 0x64 || op == 0x65 || op == 0x66) && packet_.size() >= 4) {
        int x, y; coord(packet_[1], x, y);
        const int width = int(packet_[3] & 0x3ffu), height = int((packet_[3] >> 16) & 0x1ffu);
        const int u0 = int(packet_[2] & 0xffu), v0 = int((packet_[2] >> 8) & 0xffu);
        const uint16_t clut = uint16_t(packet_[2] >> 16);
        const int depth = op == 0x64 ? 0 : op == 0x65 ? 1 : 2;
        for (int row = 0; row < height; ++row) for (int col = 0; col < width; ++col) {
            const uint16_t texel = sample_texture(u0 + col, v0 + row, clut, depth);
            if ((texel & 0x7fffu) == 0) continue;
            const int dx = x + col + draw_offset_x_, dy = y + row + draw_offset_y_;
            if (dx < draw_area_x0_ || dx > draw_area_x1_ || dy < draw_area_y0_ || dy > draw_area_y1_) continue;
            if (texel & 0x8000u) {
                const uint32_t source_rgb = uint32_t(((texel >> 0) & 31) * 255 / 31) |
                    (uint32_t(((texel >> 5) & 31) * 255 / 31) << 8) |
                    (uint32_t(((texel >> 10) & 31) * 255 / 31) << 16);
                const uint32_t blended = blend_rgb(source_rgb, texel, pixel(dx, dy));
                put_draw_pixel_rgb(dx, dy, int(blended & 0xffu), int((blended >> 8) & 0xffu), int((blended >> 16) & 0xffu), uint16_t(blended >> 9));
            } else {
                put_draw_pixel_rgb(dx, dy, ((texel >> 0) & 31) * 255 / 31, ((texel >> 5) & 31) * 255 / 31,
                                   ((texel >> 10) & 31) * 255 / 31, texel & 0x8000u);
            }
        }
    } else if ((op == 0x24 || op == 0x25 || op == 0x26) && packet_.size() >= 7) {
        int x0, y0, x1, y1, x2, y2; coord(packet_[1], x0, y0); coord(packet_[3], x1, y1); coord(packet_[5], x2, y2);
        const int depth = op - 0x24;
        draw_textured_triangle(x0, y0, int(packet_[2] & 0xffu), int((packet_[2] >> 8) & 0xffu),
            x1, y1, int(packet_[4] & 0xffu), int((packet_[4] >> 8) & 0xffu),
            x2, y2, int(packet_[6] & 0xffu), int((packet_[6] >> 8) & 0xffu), uint16_t(packet_[2] >> 16), depth,
            packet_[0] & 0xffffffu, packet_[0] & 0xffffffu, packet_[0] & 0xffffffu);
    } else if ((op == 0x2c || op == 0x2d || op == 0x2e) && packet_.size() >= 9) {
        int x0, y0, x1, y1, x2, y2, x3, y3; coord(packet_[1], x0, y0); coord(packet_[3], x1, y1); coord(packet_[5], x2, y2); coord(packet_[7], x3, y3);
        const int depth = op - 0x2c; const uint16_t clut = uint16_t(packet_[2] >> 16);
        draw_textured_triangle(x0, y0, int(packet_[2] & 0xffu), int((packet_[2] >> 8) & 0xffu), x1, y1, int(packet_[4] & 0xffu), int((packet_[4] >> 8) & 0xffu), x2, y2, int(packet_[6] & 0xffu), int((packet_[6] >> 8) & 0xffu), clut, depth, color, color, color);
        draw_textured_triangle(x0, y0, int(packet_[2] & 0xffu), int((packet_[2] >> 8) & 0xffu), x2, y2, int(packet_[6] & 0xffu), int((packet_[6] >> 8) & 0xffu), x3, y3, int(packet_[8] & 0xffu), int((packet_[8] >> 8) & 0xffu), clut, depth, color, color, color);
    } else if ((op == 0x30 || op == 0x32) && packet_.size() >= 6) {
        int x0, y0, x1, y1, x2, y2; coord(packet_[1], x0, y0); coord(packet_[3], x1, y1); coord(packet_[5], x2, y2);
        draw_gouraud_triangle(x0, y0, x1, y1, x2, y2, packet_[0] & 0xffffffu, packet_[2] & 0xffffffu, packet_[4] & 0xffffffu, op == 0x32);
    } else if ((op == 0x38 || op == 0x3a) && packet_.size() >= 8) {
        int x0, y0, x1, y1, x2, y2, x3, y3; coord(packet_[1], x0, y0); coord(packet_[3], x1, y1); coord(packet_[5], x2, y2); coord(packet_[7], x3, y3);
        draw_gouraud_triangle(x0, y0, x1, y1, x2, y2, packet_[0] & 0xffffffu, packet_[2] & 0xffffffu, packet_[4] & 0xffffffu, op == 0x3a);
        draw_gouraud_triangle(x0, y0, x2, y2, x3, y3, packet_[0] & 0xffffffu, packet_[4] & 0xffffffu, packet_[6] & 0xffffffu, op == 0x3a);
    } else if ((op == 0x34 || op == 0x35 || op == 0x36 || op == 0x37) && packet_.size() >= 9) {
        int x0, y0, x1, y1, x2, y2; coord(packet_[1], x0, y0); coord(packet_[4], x1, y1); coord(packet_[7], x2, y2);
        const int depth = op - 0x34;
        draw_textured_triangle(x0, y0, int(packet_[2] & 0xffu), int((packet_[2] >> 8) & 0xffu), x1, y1, int(packet_[5] & 0xffu), int((packet_[5] >> 8) & 0xffu), x2, y2, int(packet_[8] & 0xffu), int((packet_[8] >> 8) & 0xffu), uint16_t(packet_[2] >> 16), depth, packet_[0] & 0xffffffu, packet_[3] & 0xffffffu, packet_[6] & 0xffffffu);
    } else if ((op == 0x3c || op == 0x3d || op == 0x3e || op == 0x3f) && packet_.size() >= 12) {
        const int depth = op - 0x3c; int x0, y0, x1, y1, x2, y2, x3, y3;
        coord(packet_[1], x0, y0); coord(packet_[4], x1, y1); coord(packet_[7], x2, y2); coord(packet_[10], x3, y3);
        draw_textured_triangle(x0, y0, int(packet_[2] & 0xffu), int((packet_[2] >> 8) & 0xffu), x1, y1, int(packet_[5] & 0xffu), int((packet_[5] >> 8) & 0xffu), x2, y2, int(packet_[8] & 0xffu), int((packet_[8] >> 8) & 0xffu), uint16_t(packet_[2] >> 16), depth, packet_[0] & 0xffffffu, packet_[3] & 0xffffffu, packet_[6] & 0xffffffu);
        draw_textured_triangle(x0, y0, int(packet_[2] & 0xffu), int((packet_[2] >> 8) & 0xffu), x2, y2, int(packet_[8] & 0xffu), int((packet_[8] >> 8) & 0xffu), x3, y3, int(packet_[11] & 0xffu), int((packet_[11] >> 8) & 0xffu), uint16_t(packet_[2] >> 16), depth, packet_[0] & 0xffffffu, packet_[6] & 0xffffffu, packet_[9] & 0xffffffu);
    } else if ((op == 0x20 || op == 0x22) && packet_.size() >= 4) {
        int x0, y0, x1, y1, x2, y2;
        coord(packet_[1], x0, y0); coord(packet_[2], x1, y1); coord(packet_[3], x2, y2);
        draw_triangle(x0, y0, x1, y1, x2, y2, packet_[0] & 0xffffffu, op == 0x22);
    } else if ((op == 0x28 || op == 0x2a) && packet_.size() >= 5) {
        int x0, y0, x1, y1, x2, y2, x3, y3;
        coord(packet_[1], x0, y0); coord(packet_[2], x1, y1); coord(packet_[3], x2, y2); coord(packet_[4], x3, y3);
        draw_triangle(x0, y0, x1, y1, x2, y2, packet_[0] & 0xffffffu, op == 0x2a);
        draw_triangle(x0, y0, x2, y2, x3, y3, packet_[0] & 0xffffffu, op == 0x2a);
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
