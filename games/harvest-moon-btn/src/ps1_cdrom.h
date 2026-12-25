#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace btn::ps1 {

class CdRom {
public:
    bool mount(const std::string& image_path, std::string& error);
    bool read_sector(uint32_t lba, std::vector<uint8_t>& user_data, std::string& error) const;
    bool read_file(const std::string& path, std::vector<uint8_t>& data, std::string& error) const;
    bool mounted() const { return !image_.empty(); }
    uint32_t sector_count() const { return sector_count_; }
    uint32_t sector_size() const { return sector_size_; }

private:
    struct Extent { uint32_t lba = 0; uint32_t size = 0; };
    bool read_directory(uint32_t lba, uint32_t size, const std::string& wanted,
                        Extent& result, std::string& error) const;
    static std::string normalize_name(const std::string& name);
    static uint32_t le32(const uint8_t* p);

    std::vector<uint8_t> image_;
    uint32_t sector_size_ = 2048;
    uint32_t sector_count_ = 0;
    Extent root_{};
};

} // namespace btn::ps1
