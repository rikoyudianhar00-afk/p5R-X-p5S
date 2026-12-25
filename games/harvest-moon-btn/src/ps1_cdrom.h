#pragma once

#include <cstdint>
#include <array>
#include <string>
#include <vector>

namespace btn::ps1 {

class CdRom {
public:
    bool mount(const std::string& image_path, std::string& error);
    bool read_sector(uint32_t lba, std::vector<uint8_t>& user_data, std::string& error) const;
    bool read_file(const std::string& path, std::vector<uint8_t>& data, std::string& error) const;
    void mmio_write(uint32_t offset, uint8_t value);
    uint8_t mmio_read(uint32_t offset);
    size_t dma_read(uint8_t* destination, size_t bytes);
    bool data_available() const { return data_pos_ < data_fifo_.size(); }
    bool irq_pending() const { return irq_pending_; }
    void ack_irq() { irq_pending_ = false; }
    bool mounted() const { return !image_.empty(); }
    uint32_t sector_count() const { return sector_count_; }
    uint32_t sector_size() const { return sector_size_; }
    const std::array<uint64_t, 256>& command_counts() const { return command_counts_; }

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
    uint8_t index_ = 0;
    uint8_t mode_ = 0;
    uint32_t setloc_lba_ = 0;
    std::vector<uint8_t> params_;
    std::vector<uint8_t> response_fifo_;
    std::vector<uint8_t> data_fifo_;
    size_t data_pos_ = 0;
    std::array<uint64_t, 256> command_counts_{};
    bool irq_pending_ = false;
};

} // namespace btn::ps1
