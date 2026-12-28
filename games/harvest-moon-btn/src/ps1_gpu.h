#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace btn::ps1 {

class Gpu {
public:
    struct PerspectiveVertex { float x, y, u, v, w; uint32_t color; };
    static constexpr int kWidth = 1024;
    static constexpr int kHeight = 512;

    Gpu();
    void reset();
    void write_gp0(uint32_t command);
    void write_gp1(uint32_t command);
    void dma_upload(int x, int y, int width, int height, const uint32_t* words, size_t count);
    void fill_rect(int x, int y, int width, int height, uint32_t rgb24);
    uint16_t pixel(int x, int y) const;
    const std::array<uint16_t, kWidth * kHeight>& vram() const { return vram_; }
    uint32_t gp1_status() const { return status_; }
    uint64_t command_count() const { return command_count_; }
    void draw_textured_triangle_perspective(const PerspectiveVertex& a, const PerspectiveVertex& b,
                                            const PerspectiveVertex& c, uint16_t clut, int depth);

private:
    void put_pixel(int x, int y, uint16_t color);
    void put_draw_pixel(int x, int y, uint16_t color, bool apply_mask = true);
    void put_draw_pixel_rgb(int x, int y, int r, int g, int b, uint16_t flag = 0, bool apply_mask = true);
    uint16_t dither_color(int x, int y, uint16_t color) const;
    void finish_packet();
    void draw_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t color, bool semi_transparent = false);
    void draw_gouraud_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint32_t c0, uint32_t c1, uint32_t c2, bool semi_transparent = false);
    void draw_textured_triangle(int x0, int y0, int u0, int v0, int x1, int y1, int u1, int v1,
                                int x2, int y2, int u2, int v2, uint16_t clut, int depth,
                                uint32_t c0, uint32_t c1, uint32_t c2);
    void draw_rect(int x, int y, int width, int height, uint16_t color, bool apply_mask = true);
    uint16_t sample_texture(int u, int v, uint16_t clut, int depth) const;
    uint16_t blend_pixel(uint16_t source, uint16_t destination) const;
    uint32_t blend_rgb(uint32_t source_rgb, uint16_t source_flags, uint16_t destination, bool force_abe = false) const;
    std::array<uint16_t, kWidth * kHeight> vram_{};
    uint32_t status_ = 0x1C000000u;
    uint64_t command_count_ = 0;
    std::vector<uint32_t> packet_;
    size_t packet_expected_ = 0;
    uint32_t draw_mode_ = 0;
    uint8_t texture_window_x_ = 0, texture_window_y_ = 0;
    uint8_t texture_window_mask_x_ = 0, texture_window_mask_y_ = 0;
    int draw_area_x0_ = 0, draw_area_y0_ = 0, draw_area_x1_ = kWidth - 1, draw_area_y1_ = kHeight - 1;
    int draw_offset_x_ = 0, draw_offset_y_ = 0;
    bool mask_set_ = false;
    bool mask_check_ = false;
};

} // namespace btn::ps1
