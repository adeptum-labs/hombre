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

#pragma once

#include "g80_regs.hpp"

// The video memory addresses the driver uses: the two MiB page it owns, the
// window below it the guest draws into, and the addresses inside the page
// of the channel structure, its objects and its handle table. Everything
// here is a pure function of what the bus reports at boot.

namespace hombre::gfx::g80 {

constexpr u64 kMib = 1024ull * 1024ull;
constexpr u64 kPageBytes = 2 * kMib;
constexpr u64 kFirmwareReserve = kMib;
constexpr u64 kBar1Clamp = 256 * kMib;

// What probing the device found, before any address is chosen.
struct G80Probe {
    u32 chipset = 0;
    u64 vram_bytes = 0;
    u64 bar1_bytes = 0;
    bool bar1_direct = true;
    u32 bar1_object_target = 1;
    u64 bar1_object_base = 0;
    bool remapped = false;
    u64 vbios_shadow_linear = 0;
    u64 screen_reserve = 0;
    u64 framebuffer_linear = 0;
    u64 framebuffer_bytes = 0;
};

enum class G80Refusal : u8 {
    None,
    Chipset,
    Bar1,
    Remap,
    Memory,
    Framebuffer,
};

struct G80Layout {
    bool usable = false;
    G80Refusal refusal = G80Refusal::None;
    u64 vram_bytes = 0;
    u64 cpu_limit = 0;
    u64 page = 0;
    u64 window_start = 0;
    u64 window_end = 0;
    u64 vram_dma_limit = 0;
};

constexpr bool ranges_overlap(u64 a_start, u64 a_end, u64 b_start, u64 b_end) {
    return a_start < b_end && b_start < a_end;
}

constexpr G80Layout g80_layout(const G80Probe& probe) {
    G80Layout layout{};
    layout.vram_bytes = probe.vram_bytes;
    if (probe.chipset != 0x84) {
        layout.refusal = G80Refusal::Chipset;
        return layout;
    }
    if (!probe.bar1_direct && probe.bar1_object_target != 1) {
        layout.refusal = G80Refusal::Bar1;
        return layout;
    }
    if (probe.remapped) {
        layout.refusal = G80Refusal::Remap;
        return layout;
    }
    const u64 bar1_bytes = probe.bar1_bytes > kBar1Clamp ? kBar1Clamp : probe.bar1_bytes;
    if (probe.vram_bytes <= kFirmwareReserve || bar1_bytes < kPageBytes) {
        layout.refusal = G80Refusal::Memory;
        return layout;
    }

    u64 firmware_start = probe.vram_bytes - kFirmwareReserve;
    if (probe.vbios_shadow_linear != 0 && probe.vbios_shadow_linear < firmware_start) {
        firmware_start = probe.vbios_shadow_linear;
    }
    const u64 bar1_end =
        probe.bar1_direct ? bar1_bytes : probe.bar1_object_base + bar1_bytes;
    u64 limit = bar1_end < firmware_start ? bar1_end : firmware_start;
    limit &= ~(kPageBytes - 1);
    if (limit < kPageBytes) {
        layout.refusal = G80Refusal::Memory;
        return layout;
    }

    // Through a DMA object the CPU sees only VRAM from the object's base up:
    // the page and the window must start there or above.
    const u64 cpu_first = probe.bar1_direct ? 0 : probe.bar1_object_base;
    if (limit - kPageBytes < cpu_first) {
        layout.refusal = G80Refusal::Memory;
        return layout;
    }

    layout.cpu_limit = limit;
    layout.page = limit - kPageBytes;
    const u64 window_start = probe.screen_reserve > cpu_first ? probe.screen_reserve : cpu_first;
    layout.window_start = window_start < layout.page ? window_start : layout.page;
    layout.window_end = layout.page;
    layout.vram_dma_limit = limit - 1;

    if (probe.framebuffer_bytes != 0 &&
        ranges_overlap(layout.page, layout.page + kPageBytes, probe.framebuffer_linear,
                       probe.framebuffer_linear + probe.framebuffer_bytes)) {
        layout.refusal = G80Refusal::Framebuffer;
        return layout;
    }
    if (probe.vbios_shadow_linear != 0 &&
        ranges_overlap(layout.page, layout.page + kPageBytes, probe.vbios_shadow_linear,
                       probe.vram_bytes)) {
        layout.refusal = G80Refusal::Framebuffer;
        return layout;
    }
    layout.usable = true;
    return layout;
}

// Offsets inside the driver page.
constexpr u32 kChanOffset = 0x000000;
constexpr u32 kNotifierOffset = 0x080000;
constexpr u32 kPushBufferOffset = 0x100000;
constexpr u32 kScratchOffset = 0x180000;
constexpr u32 kChannelBytes = 0x80000;
constexpr u32 kPushBufferBytes = 0x80000;
constexpr u32 kScratchBytes = 0x80000;

constexpr u32 kRamfcOffset = 0x5000;
constexpr u32 kCacheOffset = 0x6000;
constexpr u32 kNullObjectOffset = 0x7000;
constexpr u32 kPushBufferObjectOffset = 0x7020;
constexpr u32 kVramObjectOffset = 0x7040;
constexpr u32 kNotifierObjectOffset = 0x7060;
constexpr u32 k2DObjectOffset = 0x7080;
constexpr u32 kRamhtOffset = 0x8000;
constexpr u32 kRamhtEntries = 4096;
constexpr u32 kContextOffset = 0x20000;

// The six words of a DMA object, and the flags that describe a linear,
// unpaged, read-write user range in video memory.
constexpr u32 kDmaClassReadOnly = 0x02;
constexpr u32 kDmaClassWriteOnly = 0x03;
constexpr u32 kDmaClassReadWrite = 0x3d;
constexpr u32 kDmaClassNull = 0x30;
constexpr u32 kDmaTargetVram = 1;
constexpr u32 kDmaObjectWords = 6;

struct G80DmaObject {
    u32 word[kDmaObjectWords];
};

constexpr u32 dma_object_class(u32 word0) {
    return word0 & 0xffff;
}

constexpr u32 dma_object_target(u32 word0) {
    return (word0 >> 16) & 3;
}

constexpr G80DmaObject g80_dma_object(u32 object_class, u64 base, u64 limit) {
    G80DmaObject object{};
    object.word[0] = object_class | (kDmaTargetVram << 16) | (2u << 18) | (1u << 20);
    object.word[1] = static_cast<u32>(limit);
    object.word[2] = static_cast<u32>(base);
    object.word[3] = static_cast<u32>(base >> 32) & 0xff;
    object.word[3] |= (static_cast<u32>(limit >> 32) & 0xff) << 24;
    object.word[4] = 0;
    object.word[5] = 0x00010000;
    return object;
}

constexpr G80DmaObject g80_context_object(u64 chan) {
    return g80_dma_object(kDmaClassReadOnly, chan + kContextOffset, chan + 0x7ffff);
}

constexpr G80DmaObject g80_null_object() {
    return g80_dma_object(kDmaClassNull, 0, 0);
}

constexpr G80DmaObject g80_push_buffer_object(u64 page) {
    return g80_dma_object(kDmaClassReadWrite, page + kPushBufferOffset,
                          page + kPushBufferOffset + kPushBufferBytes - 1);
}

constexpr G80DmaObject g80_vram_object(u64 limit) {
    return g80_dma_object(kDmaClassReadWrite, 0, limit);
}

constexpr G80DmaObject g80_notifier_object(u64 page) {
    return g80_dma_object(kDmaClassReadWrite, page + kNotifierOffset,
                          page + kNotifierOffset + 0xf);
}

constexpr G80DmaObject g80_2d_object() {
    G80DmaObject object{};
    object.word[0] = kClass2D;
    object.word[5] = 0x00010000;
    return object;
}

// The handle table's hash: the low three 12-bit fields of the handle,
// exclusive-ored.
constexpr u32 ramht_slot(u32 handle) {
    return (handle & 0xfff) ^ ((handle >> 12) & 0xfff) ^ ((handle >> 24) & 0xfff);
}

// A handle table entry's second word: the engine that owns the object and
// the object's offset inside the channel structure.
constexpr u32 ramht_context(u32 engine, u32 object_offset) {
    return (engine << 20) | (object_offset >> 4);
}

}
