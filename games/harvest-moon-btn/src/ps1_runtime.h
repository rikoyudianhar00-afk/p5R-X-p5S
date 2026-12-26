#pragma once

#include "ps1_gpu.h"
#include "ps1_spu.h"
#include "ps1_cdrom.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace btn::ps1 {

struct ExeInfo {
    uint32_t pc0 = 0;
    uint32_t gp0 = 0;
    uint32_t text_addr = 0;
    uint32_t text_size = 0;
};

struct HardwareStats {
    uint64_t gpu_mmio = 0;
    uint64_t cdrom_mmio = 0;
    uint64_t cdrom_dma = 0;
    uint64_t timer_mmio = 0;
    uint64_t interrupt_mmio = 0;
    uint64_t memctl_mmio = 0;
};

struct BiosCallRecord {
    uint32_t vector = 0;
    uint32_t function = 0;
    uint32_t return_pc = 0;
    std::array<uint32_t, 4> args{};
};

class Runtime {
public:
    static constexpr uint32_t kRamBase = 0x80000000u;
    static constexpr size_t kRamSize = 2 * 1024 * 1024;

    bool load_exe(const std::string& path, std::string& error);
    bool load_exe_from_cd(const std::string& path, std::string& error);
    bool mount_cd_image(const std::string& path, std::string& error) { return cdrom_.mount(path, error); }
    bool run(uint64_t max_steps, std::string& stop_reason);
    void reset();

    const ExeInfo& exe() const { return exe_; }
    uint64_t steps() const { return steps_; }
    uint32_t pc() const { return pc_; }
    const std::array<uint32_t, 32>& regs() const { return regs_; }
    Gpu& gpu() { return gpu_; }
    Spu& spu() { return spu_; }
    CdRom& cdrom() { return cdrom_; }
    uint64_t bios_calls() const { return bios_calls_; }
    const std::array<uint64_t, 256>& bios_function_counts() const { return bios_function_counts_; }
    const std::array<std::array<uint64_t, 256>, 3>& bios_vector_function_counts() const { return bios_vector_function_counts_; }
    const std::vector<BiosCallRecord>& bios_trace() const { return bios_trace_; }
    const HardwareStats& hardware_stats() const { return stats_; }

private:
    struct FileHandle { bool used = false; std::vector<uint8_t> data; size_t position = 0; };
    struct Event { bool used = false; bool enabled = false; bool pending = false; uint32_t cls = 0; uint32_t spec = 0; uint32_t mode = 0; uint32_t func = 0; };
    bool execute(uint32_t instruction, uint32_t address, bool& delayed, uint32_t& target, std::string& error);
    bool handle_bios_vector(uint32_t address, std::string& error);
    bool bios_file_call(uint32_t fn, std::string& error);
    bool load_exe_bytes(const std::vector<uint8_t>& file, std::string& error);
    void advance_scheduler();
    void deliver_event(uint32_t cls, uint32_t spec);
    bool deliver_interrupt(std::string& error);
    std::string guest_string(uint32_t address, size_t max_len, std::string& error) const;
    uint32_t load32(uint32_t address, std::string& error) const;
    uint16_t load16(uint32_t address, std::string& error) const;
    uint8_t load8(uint32_t address, std::string& error) const;
    void store32(uint32_t address, uint32_t value, std::string& error);
    void store16(uint32_t address, uint16_t value, std::string& error);
    void store8(uint32_t address, uint8_t value, std::string& error);
    bool ram_offset(uint32_t address, size_t width, size_t& offset) const;

    ExeInfo exe_{};
    std::vector<uint8_t> ram_;
    std::array<uint32_t, 32> regs_{};
    std::array<uint32_t, 32> cop0_{};
    uint32_t hi_ = 0, lo_ = 0, pc_ = 0;
    uint64_t steps_ = 0;
    uint64_t scheduler_ticks_ = 0;
    uint64_t bios_calls_ = 0;
    std::array<uint64_t, 256> bios_function_counts_{};
    std::array<std::array<uint64_t, 256>, 3> bios_vector_function_counts_{};
    std::vector<BiosCallRecord> bios_trace_;
    uint16_t i_stat_ = 0;
    uint16_t i_mask_ = 0;
    uint32_t dma_dpcr_ = 0;
    uint32_t dma_dicr_ = 0;
    std::array<std::array<uint32_t, 3>, 3> timers_{};
    std::array<uint32_t, 28> memctl_{};
    uint32_t heap_base_ = 0;
    uint32_t heap_end_ = 0;
    uint32_t custom_exception_handler_ = 0;
    uint32_t pad_clear_mode_ = 0;
    std::array<Event, 32> events_{};
    bool cd_irq_observed_ = false;
    static constexpr uint32_t kEventReturnTrampoline = 0x800000bcu;
    std::array<uint32_t, 32> callback_queue_{};
    uint8_t callback_head_ = 0;
    uint8_t callback_tail_ = 0;
    uint8_t callback_count_ = 0;
    bool callback_active_ = false;
    std::array<uint32_t, 32> callback_saved_regs_{};
    uint32_t callback_saved_hi_ = 0;
    uint32_t callback_saved_lo_ = 0;
    uint32_t callback_saved_pc_ = 0;
    Gpu gpu_;
    Spu spu_;
    CdRom cdrom_;
    std::array<FileHandle, 16> files_{};
    mutable HardwareStats stats_{};
    uint32_t cd_dma_base_ = 0;
    uint32_t cd_dma_block_ = 0;
    uint32_t cd_dma_control_ = 0;
};

} // namespace btn::ps1
