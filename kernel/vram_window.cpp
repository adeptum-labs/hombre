/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 * Website: https://www.adeptum.se
 * Contact: info@adeptum.se
 */

#include "vram_window.hpp"

#include "../common/gfx/cpu_accel.hpp"
#include "../common/gfx/vram_window.hpp"
#include "../common/libs/raster.hpp"
#include "../common/serial.hpp"
#include "bochs_vga.hpp"
#include "fw_cfg.hpp"
#include "g80/g80_device.hpp"
#include "gfx_select.hpp"
#include "guest_map.hpp"

namespace hombre {

namespace {

constexpr char kSwitchFile[] = "opt/hombre/vram";
constexpr char kForce[] = "force";
constexpr u32 kForceBytes = sizeof kForce - 1;
constexpr u32 kStartPattern = 0xC0DE5A17;
constexpr u32 kEndPattern = 0x5A17C0DE;

struct VideoWindow {
    bool open = false;
    u32 ram_bytes = 0;
    u32 reserve = 0;
    gfx::VramHeap heap{};
    gfx::CpuAccel accel{};
    gfx::Accel2D accel2d{};
};

constinit VideoWindow video_window{};

// Where a guest address of the window lies in the window's own memory,
// which the accelerator works on.
u32 video_offset(u32 address) {
    const VideoWindow& window = video_window;
    return address - window.ram_bytes;
}

// The heap offsets start at the window's first byte of video memory, which
// the guest reaches just past its RAM.
u32 video_alloc(void* ctx, u32 bytes, gfx::VramHeap::Kind kind) {
    VideoWindow& window = *static_cast<VideoWindow*>(ctx);
    const u32 offset = window.heap.alloc(bytes, gfx::kVideoAlignment, kind);
    if (offset == gfx::VramHeap::kFailed) {
        return 0;
    }
    return window.ram_bytes + offset - window.reserve;
}

void video_free(void* ctx, u32 address) {
    VideoWindow& window = *static_cast<VideoWindow*>(ctx);
    window.heap.free(address - window.ram_bytes + window.reserve);
}

bool video_contains(void* ctx, u32 address) {
    const VideoWindow& window = *static_cast<VideoWindow*>(ctx);
    return address >= window.ram_bytes &&
           address - window.ram_bytes < window.heap.capacity();
}

gfx::VideoMemoryUsage video_usage(void* ctx) {
    const VideoWindow& window = *static_cast<VideoWindow*>(ctx);
    return {window.ram_bytes, window.heap.capacity(), window.heap.bytes_free(),
            window.heap.largest_free()};
}

bool window_forced() {
    char value[sizeof kForce]{};
    u32 bytes = 0;
    if (!fw_cfg_file(kSwitchFile, reinterpret_cast<u8*>(value), sizeof value, bytes) ||
        bytes < kForceBytes || __builtin_memcmp(value, kForce, kForceBytes) != 0) {
        return false;
    }
    // QEMU's string values carry their terminator; anything after the word
    // makes the value something else.
    return bytes == kForceBytes || (bytes == sizeof kForce && value[kForceBytes] == '\0');
}

void log_failed() {
    serial::write("vram: window failed\n");
}

// Writes a pattern through the guest's window at its start and end and reads
// it through the adapter's own mapping, which has to see the same memory.
bool window_reads_back(u8* window, volatile u8* vram, u64 reserve, u64 bytes) {
    auto* const guest = reinterpret_cast<volatile u32*>(window);
    auto* const adapter = reinterpret_cast<volatile u32*>(vram + reserve);
    guest[0] = kStartPattern;
    guest[bytes / 4 - 1] = kEndPattern;
    // Write-combining stores may wait in the buffers; the read has to find
    // them in memory.
    asm volatile("sfence" : : : "memory");
    return adapter[0] == kStartPattern && adapter[bytes / 4 - 1] == kEndPattern;
}

// The same, through the card's BAR0 aperture, which reads absolute video
// memory and so proves the window points where the 2D engine draws.
bool g84_window_reads_back(u8* window, u64 start, u64 bytes) {
    auto* const guest = reinterpret_cast<volatile u32*>(window);
    guest[0] = kStartPattern;
    guest[bytes / 4 - 1] = kEndPattern;
    asm volatile("sfence" : : : "memory");
    g80::G80Device& device = g80::g80_device();
    return device.pramin_rd32(start) == kStartPattern &&
           device.pramin_rd32(start + bytes - 4) == kEndPattern;
}

// Opens the window graphics.library draws in over the 2D engine's share of
// the card's video memory. False, with the guest's memory as it was, when
// the guest cannot reach it.
bool open_g84_window(m68k::Machine& machine, m68k::Jit& jit, PhysAllocator& pages,
                     u32 ram_bytes, bool ram_at_guest_base,
                     const gfx_select::G84Window& window) {
    if (!ram_at_guest_base ||
        static_cast<u64>(ram_bytes) + window.bytes > m68k::kGuestPointerLimit ||
        !guest_map_vram(pages, ram_bytes, window.phys, window.bytes)) {
        return false;
    }
    machine.mem.size = ram_bytes + static_cast<u32>(window.bytes);
    if (!g84_window_reads_back(machine.mem.base + ram_bytes, window.start, window.bytes)) {
        machine.mem.size = ram_bytes;
        return false;
    }
    video_window.open = true;
    video_window.ram_bytes = ram_bytes;
    video_window.reserve = static_cast<u32>(window.start);
    video_window.heap = gfx::VramHeap{static_cast<u32>(window.start),
                                      static_cast<u32>(window.start + window.bytes)};
    if (gfx_select::start_2d()) {
        raster::set_accel(gfx_select::accel(), video_offset);
    }
    jit.set_code_limit(ram_bytes);
    serial::write("vram: window ");
    serial::write_dec(window.bytes >> 20);
    serial::write(" MiB at 0x");
    serial::write_hex(reinterpret_cast<u64>(machine.mem.base + ram_bytes));
    serial::write("\n");
    return true;
}

}

void vram_window_open(m68k::Machine& machine, m68k::Jit& jit, PhysAllocator& pages,
                      u32 ram_bytes, bool ram_at_guest_base) {
    const gfx_select::G84Window g84 = gfx_select::window();
    if (g84.bytes != 0) {
        if (!open_g84_window(machine, jit, pages, ram_bytes, ram_at_guest_base, g84)) {
            log_failed();
        }
        return;
    }
    if (!window_forced()) {
        return;
    }
    if (!ram_at_guest_base || !bochs_vga_present()) {
        log_failed();
        return;
    }
    const BochsVram vram = bochs_vga_vram();
    const u64 reserve = gfx::screen_reserve(vram.bytes, vram.max_mode_bytes);
    const u64 bytes = gfx::window_fit(gfx::window_bytes(vram.bytes, reserve), ram_bytes,
                                      m68k::kGuestPointerLimit);
    if (bytes == 0 || !guest_map_vram(pages, ram_bytes, vram.phys + reserve, bytes)) {
        log_failed();
        return;
    }
    machine.mem.size = ram_bytes + static_cast<u32>(bytes);
    if (!window_reads_back(machine.mem.base + ram_bytes, vram.base, reserve, bytes)) {
        machine.mem.size = ram_bytes;
        log_failed();
        return;
    }
    video_window.open = true;
    video_window.ram_bytes = ram_bytes;
    video_window.reserve = static_cast<u32>(reserve);
    video_window.heap =
        gfx::VramHeap{static_cast<u32>(reserve), static_cast<u32>(reserve + bytes)};
    video_window.accel = gfx::CpuAccel(machine.mem.base + ram_bytes, static_cast<u32>(bytes));
    video_window.accel2d = video_window.accel.accel();
    raster::set_accel(&video_window.accel2d, video_offset);
    jit.set_code_limit(ram_bytes);
    serial::write("vram: window ");
    serial::write_dec(bytes >> 20);
    serial::write(" MiB at 0x");
    serial::write_hex(reinterpret_cast<u64>(machine.mem.base + ram_bytes));
    serial::write("\n");
}

gfx::VideoMemory vram_video_memory() {
    if (!video_window.open) {
        return {};
    }
    return {&video_window, video_alloc, video_free, video_contains, video_usage};
}

}
