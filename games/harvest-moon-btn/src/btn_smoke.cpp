#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
constexpr uint32_t kRamBase = 0x80000000u;
constexpr size_t kRamSize = 2 * 1024 * 1024;

uint32_t read32(const std::vector<uint8_t>& b, size_t o) {
    if (o + 4 > b.size()) throw std::runtime_error("short PS-X EXE");
    return uint32_t(b[o]) | uint32_t(b[o + 1]) << 8 | uint32_t(b[o + 2]) << 16 | uint32_t(b[o + 3]) << 24;
}

struct Cpu {
    uint32_t r[32]{};
    uint32_t hi = 0, lo = 0, pc = 0;
    std::vector<uint8_t> ram = std::vector<uint8_t>(kRamSize);
    uint64_t steps = 0;

    size_t addr(uint32_t a) const {
        if (a < kRamBase || a - kRamBase + 4 > ram.size()) throw std::runtime_error("memory address outside PS1 RAM");
        return a - kRamBase;
    }
    uint32_t load32(uint32_t a) const { return read32(ram, addr(a)); }
    void store32(uint32_t a, uint32_t v) {
        const size_t o = addr(a);
        ram[o] = uint8_t(v); ram[o + 1] = uint8_t(v >> 8); ram[o + 2] = uint8_t(v >> 16); ram[o + 3] = uint8_t(v >> 24);
    }
};

int32_t sx16(uint32_t x) { return int16_t(x & 0xffff); }

void step(Cpu& c, uint32_t w) {
    const uint32_t op = w >> 26, rs = (w >> 21) & 31, rt = (w >> 16) & 31, rd = (w >> 11) & 31;
    const uint32_t sh = (w >> 6) & 31, fn = w & 63;
    const int32_t imm = sx16(w);
    const uint32_t next = c.pc + 4;
    switch (op) {
    case 0:
        switch (fn) {
        case 0x00: c.r[rd] = c.r[rt] << sh; c.pc = next; return;
        case 0x02: c.r[rd] = c.r[rt] >> sh; c.pc = next; return;
        case 0x03: c.r[rd] = uint32_t(int32_t(c.r[rt]) >> sh); c.pc = next; return;
        case 0x08: c.pc = c.r[rs]; return;
        case 0x09: c.r[rd] = c.pc + 4; c.pc = c.r[rs]; return;
        case 0x20: case 0x21: c.r[rd] = c.r[rs] + c.r[rt]; c.pc = next; return;
        case 0x22: case 0x23: c.r[rd] = c.r[rs] - c.r[rt]; c.pc = next; return;
        case 0x24: c.r[rd] = c.r[rs] & c.r[rt]; c.pc = next; return;
        case 0x25: c.r[rd] = c.r[rs] | c.r[rt]; c.pc = next; return;
        case 0x26: c.r[rd] = c.r[rs] ^ c.r[rt]; c.pc = next; return;
        case 0x27: c.r[rd] = ~(c.r[rs] | c.r[rt]); c.pc = next; return;
        case 0x2a: c.r[rd] = int32_t(c.r[rs]) < int32_t(c.r[rt]); c.pc = next; return;
        case 0x2b: c.r[rd] = c.r[rs] < c.r[rt]; c.pc = next; return;
        default: throw std::runtime_error("unsupported SPECIAL instruction");
        }
    case 2: c.pc = (next & 0xf0000000u) | ((w & 0x03ffffffu) << 2); return;
    case 3: c.r[31] = c.pc + 8; c.pc = (next & 0xf0000000u) | ((w & 0x03ffffffu) << 2); return;
    case 4: c.pc = c.r[rs] == c.r[rt] ? next + (uint32_t(imm) << 2) : next; return;
    case 5: c.pc = c.r[rs] != c.r[rt] ? next + (uint32_t(imm) << 2) : next; return;
    case 8: case 9: c.r[rt] = c.r[rs] + uint32_t(imm); c.pc = next; return;
    case 10: c.r[rt] = int32_t(c.r[rs]) < imm; c.pc = next; return;
    case 11: c.r[rt] = c.r[rs] < uint32_t(imm); c.pc = next; return;
    case 12: c.r[rt] = c.r[rs] & (w & 0xffff); c.pc = next; return;
    case 13: c.r[rt] = c.r[rs] | (w & 0xffff); c.pc = next; return;
    case 14: c.r[rt] = c.r[rs] ^ (w & 0xffff); c.pc = next; return;
    case 15: c.r[rt] = (w & 0xffff) << 16; c.pc = next; return;
    case 35: c.r[rt] = c.load32(c.r[rs] + uint32_t(imm)); c.pc = next; return;
    case 43: c.store32(c.r[rs] + uint32_t(imm), c.r[rt]); c.pc = next; return;
    default: throw std::runtime_error("unsupported MIPS opcode");
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::cerr << "usage: btn_smoke <SLES_027.81.exe> [steps]\n"; return 2; }
    const uint64_t limit = argc > 2 ? std::stoull(argv[2]) : 10000;
    std::ifstream in(argv[1], std::ios::binary);
    std::vector<uint8_t> exe((std::istreambuf_iterator<char>(in)), {});
    if (exe.size() < 0x800 || std::string(reinterpret_cast<char*>(exe.data()), 8) != "PS-X EXE") { std::cerr << "invalid PS-X EXE\n"; return 3; }
    const uint32_t pc0 = read32(exe, 0x10), base = read32(exe, 0x18), size = read32(exe, 0x1c);
    Cpu c;
    if (base < kRamBase || base - kRamBase + size > c.ram.size()) { std::cerr << "text does not fit 2 MiB PS1 RAM\n"; return 4; }
    std::copy(exe.begin() + 0x800, exe.begin() + 0x800 + size, c.ram.begin() + (base - kRamBase));
    c.pc = pc0;
    std::cout << "BTN smoke: pc=0x" << std::hex << pc0 << " text=0x" << base << " size=0x" << size << std::dec << "\n";
    try {
        for (; c.steps < limit; ++c.steps) {
            const uint32_t w = c.load32(c.pc);
            step(c, w);
            c.r[0] = 0;
            if (!c.pc) break;
        }
    } catch (const std::exception& e) {
        std::cout << "STOP step=" << c.steps << " pc=0x" << std::hex << c.pc << std::dec << ": " << e.what() << "\n";
        return 10;
    }
    std::cout << "OK steps=" << c.steps << " pc=0x" << std::hex << c.pc << std::dec << "\n";
    return 0;
}
