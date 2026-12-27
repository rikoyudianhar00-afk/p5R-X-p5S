#include "ps1_runtime.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>

namespace btn::ps1 {
namespace {
uint32_t u32(const std::vector<uint8_t>& b, size_t p) {
    return uint32_t(b[p]) | (uint32_t(b[p + 1]) << 8) | (uint32_t(b[p + 2]) << 16) | (uint32_t(b[p + 3]) << 24);
}
int32_t sx16(uint32_t x) { return static_cast<int16_t>(x & 0xffffu); }
std::string hex32(uint32_t x) { std::ostringstream s; s << "0x" << std::hex << x; return s.str(); }
}

void Runtime::reset() {
    ram_.assign(kRamSize, 0);
    regs_.fill(0);
    cop0_.fill(0);
    hi_ = lo_ = pc_ = 0;
    steps_ = 0;
    scheduler_ticks_ = 0;
    bios_calls_ = 0;
    bios_function_counts_.fill(0);
    for (auto& row : bios_vector_function_counts_) row.fill(0);
    bios_trace_.clear();
    i_stat_ = i_mask_ = 0;
    dma_dpcr_ = dma_dicr_ = 0;
    timers_ = {};
    memctl_ = {};
    heap_base_ = heap_end_ = 0;
    custom_exception_handler_ = 0;
    pad_clear_mode_ = 0;
    events_ = {};
    cd_irq_observed_ = false;
    callback_queue_.fill(0);
    callback_head_ = callback_tail_ = callback_count_ = 0;
    callback_active_ = false;
    callback_saved_regs_.fill(0);
    callback_saved_hi_ = callback_saved_lo_ = callback_saved_pc_ = 0;
    files_ = {};
    stats_ = {};
    cd_dma_base_ = cd_dma_block_ = cd_dma_control_ = 0;
    exe_ = {};
    gpu_.reset();
    spu_.reset();
}

bool Runtime::load_exe(const std::string& path, std::string& error) {
    reset();
    std::ifstream f(path, std::ios::binary);
    if (!f) { error = "cannot open PS-X EXE: " + path; return false; }
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), {});
    return load_exe_bytes(file, error);
}

bool Runtime::load_exe_from_cd(const std::string& path, std::string& error) {
    std::vector<uint8_t> file;
    if (!cdrom_.read_file(path, file, error)) return false;
    reset();
    return load_exe_bytes(file, error);
}

bool Runtime::load_exe_bytes(const std::vector<uint8_t>& file, std::string& error) {
    if (file.size() < 0x800 || std::memcmp(file.data(), "PS-X EXE", 8) != 0) {
        error = "invalid PS-X EXE header"; return false;
    }
    exe_.pc0 = u32(file, 0x10); exe_.gp0 = u32(file, 0x14);
    exe_.text_addr = u32(file, 0x18); exe_.text_size = u32(file, 0x1c);
    if (exe_.text_size > kRamSize || exe_.text_addr < kRamBase ||
        uint64_t(exe_.text_addr - kRamBase) + exe_.text_size > kRamSize ||
        uint64_t(0x800) + exe_.text_size > file.size()) {
        error = "PS-X EXE text does not fit PS1 RAM"; return false;
    }
    std::copy_n(file.begin() + 0x800, exe_.text_size, ram_.begin() + (exe_.text_addr - kRamBase));
    regs_[28] = 0x801ffff0u; // conventional $sp for the initial runtime
    regs_[29] = 0x801ffff0u;
    regs_[28] = exe_.gp0;
    pc_ = exe_.pc0;
    return true;
}

void Runtime::advance_scheduler() {
    ++scheduler_ticks_;

    // The real R3000A runs at ~33.8688 MHz and generates a 60 Hz VBlank.
    // This instruction-based approximation is deterministic and intentionally
    // independent of host wall-clock time.
    if ((scheduler_ticks_ % 564480u) == 0) {
        i_stat_ |= 0x0001u;
        deliver_event(0xf0000001u, 0x0002u); // VBlank interrupt
        deliver_event(0xf0000001u, 0x1000u); // VBlank general interrupt
    }

    const bool cd_irq = cdrom_.irq_pending();
    if (cd_irq && !cd_irq_observed_) {
        deliver_event(0xf0000003u, 0x0002u); // CD-ROM interrupted
        deliver_event(0xf0000003u, 0x0010u); // command acknowledged
        deliver_event(0xf0000003u, 0x0020u); // command completed
        if (cdrom_.data_available()) deliver_event(0xf0000003u, 0x0040u); // data ready
    }
    cd_irq_observed_ = cd_irq;

    for (size_t timer = 0; timer < timers_.size(); ++timer) {
        auto& t = timers_[timer];
        const uint32_t mode = t[1];
        if (mode & 0x00000008u) t[0] = 0; // counter reset/synchronization approximation
        const uint32_t previous = t[0] & 0xffffu;
        const uint32_t next = (previous + 1u) & 0xffffu;
        t[0] = next;
        const bool target_hit = (next == (t[2] & 0xffffu));
        const bool overflow = (previous == 0xffffu);
        if ((target_hit && (mode & 0x00000010u)) || (overflow && (mode & 0x00000020u))) {
            i_stat_ |= uint16_t(0x0010u << timer);
            if ((mode & 0x00000040u) == 0) t[1] &= ~0x00000070u;
            if (target_hit && (mode & 0x00000008u)) t[0] = 0;
        }
    }
}

void Runtime::deliver_event(uint32_t cls, uint32_t spec) {
    for (auto& event : events_) {
        if (!event.used || !event.enabled || event.cls != cls || event.spec != spec) continue;
        if ((event.mode & 0x3000u) == 0x2000u) {
            event.pending = true;
        } else if ((event.mode & 0x3000u) == 0x1000u && event.func != 0 && callback_count_ < callback_queue_.size()) {
            callback_queue_[callback_tail_] = event.func;
            callback_tail_ = uint8_t((callback_tail_ + 1u) % callback_queue_.size());
            ++callback_count_;
        }
    }
}

bool Runtime::deliver_interrupt(std::string& error) {
    const uint16_t pending = uint16_t(i_stat_ & i_mask_);
    const uint32_t status = cop0_[12];
    // Status.IEc and one of the hardware interrupt mask bits must be enabled.
    if (pending == 0 || (status & 0x00000001u) == 0 || (status & 0x0000ff00u) == 0) return false;
    const uint32_t vector = 0x80000080u;
    const uint32_t instruction = load32(vector, error);
    if (!error.empty()) return false;
    // A zero-filled vector means the executable has not installed an exception
    // handler yet; leave the pending source visible instead of trapping into RAM.
    if (instruction == 0) return false;
    cop0_[14] = pc_;
    cop0_[13] = (cop0_[13] & 0xffffc0ffu) | 0x00000400u; // Cause.IP2
    cop0_[12] = (status & ~0x0000003fu) | ((status & 0x0000000fu) << 2);
    pc_ = vector;
    return true;
}

bool Runtime::ram_offset(uint32_t address, size_t width, size_t& offset) const {
    if (address < kRamBase || uint64_t(address - kRamBase) + width > ram_.size()) return false;
    offset = address - kRamBase; return true;
}

bool Runtime::handle_bios_vector(uint32_t address, std::string& error) {
    const uint32_t vector = address & 0x1fffffffu;
    if (vector != 0x000000a0u && vector != 0x000000b0u && vector != 0x000000c0u) return false;
    const uint32_t fn = regs_[9] & 0xffu;
    ++bios_calls_;
    ++bios_function_counts_[fn];
    const size_t vector_index = vector == 0x000000a0u ? 0 : (vector == 0x000000b0u ? 1 : 2);
    ++bios_vector_function_counts_[vector_index][fn];
    if (bios_trace_.size() < 256) bios_trace_.push_back({vector, fn, regs_[31], {regs_[4], regs_[5], regs_[6], regs_[7]}});
    if (vector == 0x000000a0u && fn == 0x51u) {
        std::string path = guest_string(regs_[4], 255, error);
        if (!error.empty()) return false;
        std::replace(path.begin(), path.end(), '\\', '/');
        std::string load_error;
        if (load_exe_from_cd(path, load_error)) {
            regs_[2] = 0;
            return true; // LoadExec transfers control to the new entry point.
        }
        regs_[2] = 0xffffffffu;
        pc_ = regs_[31];
        return true;
    }
    if (vector == 0x000000a0u && fn <= 0x04u) {
        if (!bios_file_call(fn, error)) return false;
        if (regs_[31] == 0) { error = "BIOS file call with null return address"; return false; }
        pc_ = regs_[31];
        return true;
    }
    // Stateful BIOS compatibility for utility calls observed during executable boot.
    // These are deliberately small HLE implementations: they preserve the ABI and
    // state that callers can inspect without pretending to emulate the full BIOS.
    if (vector == 0x000000a0u) {
        switch (fn) {
        case 0x13u: // SaveState(buf)
            regs_[2] = 0;
            break;
        case 0x39u: // InitHeap(addr, size)
            heap_base_ = regs_[4];
            heap_end_ = regs_[4] + regs_[5];
            regs_[2] = 0;
            break;
        case 0x3fu: { // printf(text, ...): consume the format string safely.
            std::string ignored = guest_string(regs_[4], 1024, error);
            if (!error.empty()) { error.clear(); ignored.clear(); }
            regs_[2] = uint32_t(ignored.size());
            break;
        }
        case 0x54u: // CdInit
        case 0x71u: // CdInit alias
        case 0x56u: // CdRemove
        case 0x72u: // CdRemove alias
            regs_[2] = 0;
            break;
        default:
            break;
        }
    } else if (vector == 0x000000b0u && !(fn >= 0x07u && fn <= 0x0du) && fn != 0x20u) {
        switch (fn) {
        case 0x19u: // SetCustomExitFromException(addr)
            custom_exception_handler_ = regs_[4];
            regs_[2] = 0;
            break;
        case 0x3fu: { // std_out_puts(src)
            std::string ignored = guest_string(regs_[4], 1024, error);
            if (!error.empty()) { error.clear(); ignored.clear(); }
            regs_[2] = 0;
            break;
        }
        case 0x5bu: // ChangeClearPad(int)
            pad_clear_mode_ = regs_[4];
            regs_[2] = 0;
            break;
        default:
            break;
        }
    } else if (vector == 0x000000b0u && fn >= 0x07u && fn <= 0x0du) {
        auto event_index = [&](uint32_t handle) -> Event* {
            if (handle < 0xf0000000u || handle >= 0xf0000020u) return nullptr;
            Event& event = events_[handle - 0xf0000000u];
            return event.used ? &event : nullptr;
        };
        switch (fn) {
        case 0x07u: // DeliverEvent(class, spec)
            deliver_event(regs_[4], regs_[5]);
            regs_[2] = 0;
            break;
        case 0x08u: { // OpenEvent(class, spec, mode, func)
            regs_[2] = 0xffffffffu;
            for (size_t i = 0; i < events_.size(); ++i) if (!events_[i].used) {
                events_[i] = {true, false, false, regs_[4], regs_[5], regs_[6], regs_[7]};
                regs_[2] = 0xf0000000u + uint32_t(i);
                break;
            }
            break;
        }
        case 0x09u: { // CloseEvent(event)
            if (Event* event = event_index(regs_[4])) *event = {};
            regs_[2] = 0;
            break;
        }
        case 0x0au: { // WaitEvent(event): nonblocking HLE poll
            if (Event* event = event_index(regs_[4])) { regs_[2] = event->pending ? 1u : 0u; event->pending = false; }
            else regs_[2] = 0;
            break;
        }
        case 0x0bu: { // TestEvent(event)
            if (Event* event = event_index(regs_[4])) { regs_[2] = event->pending ? 1u : 0u; event->pending = false; }
            else regs_[2] = 0;
            break;
        }
        case 0x0cu: // EnableEvent(event)
            if (Event* event = event_index(regs_[4])) event->enabled = true;
            regs_[2] = 1;
            break;
        case 0x0du: // DisableEvent(event)
            if (Event* event = event_index(regs_[4])) event->enabled = false;
            regs_[2] = 1;
            break;
        default: break;
        }
        if (regs_[31] == 0) { error = "BIOS event call with null return address"; return false; }
        pc_ = regs_[31];
        return true;
    } else if (vector == 0x000000b0u && fn == 0x20u) { // UnDeliverEvent(class, spec)
        for (auto& event : events_) if (event.used && event.cls == regs_[4] && event.spec == regs_[5]) event.pending = false;
        regs_[2] = 0;
    } else if (vector == 0x000000c0u && fn == 0x0au) { // ChangeClearRCnt(t, flag)
        if (regs_[4] < timers_.size()) timers_[regs_[4]][1] = regs_[5];
        regs_[2] = 0;
    }

    // Remaining BIOS calls return through ra and allow initialization to continue
    // until a more complete device/interrupt implementation is needed.
    switch (vector) {
    case 0x000000a0u: // file, stdio, cache and utility calls
    case 0x000000b0u: // controller and device calls
    case 0x000000c0u: // exception utility calls
        (void)fn;
        regs_[2] = 0;
        break;
    default: break;
    }
    if (regs_[31] == 0) { error = "BIOS vector called with null return address"; return false; }
    pc_ = regs_[31];
    return true;
}

std::string Runtime::guest_string(uint32_t address, size_t max_len, std::string& error) const {
    std::string out;
    for (size_t i = 0; i < max_len; ++i) {
        const uint8_t c = load8(address + uint32_t(i), error);
        if (!error.empty() || c == 0) break;
        out.push_back(char(c));
    }
    return out;
}

bool Runtime::bios_file_call(uint32_t fn, std::string& error) {
    // PS1 A0 convention: a0=path/handle, a1=count or whence, a2=buffer.
    if (!cdrom_.mounted()) { regs_[2] = 0xffffffffu; return true; }
    if (fn == 0x00) { // FileOpen
        const std::string path = guest_string(regs_[4], 255, error);
        if (!error.empty()) return false;
        std::vector<uint8_t> data;
        if (path.empty() || !cdrom_.read_file(path, data, error)) { error.clear(); regs_[2] = 0xffffffffu; return true; }
        for (size_t i = 0; i < files_.size(); ++i) if (!files_[i].used) {
            files_[i].used = true; files_[i].data = std::move(data); files_[i].position = 0;
            regs_[2] = uint32_t(i + 3); return true;
        }
        regs_[2] = 0xffffffffu; return true;
    }
    const uint32_t fd = regs_[4] >= 3 ? regs_[4] - 3 : 0xffffffffu;
    if (fd >= files_.size() || !files_[fd].used) { regs_[2] = 0xffffffffu; return true; }
    FileHandle& file = files_[fd];
    if (fn == 0x01) { // FileSeek(handle, offset, whence)
        const int32_t delta = int32_t(regs_[5]);
        const int whence = int(regs_[6]);
        size_t base = whence == 1 ? file.position : (whence == 2 ? file.data.size() : 0);
        file.position = std::clamp<int64_t>(int64_t(base) + delta, 0, int64_t(file.data.size()));
        regs_[2] = uint32_t(file.position); return true;
    }
    if (fn == 0x02) { // FileRead(handle, buffer, count)
        const size_t count = std::min<size_t>(regs_[6], file.data.size() - std::min(file.position, file.data.size()));
        for (size_t i = 0; i < count; ++i) store8(regs_[5] + uint32_t(i), file.data[file.position + i], error);
        if (!error.empty()) return false;
        file.position += count; regs_[2] = uint32_t(count); return true;
    }
    file = {};
    regs_[2] = 0;
    return true; // FileClose
}

uint32_t Runtime::load32(uint32_t a, std::string& error) const {
    if (a == 0x1f801814u) { ++stats_.gpu_mmio; return gpu_.gp1_status(); }
    if (a == 0x1f8010f0u) return dma_dpcr_;
    if (a == 0x1f8010f4u) return dma_dicr_;
    if (a >= 0x1f801000u && a <= 0x1f80106cu && (a & 3u) == 0) { ++stats_.memctl_mmio; return memctl_[(a - 0x1f801000u) / 4u]; }
    if (a >= 0x1f801100u && a <= 0x1f801128u && (a & 3u) == 0) {
        const uint32_t rel = a - 0x1f801100u;
        const size_t timer = rel / 0x10u, reg = (rel % 0x10u) / 4u;
        if (timer < 3 && reg < 3) { ++stats_.timer_mmio; return timers_[timer][reg]; }
    }
    if (a >= 0x1f801800u && a <= 0x1f801803u) { ++stats_.cdrom_mmio; return const_cast<CdRom&>(cdrom_).mmio_read(a - 0x1f801800u); }
    size_t o; if (!ram_offset(a, 4, o) || (a & 3)) { error = "invalid 32-bit load at " + hex32(a); return 0; }
    return uint32_t(ram_[o]) | (uint32_t(ram_[o+1])<<8) | (uint32_t(ram_[o+2])<<16) | (uint32_t(ram_[o+3])<<24);
}
uint16_t Runtime::load16(uint32_t a, std::string& error) const {
    if (a == 0x1f801070u) { ++stats_.interrupt_mmio; return uint16_t(i_stat_ | (cdrom_.irq_pending() ? 0x0004u : 0)); }
    if (a == 0x1f801074u) { ++stats_.interrupt_mmio; return i_mask_; }
    size_t o; if (!ram_offset(a, 2, o) || (a & 1)) { error = "invalid 16-bit load at " + hex32(a); return 0; }
    return uint16_t(ram_[o] | (uint16_t(ram_[o+1]) << 8));
}
uint8_t Runtime::load8(uint32_t a, std::string& error) const {
    if (a >= 0x1f801800u && a <= 0x1f801803u) { ++stats_.cdrom_mmio; return const_cast<CdRom&>(cdrom_).mmio_read(a - 0x1f801800u); }
    size_t o; if (!ram_offset(a, 1, o)) { error = "invalid 8-bit load at " + hex32(a); return 0; }
    return ram_[o];
}
void Runtime::store32(uint32_t a, uint32_t v, std::string& error) {
    if (a == 0x1f8010f0u) { dma_dpcr_ = v; return; }
    if (a == 0x1f8010f4u) { dma_dicr_ = v; return; }
    if (a >= 0x1f801000u && a <= 0x1f80106cu && (a & 3u) == 0) { ++stats_.memctl_mmio; memctl_[(a - 0x1f801000u) / 4u] = v; return; }
    if (a >= 0x1f801100u && a <= 0x1f801128u && (a & 3u) == 0) {
        const uint32_t rel = a - 0x1f801100u;
        const size_t timer = rel / 0x10u, reg = (rel % 0x10u) / 4u;
        if (timer < 3 && reg < 3) { ++stats_.timer_mmio; timers_[timer][reg] = v; return; }
    }
    if (a == 0x1f8010b0u) { cd_dma_base_ = v & 0x00fffffcu; return; }
    if (a == 0x1f8010b4u) { cd_dma_block_ = v; return; }
    if (a == 0x1f8010b8u) {
        ++stats_.cdrom_dma;
        cd_dma_control_ = v;
        const uint32_t block_size = v & 0xffffu;
        const uint32_t block_count = (v >> 16) & 0xffffu;
        const size_t bytes = size_t(block_size ? block_size : 0x10000u) * (block_count ? block_count : 1u) * 4u;
        const uint32_t dma_address = cd_dma_base_ < kRamSize ? kRamBase + cd_dma_base_ : cd_dma_base_;
        size_t offset = 0;
        if (!ram_offset(dma_address, bytes, offset)) { error = "CD DMA target outside RAM"; return; }
        const size_t transferred = cdrom_.dma_read(ram_.data() + offset, bytes);
        if (transferred == 0) { error = "CD DMA requested with empty data FIFO"; return; }
        cd_dma_control_ &= ~0x01000000u; // clear active/start bit in the HLE model
        i_stat_ |= 0x0008u; // DMA channel 3 interrupt
        deliver_event(0xf0000004u, 0x0002u); // DMA interrupted
        deliver_event(0xf0000004u, 0x0020u); // DMA completed
        deliver_event(0xf0000004u, 0x0040u); // DMA data-ready/completion data
        return;
    }
    if (a == 0x1f801810u) { ++stats_.gpu_mmio; gpu_.write_gp0(v); return; }
    if (a == 0x1f801814u) { ++stats_.gpu_mmio; gpu_.write_gp1(v); return; }
    size_t o; if (!ram_offset(a, 4, o) || (a & 3)) { error = "invalid 32-bit store at " + hex32(a); return; }
    for (int i=0;i<4;i++) ram_[o+i] = uint8_t(v >> (i*8));
}
void Runtime::store16(uint32_t a, uint16_t v, std::string& error) {
    if (a == 0x1f801070u) { ++stats_.interrupt_mmio; i_stat_ &= v; if (v & 0x0004u) cdrom_.ack_irq(); return; }
    if (a == 0x1f801074u) { ++stats_.interrupt_mmio; i_mask_ = v; return; }
    if (a == 0x1f801d88u) { spu_.key_on(v); return; }
    if (a == 0x1f801d8au) { spu_.key_on(uint32_t(v) << 16); return; }
    if (a == 0x1f801d8cu) { spu_.key_off(v); return; }
    if (a == 0x1f801d8eu) { spu_.key_off(uint32_t(v) << 16); return; }
    if (a == 0x1f801daau) { spu_.write_control(v); return; }
    if (a >= 0x1f801c00u && a < 0x1f801d80u && (a & 1) == 0) {
        int voice = int((a - 0x1f801c00u) / 0x10), off = int((a - 0x1f801c00u) % 0x10);
        if (voice < Spu::kVoiceCount) { spu_.write_voice_register(voice, off, v); return; }
    }
    size_t o; if (!ram_offset(a, 2, o) || (a & 1)) { error = "invalid 16-bit store at " + hex32(a); return; }
    ram_[o] = uint8_t(v); ram_[o+1] = uint8_t(v >> 8);
}
void Runtime::store8(uint32_t a, uint8_t v, std::string& error) {
    if (a >= 0x1f801800u && a <= 0x1f801803u) { ++stats_.cdrom_mmio; cdrom_.mmio_write(a - 0x1f801800u, v); return; }
    size_t o; if (!ram_offset(a, 1, o)) { error = "invalid 8-bit store at " + hex32(a); return; }
    ram_[o] = v;
}

bool Runtime::execute(uint32_t x, uint32_t address, bool& delayed, uint32_t& target, std::string& error) {
    const uint32_t op=x>>26, rs=(x>>21)&31, rt=(x>>16)&31, rd=(x>>11)&31, sh=(x>>6)&31, fn=x&63;
    const uint32_t imm=x&0xffff;
    auto R=[&](uint32_t r)->uint32_t& { return regs_[r]; };
    delayed=false; target=0;
    switch(op) {
    case 0x00:
        switch(fn) {
        case 0x00: R(rd)=R(rt)<<sh; break; case 0x02: R(rd)=R(rt)>>sh; break; case 0x03: R(rd)=uint32_t(int32_t(R(rt))>>sh); break;
        case 0x04: R(rd)=R(rt)<<(R(rs)&31); break; case 0x06: R(rd)=R(rt)>>(R(rs)&31); break; case 0x07: R(rd)=uint32_t(int32_t(R(rt))>>(R(rs)&31)); break;
        case 0x08: delayed=true; target=R(rs); break; case 0x09: R(rd)=address+8; delayed=true; target=R(rs); break;
        case 0x10: R(rd)=hi_; break; case 0x11: hi_=R(rs); break; case 0x12: R(rd)=lo_; break; case 0x13: lo_=R(rs); break;
        case 0x18: { int64_t v=int64_t(int32_t(R(rs)))*int64_t(int32_t(R(rt))); lo_=uint32_t(v); hi_=uint32_t(uint64_t(v)>>32); break; }
        case 0x19: { uint64_t v=uint64_t(R(rs))*uint64_t(R(rt)); lo_=uint32_t(v); hi_=uint32_t(v>>32); break; }
        case 0x1a: if (R(rt)) { lo_=uint32_t(int32_t(R(rs))/int32_t(R(rt))); hi_=uint32_t(int32_t(R(rs))%int32_t(R(rt))); } break;
        case 0x1b: if (R(rt)) { lo_=R(rs)/R(rt); hi_=R(rs)%R(rt); } break;
        case 0x20: case 0x21: R(rd)=R(rs)+R(rt); break; case 0x22: case 0x23: R(rd)=R(rs)-R(rt); break;
        case 0x24: R(rd)=R(rs)&R(rt); break; case 0x25: R(rd)=R(rs)|R(rt); break; case 0x26: R(rd)=R(rs)^R(rt); break; case 0x27: R(rd)=~(R(rs)|R(rt)); break;
        case 0x2a: R(rd)=int32_t(R(rs))<int32_t(R(rt)); break; case 0x2b: R(rd)=R(rs)<R(rt); break;
        case 0x0c: regs_[2] = 0; break; // syscall shim; normal PS1 services use BIOS vectors.
        default: error="unsupported SPECIAL funct "+hex32(fn)+" at "+hex32(address); return false;
        } break;
    case 0x01: {
        const bool link = (rt == 0x10 || rt == 0x11 || rt == 0x12 || rt == 0x13);
        const bool ge = (rt & 1u) != 0;
        if (link) R(31) = address + 8;
        if (ge ? int32_t(R(rs)) >= 0 : int32_t(R(rs)) < 0) {
            delayed = true; target = address + 4 + (uint32_t(sx16(x)) << 2);
        }
        break;
    }
    case 0x02: delayed=true; target=((address+4) & 0xf0000000u) | ((x&0x03ffffffu)<<2); break;
    case 0x03: R(31)=address+8; delayed=true; target=((address+4) & 0xf0000000u)|((x&0x03ffffffu)<<2); break;
    case 0x04: if(R(rs)==R(rt)){delayed=true;target=address+4+(uint32_t(sx16(x))<<2);} break;
    case 0x05: if(R(rs)!=R(rt)){delayed=true;target=address+4+(uint32_t(sx16(x))<<2);} break;
    case 0x06: if(int32_t(R(rs))<=0){delayed=true;target=address+4+(uint32_t(sx16(x))<<2);} break;
    case 0x07: if(int32_t(R(rs))>0){delayed=true;target=address+4+(uint32_t(sx16(x))<<2);} break;
    case 0x14: if(R(rs)==R(rt)){delayed=true;target=address+4+(uint32_t(sx16(x))<<2);} break; // beql
    case 0x15: if(R(rs)!=R(rt)){delayed=true;target=address+4+(uint32_t(sx16(x))<<2);} break; // bnel
    case 0x16: if(int32_t(R(rs))<=0){delayed=true;target=address+4+(uint32_t(sx16(x))<<2);} break; // blezl
    case 0x17: if(int32_t(R(rs))>0){delayed=true;target=address+4+(uint32_t(sx16(x))<<2);} break; // bgtzl
    case 0x08: case 0x09: R(rt)=R(rs)+uint32_t(sx16(x)); break; case 0x0a: R(rt)=int32_t(R(rs))<sx16(x); break; case 0x0b: R(rt)=R(rs)<uint32_t(sx16(x)); break;
    case 0x0c: R(rt)=R(rs)&imm; break; case 0x0d: R(rt)=R(rs)|imm; break; case 0x0e: R(rt)=R(rs)^imm; break; case 0x0f: R(rt)=imm<<16; break;
    case 0x10:
        if (rs == 0x00) R(rt) = cop0_[rd];
        else if (rs == 0x04) cop0_[rd] = R(rt);
        else if (rs == 0x10 && fn == 0x10) { /* RFE: minimal interrupt-state model. */ }
        else { error = "unsupported COP0 instruction at " + hex32(address); return false; }
        break;
    case 0x20: R(rt)=uint32_t(int32_t(int8_t(load8(R(rs)+uint32_t(sx16(x)),error)))); break;
    case 0x21: R(rt)=uint32_t(int32_t(int16_t(load16(R(rs)+uint32_t(sx16(x)),error)))); break;
    case 0x22: { const uint32_t a=R(rs)+uint32_t(sx16(x)), aligned=a&~3u; const uint32_t m=load32(aligned,error); const unsigned n=a&3u; R(rt)=(R(rt)&(0xffffffffu>>(8*(n+1))))|(m<<(8*(3-n))); break; } // lwl
    case 0x23: R(rt)=load32(R(rs)+uint32_t(sx16(x)),error); break; case 0x24: R(rt)=load8(R(rs)+uint32_t(sx16(x)),error); break; case 0x25: R(rt)=load16(R(rs)+uint32_t(sx16(x)),error); break;
    case 0x28: store8(R(rs)+uint32_t(sx16(x)),uint8_t(R(rt)),error); break; case 0x29: store16(R(rs)+uint32_t(sx16(x)),uint16_t(R(rt)),error); break; case 0x2b: store32(R(rs)+uint32_t(sx16(x)),R(rt),error); break;
    case 0x2a: { const uint32_t a=R(rs)+uint32_t(sx16(x)), aligned=a&~3u; uint32_t m=load32(aligned,error); const unsigned n=a&3u; m=(m&(0xffffffffu>>(8*(n+1))))|(R(rt)>>(8*(3-n))); store32(aligned,m,error); break; } // swl
    case 0x2e: { const uint32_t a=R(rs)+uint32_t(sx16(x)), aligned=a&~3u; uint32_t m=load32(aligned,error); const unsigned n=a&3u; m=(m&(0xffffffffu<<(8*(3-n))))|(R(rt)<<(8*n)); store32(aligned,m,error); break; } // swr
    default: error="unsupported MIPS opcode "+hex32(op)+" at "+hex32(address); return false;
    }
    regs_[0]=0; return error.empty();
}

bool Runtime::run(uint64_t max_steps, std::string& stop_reason) {
    std::string error;
    for (; steps_ < max_steps; ++steps_) {
        if (callback_active_ && pc_ == kEventReturnTrampoline) {
            regs_ = callback_saved_regs_;
            hi_ = callback_saved_hi_;
            lo_ = callback_saved_lo_;
            pc_ = callback_saved_pc_;
            callback_active_ = false;
            regs_[0] = 0;
            continue;
        }
        if (!callback_active_ && callback_count_ != 0) {
            callback_saved_regs_ = regs_;
            callback_saved_hi_ = hi_;
            callback_saved_lo_ = lo_;
            callback_saved_pc_ = pc_;
            const uint32_t callback = callback_queue_[callback_head_];
            callback_head_ = uint8_t((callback_head_ + 1u) % callback_queue_.size());
            --callback_count_;
            callback_active_ = true;
            regs_[31] = kEventReturnTrampoline;
            pc_ = callback;
            regs_[0] = 0;
            continue;
        }
        if (deliver_interrupt(error)) { regs_[0] = 0; continue; }
        if (!error.empty()) { stop_reason = error; return false; }
        if (handle_bios_vector(pc_, error)) { regs_[0] = 0; continue; }
        if (!error.empty()) { stop_reason = error; return false; }
        uint32_t address=pc_, ins=load32(address,error); if(!error.empty()){stop_reason=error;return false;}
        pc_=address+4; bool delayed=false; uint32_t target=0;
        if(!execute(ins,address,delayed,target,error)){stop_reason=error;return false;}
        if(delayed) {
            uint32_t delay_pc=pc_, delay_ins=load32(delay_pc,error); if(!error.empty()){stop_reason=error;return false;}
            bool nested=false; uint32_t ignored=0; if(!execute(delay_ins,delay_pc,nested,ignored,error)){stop_reason=error;return false;}
            pc_=target;
        }
        advance_scheduler();
    }
    stop_reason="step limit reached"; return true;
}

} // namespace btn::ps1
