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
    image_.clear(); root_ = {}; sector_count_ = 0;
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

} // namespace btn::ps1
