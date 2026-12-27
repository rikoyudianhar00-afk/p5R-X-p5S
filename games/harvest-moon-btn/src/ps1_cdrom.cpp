#include "ps1_cdrom.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace btn::ps1 {
namespace {
std::string upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}
std::string hex32(uint32_t x) { std::ostringstream s; s << "0x" << std::hex << x; return s.str(); }
}

uint32_t CdRom::le32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

std::string CdRom::normalize_name(const std::string& name) {
    std::string s = name;
    const auto semi = s.find(';');
    if (semi != std::string::npos) s.resize(semi);
    while (!s.empty() && s.back() == '.') s.pop_back();
    return upper(s);
}

bool CdRom::mount(const std::string& image_path, std::string& error) {
    image_.clear(); root_ = {}; sector_count_ = 0; params_.clear(); response_fifo_.clear(); data_fifo_.clear(); data_pos_ = 0; command_counts_.fill(0); irq_flags_ = 0; irq_enable_ = 0; mmio_trace_size_ = 0;
    std::ifstream f(image_path, std::ios::binary);
    if (!f) { error = "cannot open CD image: " + image_path; return false; }
    image_ = std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), {});
    if (image_.size() % 2352 == 0) sector_size_ = 2352;
    else if (image_.size() % 2048 == 0) sector_size_ = 2048;
    else { error = "CD image size is not a 2048/2352-byte sector multiple"; image_.clear(); return false; }
    sector_count_ = uint32_t(image_.size() / sector_size_);
    std::vector<uint8_t> pvd;
    if (!read_sector(16, pvd, error) || pvd.size() < 2048 || pvd[0] != 1 ||
        std::string(reinterpret_cast<const char*>(&pvd[1]), 5) != "CD001") {
        error = "ISO9660 primary volume descriptor not found"; image_.clear(); return false;
    }
    const uint8_t* root = pvd.data() + 156;
    if (root[0] < 34) { error = "invalid ISO9660 root directory record"; image_.clear(); return false; }
    root_.lba = le32(root + 2); root_.size = le32(root + 10);
    return true;
}

bool CdRom::read_sector(uint32_t lba, std::vector<uint8_t>& user_data, std::string& error) const {
    if (image_.empty() || lba >= sector_count_) { error = "CD sector out of range: " + hex32(lba); return false; }
    const size_t base = size_t(lba) * sector_size_;
    const size_t offset = sector_size_ == 2352 ? 24 : 0;
    if (base + offset + 2048 > image_.size()) { error = "CD sector has no 2048-byte user area"; return false; }
    user_data.assign(image_.begin() + base + offset, image_.begin() + base + offset + 2048);
    return true;
}

bool CdRom::read_directory(uint32_t lba, uint32_t size, const std::string& wanted,
                           Extent& result, std::string& error) const {
    const uint32_t sectors = (size + 2047) / 2048;
    const std::string target = normalize_name(wanted);
    for (uint32_t s = 0; s < sectors; ++s) {
        std::vector<uint8_t> block;
        if (!read_sector(lba + s, block, error)) return false;
        size_t p = 0;
        while (p < block.size()) {
            const uint8_t len = block[p];
            if (len == 0) { p = ((p / 2048) + 1) * 2048; continue; }
            if (p + len > block.size() || len < 34) { error = "invalid ISO9660 directory record"; return false; }
            const uint8_t name_len = block[p + 32];
            if (33u + name_len > len) { error = "invalid ISO9660 directory name"; return false; }
            std::string name(reinterpret_cast<const char*>(&block[p + 33]), name_len);
            if (normalize_name(name) == target) {
                result.lba = le32(&block[p + 2]); result.size = le32(&block[p + 10]); return true;
            }
            p += len;
        }
    }
    return false;
}

bool CdRom::read_file(const std::string& path, std::vector<uint8_t>& data, std::string& error) const {
    if (image_.empty()) { error = "CD image is not mounted"; return false; }
    std::string clean = path;
    while (!clean.empty() && (clean.front() == '/' || clean.front() == '\\')) clean.erase(clean.begin());
    if (clean.empty()) { error = "empty ISO9660 path"; return false; }
    Extent current = root_;
    size_t start = 0;
    while (start < clean.size()) {
        const size_t slash = clean.find('/', start);
        const std::string part = clean.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        Extent next;
        if (!read_directory(current.lba, current.size, part, next, error)) {
            if (error.empty()) error = "ISO9660 path component not found: " + part;
            return false;
        }
        current = next;
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    data.clear(); data.reserve(current.size);
    for (uint32_t pos = 0; pos < current.size;) {
        std::vector<uint8_t> block;
        if (!read_sector(current.lba + pos / 2048, block, error)) return false;
        const uint32_t take = std::min<uint32_t>(2048, current.size - pos);
        data.insert(data.end(), block.begin(), block.begin() + take);
        pos += take;
    }
    return true;
}

void CdRom::mmio_write(uint32_t offset, uint8_t value) {
    if (mmio_trace_size_ < mmio_trace_.size()) mmio_trace_[mmio_trace_size_++] = {true, uint8_t(offset & 3u), value};
    switch (offset & 3u) {
    case 0: index_ = value & 3u; break;
    case 1:
        if (index_ == 0) {
            response_fifo_.clear(); data_fifo_.clear(); data_pos_ = 0;
            ++command_counts_[value];
            switch (value) {
            case 0x01: response_fifo_.push_back(mounted() ? 0x02 : 0x00); break; // Getstat
            case 0x02: // Setloc: BCD minute, second, frame
                if (params_.size() >= 3) {
                    auto bcd = [](uint8_t x) { return uint32_t((x >> 4) * 10 + (x & 0xf)); };
                    const uint32_t m=bcd(params_[0]), s=bcd(params_[1]), f=bcd(params_[2]);
                    setloc_lba_ = m * 60 * 75 + s * 75 + f;
                    if (setloc_lba_ >= 150) setloc_lba_ -= 150;
                }
                response_fifo_.push_back(0x02); break;
            case 0x06: { // ReadN: expose one 2048-byte sector through data FIFO.
                std::string error; read_sector(setloc_lba_, data_fifo_, error);
                data_pos_ = 0; response_fifo_.push_back(error.empty() ? 0x02 : 0x01); break;
            }
            case 0x09: mode_ = 0; response_fifo_.push_back(0x02); break; // Init
            case 0x0e: response_fifo_.push_back(0x02); break; // Setmode
            default: response_fifo_.push_back(0x01); break;
            }
            params_.clear();
            // A normal command response is INT3 (response received).  Error
            // responses use INT5; both are acknowledged through index 1/3.
            irq_flags_ = (response_fifo_.empty() ? 0x05u : 0x03u);
        }
        break;
    case 2:
        // Index 0 is the parameter FIFO; index 1 is the interrupt-enable
        // register (the game's reset handshake writes 07h here).
        if (index_ == 0) params_.push_back(value);
        else if (index_ == 1) irq_enable_ = value & 0x1fu;
        break;
    case 3:
        // Index 1 is the interrupt-flag register. Writing one bits
        // acknowledges those flags; acknowledging response bits also makes
        // the response FIFO available for the next command.
        if (index_ == 1) {
            irq_flags_ &= uint8_t(~value);
            if (value & 0x07u) response_fifo_.clear();
        }
        break;
    default: break;
    }
}

uint8_t CdRom::mmio_read(uint32_t offset) {
    const uint8_t op = uint8_t(offset & 3u);
    uint8_t result = 0;
    switch (offset & 3u) {
    case 0: result = uint8_t((index_ & 3u) | (response_fifo_.empty() ? 0 : 0x20) | (data_available() ? 0x40 : 0)); break;
    case 1:
        if (!response_fifo_.empty()) { result = response_fifo_.front(); response_fifo_.erase(response_fifo_.begin()); }
        break;
    case 2:
        if (data_available()) result = data_fifo_[data_pos_++];
        break;
    case 3:
        // Index 0/2 read the interrupt-enable mask; index 1/3 read flags.
        // Upper bits are read as one on real hardware.
        if (index_ == 0 || index_ == 2) result = uint8_t(0xe0u | irq_enable_);
        else result = uint8_t(0xe0u | irq_flags_);
        break;
    default: break;
    }
    if (mmio_trace_size_ < mmio_trace_.size()) mmio_trace_[mmio_trace_size_++] = {false, op, result};
    return result;
}

size_t CdRom::dma_read(uint8_t* destination, size_t bytes) {
    const size_t available = data_fifo_.size() - std::min(data_pos_, data_fifo_.size());
    const size_t count = std::min(bytes, available);
    std::copy_n(data_fifo_.begin() + data_pos_, count, destination);
    data_pos_ += count;
    return count;
}

} // namespace btn::ps1
