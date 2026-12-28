#include "ps1_gpu.h"
#include "ps1_spu.h"

#include <cassert>
#include <cstdint>
#include <iostream>
#include <vector>

int main() {
    using namespace btn::ps1;
    Gpu gpu;
    gpu.fill_rect(10, 20, 4, 2, 0xFF0000);
    assert(gpu.pixel(10, 20) != 0);
    assert(gpu.pixel(13, 21) == gpu.pixel(10, 20));
    const uint32_t upload[] = {0x22221111u, 0x44443333u};
    gpu.dma_upload(0, 0, 4, 1, upload, 2);
    assert(gpu.pixel(0, 0) == 0x1111 && gpu.pixel(1, 0) == 0x2222);
    assert(gpu.pixel(2, 0) == 0x3333 && gpu.pixel(3, 0) == 0x4444);
    gpu.write_gp1(0x00000000);
    assert(gpu.pixel(10, 20) == 0);
    gpu.write_gp0(0x0200ff00u);
    gpu.write_gp0(5u | (6u << 16));
    gpu.write_gp0(3u | (2u << 16));
    assert(gpu.pixel(5, 6) != 0 && gpu.pixel(7, 7) != 0);
    gpu.write_gp0(0x600000ffu);
    gpu.write_gp0(20u | (20u << 16));
    gpu.write_gp0(2u | (2u << 16));
    assert(gpu.pixel(20, 20) != 0);
    gpu.write_gp0(0x2000ffffu);
    gpu.write_gp0(30u | (30u << 16));
    gpu.write_gp0(40u | (30u << 16));
    gpu.write_gp0(30u | (40u << 16));
    assert(gpu.pixel(31, 31) != 0);
    const uint32_t clut_word = 0x001f0000u;
    gpu.dma_upload(16, 1, 2, 1, &clut_word, 1); // CLUT entry 1 at (17,1)
    const uint32_t texel_word = 0x00000001u;
    gpu.dma_upload(0, 0, 1, 1, &texel_word, 1); // 4-bit index 1
    gpu.write_gp0(0x64000000u);
    gpu.write_gp0(50u | (50u << 16));
    gpu.write_gp0(65u << 16); // CLUT x=16, y=1
    gpu.write_gp0(1u | (1u << 16));
    assert(gpu.pixel(50, 50) == 31);
    gpu.write_gp0(0x30ff0000u); // Gouraud: red -> green -> blue
    gpu.write_gp0(100u | (100u << 16));
    gpu.write_gp0(0x0000ff00u);
    gpu.write_gp0(110u | (100u << 16));
    gpu.write_gp0(0x000000ffu);
    gpu.write_gp0(100u | (110u << 16));
    assert(gpu.pixel(103, 103) != 0);
    gpu.write_gp0(0x24ffffffu); // 4-bit textured triangle, white modulation
    gpu.write_gp0(60u | (60u << 16)); gpu.write_gp0(65u << 16);
    gpu.write_gp0(70u | (60u << 16)); gpu.write_gp0(65u << 16);
    gpu.write_gp0(60u | (70u << 16)); gpu.write_gp0(65u << 16);
    assert(gpu.pixel(61, 61) == 31);
    gpu.write_gp0(0xe1000200u); // draw mode: dithering enabled
    gpu.write_gp0(0x02007f7fu); gpu.write_gp0(200u | (200u << 16)); gpu.write_gp0(4u | (4u << 16));
    assert(gpu.pixel(200, 200) != gpu.pixel(201, 200));
    gpu.write_gp0(0xe1000000u); // disable dithering without clearing VRAM
    gpu.write_gp0(0xe6000001u); // set mask bit while drawing
    gpu.write_gp0(0x60000000u); gpu.write_gp0(300u | (300u << 16)); gpu.write_gp0(1u | (1u << 16));
    assert((gpu.pixel(300, 300) & 0x8000u) != 0);
    const uint16_t masked = gpu.pixel(300, 300);
    gpu.write_gp0(0xe6000002u); // check destination mask before drawing
    gpu.write_gp0(0x600000ffu); gpu.write_gp0(300u | (300u << 16)); gpu.write_gp0(1u | (1u << 16));
    assert(gpu.pixel(300, 300) == masked);
    gpu.write_gp0(0x02000000u); // Fill-VRAM ignores E6 mask check/set
    gpu.write_gp0(300u | (300u << 16)); gpu.write_gp0(1u | (1u << 16));
    assert((gpu.pixel(300, 300) & 0x8000u) == 0);
    Gpu::PerspectiveVertex pa{220.f, 220.f, 0.f, 0.f, 1.f, 0xffffffu};
    Gpu::PerspectiveVertex pb{230.f, 220.f, 0.f, 0.f, 2.f, 0xffffffu};
    Gpu::PerspectiveVertex pc{220.f, 230.f, 0.f, 0.f, 1.f, 0xffffffu};
    gpu.draw_textured_triangle_perspective(pa, pb, pc, 65, 0);
    assert(gpu.pixel(221, 221) != 0);
    const uint32_t semi_texel[] = {0x0000801fu}; // red source with texture ABE bit
    gpu.dma_upload(0, 0, 1, 1, semi_texel, 1);
    gpu.write_gp0(0xe6000000u); // disable mask check/set for blend assertions
    auto draw_semitransparent = [&](int mode) {
        gpu.fill_rect(400, 400, 1, 1, 0x0000ff); // blue destination
        gpu.write_gp0(0xe1000100u | (uint32_t(mode) << 5)); // 15-bit texture, ABR mode; texture bit15 enables ABE
        gpu.write_gp0(0x66000000u); gpu.write_gp0(400u | (400u << 16));
        gpu.write_gp0(0u); gpu.write_gp0(1u | (1u << 16));
        return gpu.pixel(400, 400);
    };
    const uint16_t abr0 = draw_semitransparent(0);
    assert((abr0 & 31u) >= 14u && ((abr0 >> 10) & 31u) >= 14u);
    const uint16_t abr1 = draw_semitransparent(1);
    assert((abr1 & 31u) == 31u && ((abr1 >> 10) & 31u) == 31u);
    const uint16_t abr2 = draw_semitransparent(2);
    assert((abr2 & 31u) == 0u && ((abr2 >> 10) & 31u) == 31u);
    const uint16_t abr3 = draw_semitransparent(3);
    assert((abr3 & 31u) >= 6u && ((abr3 >> 10) & 31u) == 31u);
    gpu.fill_rect(420, 400, 12, 12, 0x0000ff); // blue destination for non-textured ABE
    gpu.write_gp0(0xe1000100u); // 15-bit texture page, ABR mode 0
    gpu.write_gp0(0x220000ffu); // flat red, semi-transparent triangle
    gpu.write_gp0(420u | (400u << 16)); gpu.write_gp0(431u | (400u << 16)); gpu.write_gp0(420u | (411u << 16));
    const uint16_t flat_abe = gpu.pixel(421, 401);
    assert((flat_abe & 31u) >= 14u && ((flat_abe >> 10) & 31u) >= 14u);
    gpu.fill_rect(440, 400, 12, 12, 0x0000ff);
    gpu.write_gp0(0x320000ffu); // Gouraud red vertices, semi-transparent
    gpu.write_gp0(440u | (400u << 16)); gpu.write_gp0(0x000000ffu);
    gpu.write_gp0(451u | (400u << 16)); gpu.write_gp0(0x000000ffu);
    gpu.write_gp0(440u | (411u << 16));
    const uint16_t gouraud_abe = gpu.pixel(441, 401);
    assert((gouraud_abe & 31u) >= 14u && ((gouraud_abe >> 10) & 31u) >= 14u);

    Spu spu;
    const uint8_t sample[] = {127, 127, 127, 127};
    spu.write_ram(0, sample, sizeof(sample));
    spu.write_control(0x40);
    spu.write_voice_register(0, 0x0, 0x3FFF);
    spu.write_voice_register(0, 0x2, 0x3FFF);
    spu.write_voice_register(0, 0x4, 0x1000);
    spu.write_voice_register(0, 0x6, 0);
    spu.key_on(1);
    int16_t pcm[8]{};
    spu.mix(pcm, 4);
    assert(pcm[0] > 0 && pcm[1] > 0);
    spu.key_off(1);
    const int16_t old = pcm[0];
    spu.mix(pcm, 1);
    assert(pcm[0] == old);
    std::cout << "PS1 GPU/SPU component tests: OK\n";
}
