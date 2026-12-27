#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace btn::ps1 {

class Gpu {
public:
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

private:
    void put_pixel(int x, int y, uint16_t color);
    void finish_packet();
    void draw_triangle(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t color);
    void draw_rect(int x, int y, int width, int height, uint16_t color);
    std::array<uint16_t, kWidth * kHeight> vram_{};
    uint32_t status_ = 0x1C000000u;
    uint64_t command_count_ = 0;
    std::vector<uint32_t> packet_;
    size_t packet_expected_ = 0;
};

} // namespace btn::ps1
