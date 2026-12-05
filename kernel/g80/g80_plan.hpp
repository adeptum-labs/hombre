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

#include "../../common/boot_info.hpp"
#include "../../common/types.hpp"
#include "g80_regs.hpp"
#include "g80_snapshot.hpp"
#include "g80_timing.hpp"
#include "g80_vbios.hpp"

// Deciding whether the firmware's display state can be taken over, laying
// out the video memory the takeover uses and building the method batches.
// Every function here is pure: it reads the snapshot and the tables and
// returns what it found, or a refusal.

namespace hombre::g80 {

inline constexpr u64 kG80ReserveGranule = 2ull << 20;
inline constexpr u64 kG80VramTail = 1ull << 20;
inline constexpr u64 kG80CursorFromReserveEnd = 64ull << 10;
inline constexpr u64 kG80LutFromReserveEnd = 48ull << 10;
inline constexpr u32 kG80ScanoutEntryCount = 24;
// The context handle the scan-out methods name: the firmware's DMA object
// for video memory, which the driver keeps using.
inline constexpr u32 kG80VramHandle = 1;
// The third word of the PIO memory description the firmware and
// xf86-video-nv both leave.
inline constexpr u32 kG80PioMemoryMode = 0x00150000;
inline constexpr u32 kG80CursorEntryCount = 3;

constexpr u64 g80_align_u64(u64 value, u64 alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

struct VramLayout {
    u64 base = 0;
    u64 surface_bytes = 0;
    u64 reserve = 0;
    u32 surface_pitch = 0;
    u64 cursor_offset = 0;
    u64 lut_offset = 0;
};

// The surface starts at the VESA surface's address; the cursor and the LUT
// live at the end of a whole number of 2 MiB pages, beyond the largest
// surface. The last MiB of video memory and the BAR1 aperture bound it.
inline Refusal layout_vram(u64 base, u32 native_width, u32 native_height, u32 vesa_height,
                           u32 vesa_pitch, u64 vram_bytes, u64 bar1_bytes, u64 rom_address,
                           u32 rom_bytes, VramLayout& out) {
    if ((base & 0xff) != 0) {
        return Refusal::VramLayoutConflict;
    }
    VramLayout layout{};
    layout.base = base;
    layout.surface_pitch = pitch_for(native_width);
    const u64 native_bytes = static_cast<u64>(layout.surface_pitch) * native_height;
    const u64 vesa_bytes = static_cast<u64>(vesa_pitch) * vesa_height;
    layout.surface_bytes = native_bytes > vesa_bytes ? native_bytes : vesa_bytes;
    layout.reserve = g80_align_u64(layout.surface_bytes + kG80CursorFromReserveEnd,
                                   kG80ReserveGranule);
    if (vram_bytes < kG80VramTail || layout.reserve > vram_bytes - kG80VramTail ||
        base > vram_bytes - kG80VramTail - layout.reserve || base + layout.reserve > bar1_bytes) {
        return Refusal::VramLayoutConflict;
    }
    if (rom_bytes != 0 && base < rom_address + rom_bytes && rom_address < base + layout.reserve) {
        return Refusal::VramLayoutConflict;
    }
    layout.cursor_offset = layout.base + layout.reserve - kG80CursorFromReserveEnd;
    layout.lut_offset = layout.base + layout.reserve - kG80LutFromReserveEnd;
    out = layout;
    return Refusal::None;
}

struct TakeoverPlan {
    u32 head = 0;
    u32 sor = 0;
    u32 params = 0;  // the armed HEAD_SET_PARAMS
    RasterState raster;
    VramLayout layout;
    bool edid_valid = false;
    EdidTiming edid;
};

// The LUT and the cursor image the firmware scans out of video memory.
struct FirmwareBuffers {
    bool lut = false;
    u64 lut_offset = 0;
    bool cursor = false;
    u64 cursor_offset = 0;
};

inline FirmwareBuffers firmware_buffers(const DisplaySnapshot& snapshot, u32 head) {
    const u32 base = head * kG80HeadMethodsOffset;
    FirmwareBuffers buffers{};
    buffers.lut = (snapshot_armed_or(snapshot, base + kG80MethodLutLo, 0) & kG80LutEnable) != 0;
    buffers.lut_offset = static_cast<u64>(snapshot_armed_or(snapshot, base + kG80MethodLutHi, 0))
                         << 8;
    buffers.cursor =
        (snapshot_armed_or(snapshot, base + kG80MethodCursorControl, 0) & kG80CursorShow) != 0;
    buffers.cursor_offset =
        static_cast<u64>(snapshot_armed_or(snapshot, base + kG80MethodCursorOffset, 0)) << 8;
    return buffers;
}

// True when a buffer the firmware scans out lies in [base, base + bytes).
constexpr bool firmware_buffer_inside(const FirmwareBuffers& buffers, u64 base, u64 bytes) {
    const auto overlaps = [base, bytes](u64 start, u64 length) {
        return start < base + bytes && base < start + length;
    };
    return (buffers.lut && overlaps(buffers.lut_offset, kG80LutBytes)) ||
           (buffers.cursor && overlaps(buffers.cursor_offset, kG80CursorSlotBytes));
}

// The first method whose pending copy differs from its effective one and
// that the takeover never overwrites, so an update would commit it; null
// when there is none.
inline const MethodState* dirty_unwritten_method(const DisplaySnapshot& snapshot, u32 head) {
    for (u32 i = 0; i < snapshot.method_count; ++i) {
        const MethodState& state = snapshot.methods[i];
        if (state.assembly != state.armed && !g80_driver_writes(state.method, head)) {
            return &state;
        }
    }
    return nullptr;
}

// Whether the context handles the firmware armed on the head are ones a
// rollback can write back: the ISO handle is the video memory object the
// driver names itself, and the LUT and cursor handles are that object or
// none.
inline bool firmware_handles_known(const DisplaySnapshot& snapshot, u32 head) {
    const u32 base = head * kG80HeadMethodsOffset;
    const u32 iso = snapshot_armed_or(snapshot, base + kG80MethodIsoDma, ~0u);
    const u32 lut = snapshot_armed_or(snapshot, base + kG80MethodLutDma, ~0u);
    const u32 cursor = snapshot_armed_or(snapshot, base + kG80MethodCursorDma, ~0u);
    return iso == kG80VramHandle && (lut == 0 || lut == kG80VramHandle) &&
           (cursor == 0 || cursor == kG80VramHandle);
}

// Whether the PIO memory description has the shape the driver can extend
// and put back: base 0, any limit, the usual mode word and a zero.
constexpr bool firmware_pio_memory_known(const u32 (&words)[4]) {
    return words[0] == 0 && words[2] == kG80PioMemoryMode && words[3] == 0;
}

// Checks the state the firmware left against the tables, the monitor and
// the loader's framebuffer. Any disagreement refuses. When firmware is not
// null it receives the firmware's LUT and cursor once the head is known,
// also when a later check refuses.
inline Refusal plan_takeover(const DisplaySnapshot& snapshot, const VbiosInfo& vbios,
                             const u8* edid, const FramebufferInfo& fb, u64 vram_bytes,
                             u64 bar1_bytes, u64 bar1_phys, TakeoverPlan& out,
                             FirmwareBuffers* firmware = nullptr) {
    if (!vbios.has_lvds) {
        return Refusal::NoLvdsInDcb;
    }
    const u32 sor = vbios.lvds_sor;
    if (sor > 1) {
        return Refusal::VbiosInvalid;
    }
    u32 sor_control = 0;
    if (!snapshot_armed(snapshot, kG80MethodSorControl + sor * 0x40, sor_control)) {
        return Refusal::SorOwnerInvalid;
    }
    if (g80_sor_protocol(sor_control) != 0) {
        return Refusal::SorNotLvds;
    }
    const u32 owner = g80_sor_owner(sor_control);
    if (owner == 0 || (owner & (owner - 1)) != 0 || owner > 2) {
        return Refusal::SorOwnerInvalid;
    }
    const u32 head = owner == 1 ? 0 : 1;
    const FirmwareBuffers buffers = firmware_buffers(snapshot, head);
    if (firmware != nullptr) {
        *firmware = buffers;
    }
    if ((vbios.lvds_head_mask & (1u << head)) == 0) {
        return Refusal::DcbHeadMismatch;
    }
    if (!head_is_active(snapshot.active_heads, head)) {
        return Refusal::HeadNotActive;
    }
    if ((snapshot.sor_power[sor] & 1) == 0 ||
        (snapshot.sor_power[sor] & (1u << 31)) != 0) {
        return Refusal::SorNotPowered;
    }

    const RasterState raster =
        decode_raster(snapshot_armed_or(snapshot, kG80MethodRasterSize + head * 0x400, 0),
                      snapshot_armed_or(snapshot, kG80MethodRasterSyncEnd + head * 0x400, 0),
                      snapshot_armed_or(snapshot, kG80MethodRasterBlankEnd + head * 0x400, 0),
                      snapshot_armed_or(snapshot, kG80MethodRasterBlankStart + head * 0x400, 0),
                      snapshot_armed_or(snapshot, kG80MethodPixelClock + head * 0x400, 0));
    if (!raster.valid) {
        return Refusal::RasterInvalid;
    }
    const u32 viewport_out =
        snapshot_armed_or(snapshot, kG80MethodViewportSizeOut + head * 0x400, 0);
    if (viewport_out != g80_encode_size(raster.width, raster.height)) {
        return Refusal::RasterMismatch;
    }

    TakeoverPlan plan{};
    if (edid != nullptr && decode_edid(edid, plan.edid)) {
        plan.edid_valid = true;
        if (plan.edid.hactive != raster.width || plan.edid.vactive != raster.height) {
            return Refusal::EdidMismatch;
        }
    }

    const u32 storage = snapshot_armed_or(snapshot, kG80MethodStorage + head * 0x400, 0);
    const u32 size = snapshot_armed_or(snapshot, kG80MethodSize + head * 0x400, 0);
    const u32 params = snapshot_armed_or(snapshot, kG80MethodParams + head * 0x400, 0);
    const u32 offset = snapshot_armed_or(snapshot, kG80MethodOffset + head * 0x400, 0);
    if ((storage & (1u << 20)) == 0 || (storage & 0xf) != 0 ||
        g80_storage_pitch(storage) != fb.pitch_bytes || g80_width(size) != fb.width ||
        g80_height(size) != fb.height || ((params >> 8) & 0xff) != 0xcf ||
        fb.phys < bar1_phys ||
        (static_cast<u64>(offset) << 8) != fb.phys - bar1_phys) {
        return Refusal::SurfaceMismatch;
    }
    if (fb.width > raster.width || fb.height > raster.height) {
        return Refusal::SurfaceMismatch;
    }

    if ((snapshot.core_control & kG80CoreDmaMode) != 0 ||
        (snapshot.method_port & kG80MethodPending) != 0) {
        return Refusal::ChannelBusy;
    }
    if (dirty_unwritten_method(snapshot, head) != nullptr) {
        return Refusal::AssemblyDirty;
    }
    if (!firmware_handles_known(snapshot, head)) {
        return Refusal::ContextHandleUnknown;
    }
    if (!firmware_pio_memory_known(snapshot.pio_memory)) {
        return Refusal::PioMemoryUnknown;
    }

    u64 rom_address = 0;
    u32 rom_bytes = 0;
    if ((snapshot.rom_window & 0x8) != 0 && (snapshot.rom_window & 0x3) == 1) {
        rom_address = static_cast<u64>(snapshot.rom_window & 0xffffff00) << 8;
        rom_bytes = vbios.image_bytes;
    }
    const Refusal layout = layout_vram(static_cast<u64>(offset) << 8, raster.width,
                                       raster.height, fb.height, fb.pitch_bytes, vram_bytes,
                                       bar1_bytes, rom_address, rom_bytes, plan.layout);
    if (layout != Refusal::None) {
        return layout;
    }
    // The takeover zeroes the reserve while the firmware still scans out of
    // it; a LUT or cursor there would turn black, and stay black should the
    // takeover fail before its update.
    if (firmware_buffer_inside(buffers, plan.layout.base, plan.layout.reserve)) {
        return Refusal::FirmwareBufferInReserve;
    }
    plan.head = head;
    plan.sor = sor;
    plan.params = params;
    plan.raster = raster;
    out = plan;
    return Refusal::None;
}

struct ScanoutMethod {
    u32 method = 0;
    u32 value = 0;
};

struct ScanoutBatch {
    ScanoutMethod entries[kG80ScanoutEntryCount] = {};
    u32 count = 0;

    constexpr void add(u32 method, u32 value) {
        if (count < kG80ScanoutEntryCount) {
            entries[count++] = ScanoutMethod{method, value};
        }
    }
};

struct ScanoutSpec {
    u32 head = 0;
    u64 surface_offset = 0;
    u32 surface_width = 0;
    u32 surface_height = 0;
    u32 surface_pitch = 0;
    u32 out_width = 0;
    u32 out_height = 0;
    u64 lut_offset = 0;
    u64 cursor_offset = 0;
    bool cursor_visible = false;
    u32 scaler = 0;
    u32 params = 0;  // the armed HEAD_SET_PARAMS, whose format is replaced
};

// The scan-out methods in the order the engine expects them, with the head's
// offset applied.
constexpr ScanoutBatch build_scanout(const ScanoutSpec& spec) {
    ScanoutBatch batch{};
    const u32 base = spec.head * kG80HeadMethodsOffset;
    batch.add(base + kG80MethodLutLo, g80_encode_lut_lo());
    batch.add(base + kG80MethodLutHi, g80_encode_lut_hi(spec.lut_offset));
    batch.add(base + kG80MethodLutDma, 1);
    batch.add(base + kG80MethodOffset, g80_encode_buffer_offset(spec.surface_offset));
    batch.add(base + kG80MethodOffset2, 0);
    batch.add(base + kG80MethodSize,
              g80_encode_size(spec.surface_width, spec.surface_height));
    batch.add(base + kG80MethodStorage, g80_encode_storage(spec.surface_pitch));
    batch.add(base + kG80MethodParams, g80_encode_params(spec.params));
    batch.add(base + kG80MethodIsoDma, 1);
    batch.add(base + kG80MethodCursorControl, g80_encode_cursor_control(spec.cursor_visible));
    batch.add(base + kG80MethodCursorOffset, g80_encode_buffer_offset(spec.cursor_offset));
    batch.add(base + kG80MethodCursorDma, 1);
    batch.add(base + kG80MethodScaler, g80_encode_scaler(spec.scaler));
    batch.add(base + kG80MethodViewportIn, 0);
    batch.add(base + kG80MethodViewportSizeIn,
              g80_encode_size(spec.surface_width, spec.surface_height));
    batch.add(base + kG80MethodViewportSizeOut, g80_encode_size(spec.out_width, spec.out_height));
    batch.add(base + kG80MethodViewportSizeOutMin,
              g80_encode_size(spec.out_width, spec.out_height));
    return batch;
}

// The first batch of a takeover: the cleared methods with 0, then the
// scan-out methods.
constexpr ScanoutBatch build_takeover(const ScanoutSpec& spec) {
    ScanoutBatch batch{};
    const u32 base = spec.head * kG80HeadMethodsOffset;
    batch.add(kG80MethodNotifierControl, 0);
    batch.add(kG80MethodNotifierDma, 0);
    batch.add(base + kG80MethodPresentControl, 0);
    batch.add(base + kG80MethodOverscan, 0);
    batch.add(base + kG80MethodDefaultBaseColor, 0);
    const ScanoutBatch scanout = build_scanout(spec);
    for (u32 i = 0; i < scanout.count; ++i) {
        batch.add(scanout.entries[i].method, scanout.entries[i].value);
    }
    return batch;
}

// Showing or hiding the cursor alone still carries its offset and context,
// because the engine refuses an ISO context without them.
constexpr ScanoutBatch build_cursor_scanout(u32 head, u64 cursor_offset, bool visible) {
    ScanoutBatch batch{};
    const u32 base = head * kG80HeadMethodsOffset;
    batch.add(base + kG80MethodCursorControl, g80_encode_cursor_control(visible));
    batch.add(base + kG80MethodCursorOffset, g80_encode_buffer_offset(cursor_offset));
    batch.add(base + kG80MethodCursorDma, 1);
    return batch;
}

// The 257-entry ramp: 10-bit red, green and blue with an alpha byte, each
// entry one quarter of full scale. Entry 256 repeats entry 255.
inline void build_lut(u8* out) {
    if (out == nullptr) {
        return;
    }
    for (u32 i = 0; i < kG80LutEntries; ++i) {
        const u32 level = i < 256 ? i : 255;
        const u16 value = static_cast<u16>((level * 0x101) >> 2);
        u8* entry = out + i * kG80LutEntryBytes;
        entry[0] = static_cast<u8>(value);
        entry[1] = static_cast<u8>(value >> 8);
        entry[2] = static_cast<u8>(value);
        entry[3] = static_cast<u8>(value >> 8);
        entry[4] = static_cast<u8>(value);
        entry[5] = static_cast<u8>(value >> 8);
        entry[6] = 0;
        entry[7] = 0;
    }
}

// The cleared and scan-out values in effect when the takeover began, for
// putting the firmware's picture back.
inline ScanoutBatch build_restore(const DisplaySnapshot& snapshot, u32 head) {
    ScanoutBatch batch{};
    const u32 base = head * kG80HeadMethodsOffset;
    const u32 cleared[] = {kG80MethodNotifierControl, kG80MethodNotifierDma,
                           base + kG80MethodPresentControl, base + kG80MethodOverscan,
                           base + kG80MethodDefaultBaseColor};
    for (const u32 method : cleared) {
        batch.add(method, snapshot_armed_or(snapshot, method, 0));
    }
    for (const MethodRegister& entry : kG80HeadMethods) {
        const u32 method = entry.method + head * kG80HeadMethodsOffset;
        if (!g80_has_scanout_method(method)) {
            continue;
        }
        batch.add(method, snapshot_armed_or(snapshot, method, 0));
    }
    return batch;
}

}
