#include "ps1_cdrom.h"

#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using btn::ps1::CdRom;

static void le32(uint8_t* p, uint32_t v) { for (int i=0;i<4;i++) p[i]=uint8_t(v>>(8*i)); }
static uint8_t add_record(std::vector<uint8_t>& b, size_t p, uint32_t lba, uint32_t size, const std::string& name, bool dir=false) {
    const uint8_t n = uint8_t(name.size());
    const uint8_t len = uint8_t(33 + n + (n % 2 == 0 ? 1 : 0));
    b[p] = len; le32(&b[p+2], lba); le32(&b[p+10], size); b[p+25] = dir ? 2 : 0; b[p+32] = n;
    std::memcpy(&b[p+33], name.data(), n); return len;
}

int main() {
    constexpr size_t sectors = 32, ss = 2048;
    std::vector<uint8_t> iso(sectors * ss, 0);
    uint8_t* pvd = iso.data() + 16 * ss;
    pvd[0] = 1; std::memcpy(pvd + 1, "CD001", 5); pvd[6] = 1;
    uint8_t* root = pvd + 156; root[0] = 34; le32(root + 2, 20); le32(root + 10, 2048); root[32] = 1; root[33] = 0;

    std::vector<uint8_t> dir(ss, 0);
    size_t pos = 0;
    pos += add_record(dir, pos, 20, 2048, std::string(1, '\0'), true);
    pos += add_record(dir, pos, 20, 2048, std::string(1, '\1'), true);
    pos += add_record(dir, pos, 21, 11, "HELLO.TXT;1");
    std::memcpy(iso.data() + 20 * ss, dir.data(), dir.size());
    std::memcpy(iso.data() + 21 * ss, "hello PS1!\n", 11);

    const char* path = "/tmp/btn_iso9660_test.iso";
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(iso.data()), std::streamsize(iso.size()));
    CdRom cd; std::string error; assert(cd.mount(path, error)); assert(cd.sector_size() == 2048);
    std::vector<uint8_t> data; assert(cd.read_file("/HELLO.TXT;1", data, error));
    assert(std::string(data.begin(), data.end()) == "hello PS1!\n");
    cd.mmio_write(0, 0); // parameter FIFO (index 0)
    cd.mmio_write(2, 0x00); cd.mmio_write(2, 0x02); cd.mmio_write(2, 0x21); // LBA 21 in BCD MSF
    cd.mmio_write(0, 0); cd.mmio_write(1, 0x02); // Setloc
    cd.mmio_write(1, 0x06); // ReadN
    assert(cd.data_available());
    assert(cd.mmio_read(2) == 'h');
    cd.mmio_write(1, 0x06); // refill FIFO for DMA path
    uint8_t dma[11] = {};
    assert(cd.dma_read(dma, sizeof(dma)) == sizeof(dma));
    assert(std::string(reinterpret_cast<char*>(dma), sizeof(dma)) == "hello PS1!\n");
    std::cout << "PS1 CD-ROM/ISO9660 test: OK sectors=" << cd.sector_count() << " bytes=" << data.size() << " mmio=ok dma=ok\n";
}
