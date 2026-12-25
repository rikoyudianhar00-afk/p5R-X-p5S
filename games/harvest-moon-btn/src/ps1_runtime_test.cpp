#include "ps1_runtime.h"

#include <cassert>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

using btn::ps1::Runtime;

static void put32(std::vector<uint8_t>& b, size_t p, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[p + i] = uint8_t(v >> (i * 8));
}
static uint32_t I(uint32_t op, uint32_t rs, uint32_t rt, uint32_t imm) { return (op<<26)|(rs<<21)|(rt<<16)|(imm&0xffff); }
static uint32_t R(uint32_t rs, uint32_t rt, uint32_t rd, uint32_t sh, uint32_t fn) { return (rs<<21)|(rt<<16)|(rd<<11)|(sh<<6)|fn; }

int main() {
    const uint32_t text_addr = 0x80010000u;
    std::vector<uint8_t> exe(0x800 + 7 * 4, 0);
    std::memcpy(exe.data(), "PS-X EXE", 8);
    put32(exe, 0x10, text_addr); put32(exe, 0x14, 0); put32(exe, 0x18, text_addr); put32(exe, 0x1c, 7 * 4);
    std::vector<uint32_t> code = {
        I(0x0f, 0, 8, 0x1f80),          // lui  t0, 1f80
        I(0x0d, 8, 8, 0x1810),          // ori  t0, t0, 1810 (GP0)
        I(0x0f, 0, 9, 0x6000),           // lui  t1, 6000
        I(0x2b, 8, 9, 0),                // sw   t1, 0(t0)
        I(0x0f, 0, 10, 0x1234),          // lui  t2, 1234
        R(10, 0, 10, 0, 0),              // nop-like shift by zero (keeps t2)
        0x00000000u                      // delay-safe nop
    };
    for (size_t i = 0; i < code.size(); ++i) put32(exe, 0x800 + i * 4, code[i]);
    const char* path = "/tmp/btn_runtime_test.exe";
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(exe.data()), std::streamsize(exe.size()));

    Runtime runtime; std::string error;
    assert(runtime.load_exe(path, error));
    assert(runtime.exe().pc0 == text_addr);
    assert(runtime.run(7, error));
    assert(runtime.gpu().command_count() == 1);
    assert(runtime.regs()[8] == 0x1f801810u);

    std::vector<uint8_t> bios_exe(0x800 + 3 * 4, 0);
    std::memcpy(bios_exe.data(), "PS-X EXE", 8);
    put32(bios_exe, 0x10, text_addr); put32(bios_exe, 0x18, text_addr); put32(bios_exe, 0x1c, 3 * 4);
    put32(bios_exe, 0x800, (0x03u << 26) | 0x28u); // jal 0x800000a0 (BIOS A0 vector)
    put32(bios_exe, 0x804, 0); put32(bios_exe, 0x808, 0);
    const char* bios_path = "/tmp/btn_runtime_bios_test.exe";
    std::ofstream(bios_path, std::ios::binary).write(reinterpret_cast<const char*>(bios_exe.data()), std::streamsize(bios_exe.size()));
    Runtime bios_runtime;
    assert(bios_runtime.load_exe(bios_path, error));
    assert(bios_runtime.run(3, error));
    assert(bios_runtime.bios_calls() == 1);
    std::cout << "PS1 MIPS runtime test: OK steps=" << runtime.steps() << " gpu_commands=" << runtime.gpu().command_count() << " bios_calls=" << bios_runtime.bios_calls() << "\n";
}
