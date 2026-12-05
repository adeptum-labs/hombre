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

#include "../../common/types.hpp"

// The registers, the core channel methods and their field encodings for a
// G84 display engine. Every method the display driver writes has a readable
// pending copy at its register and the effective copy four bytes later.

namespace hombre::g80 {

inline constexpr u32 kG80PmcBoot0 = 0x000000;
inline constexpr u32 kG80PextdevBoot0 = 0x101000;
inline constexpr u32 kG80PraminWindow = 0x001700;
inline constexpr u32 kG80PraminBar = 0x700000;
inline constexpr u32 kG80PraminBytes = 1u << 20;

inline constexpr u32 kG80DisplayCaps = 0x610000;
inline constexpr u32 kG80DisplayIntr0 = 0x610020;
inline constexpr u32 kG80DisplayIntr1 = 0x610024;
inline constexpr u32 kG80SupervisorMask = 0x610030;
inline constexpr u32 kG80HeadActive = 0x610050;
inline constexpr u32 kG80TrapAddress = 0x610080;
inline constexpr u32 kG80TrapData = 0x610084;
inline constexpr u32 kG80DisplayCapsCopy = 0x610184;
inline constexpr u32 kG80HeadCapsCopy = 0x610190;
inline constexpr u32 kG80DacCapsCopy = 0x6101d0;
inline constexpr u32 kG80SorCapsCopy = 0x6101e0;
inline constexpr u32 kG80CoreControl = 0x610200;
inline constexpr u32 kG80CursorControl = 0x610270;
inline constexpr u32 kG80CoreMethodPort = 0x610300;
inline constexpr u32 kG80CoreMethodData = 0x610304;
inline constexpr u32 kG80PioMemory = 0x610380;
inline constexpr u32 kG80Handover = 0x6194e8;
inline constexpr u32 kG80RomWindow = 0x619f04;

inline constexpr u32 kG80DisplayCapsSource = 0x614004;
inline constexpr u32 kG80HeadCapsSource = 0x616100;
inline constexpr u32 kG80DacCapsSource = 0x61a000;
inline constexpr u32 kG80SorCapsSource = 0x61c000;
inline constexpr u32 kG80VpllControl = 0x614100;
inline constexpr u32 kG80VpllStage1 = 0x614104;
inline constexpr u32 kG80VpllStage2 = 0x614108;
// The head clock register xf86-video-nv writes in supervisor stage 2. This
// driver only reads it, for the log.
inline constexpr u32 kG80HeadClockControl = 0x614200;
// The SOR clock register a modeset's supervisor programs. Only read, to see
// that an update left it alone.
inline constexpr u32 kG80SorClockControl = 0x614300;
inline constexpr u32 kG80SorPower = 0x61c004;
inline constexpr u32 kG80SorStatus = 0x61c030;

inline constexpr u32 kG80CursorPositionControl = 0x647080;
inline constexpr u32 kG80CursorPosition = 0x647084;

inline constexpr u32 kG80HeadStride = 0x800;
inline constexpr u32 kG80SorStride = 0x800;
inline constexpr u32 kG80DacStride = 0x800;
inline constexpr u32 kG80CursorHeadStride = 0x1000;

// The I2C pad of each physical DDC port.
inline constexpr u32 kG80I2cPads[10] = {0x00e138, 0x00e150, 0x00e168, 0x00e180, 0x00e254,
                                        0x00e274, 0x00e764, 0x00e780, 0x00e79c, 0x00e7b8};

inline constexpr u32 kG80ChipsetG84 = 0x084;
inline constexpr u32 kG80ClassG84 = 0x827d;
inline constexpr u32 kG80VendorNvidia = 0x10de;
inline constexpr u32 kG80DeviceG84m = 0x0407;

// The display engine interrupts and supervisor bits.
inline constexpr u32 kG80Intr0ChannelError = 1u << 16;
inline constexpr u32 kG80Intr1Vbi = 1u << 8;
inline constexpr u32 kG80SupervisorAck = 0x80000000;

// The core channel.
inline constexpr u32 kG80CoreDmaMode = 1u << 4;
inline constexpr u32 kG80CoreOwned = 1u << 30;
inline constexpr u32 kG80MethodPending = 1u << 31;
inline constexpr u32 kG80MethodPortValue = 0x80010001;

inline constexpr u32 kG80MethodUpdate = 0x0080;
inline constexpr u32 kG80MethodNotifierControl = 0x0084;
inline constexpr u32 kG80MethodNotifierDma = 0x0088;
inline constexpr u32 kG80MethodDacControl = 0x0400;
inline constexpr u32 kG80MethodSorControl = 0x0600;
inline constexpr u32 kG80MethodPiorControl = 0x0700;

inline constexpr u32 kG80MethodPresentControl = 0x0800;
inline constexpr u32 kG80MethodPixelClock = 0x0804;
inline constexpr u32 kG80MethodHeadControl = 0x0808;
inline constexpr u32 kG80MethodOverscan = 0x0810;
inline constexpr u32 kG80MethodRasterSize = 0x0814;
inline constexpr u32 kG80MethodRasterSyncEnd = 0x0818;
inline constexpr u32 kG80MethodRasterBlankEnd = 0x081c;
inline constexpr u32 kG80MethodRasterBlankStart = 0x0820;
inline constexpr u32 kG80MethodRasterVertBlank2 = 0x0824;
inline constexpr u32 kG80MethodRasterVertBlankDmi = 0x0828;
inline constexpr u32 kG80MethodDefaultBaseColor = 0x082c;
inline constexpr u32 kG80MethodLutLo = 0x0840;
inline constexpr u32 kG80MethodLutHi = 0x0844;
inline constexpr u32 kG80MethodLutDma = 0x085c;
inline constexpr u32 kG80MethodOffset = 0x0860;
inline constexpr u32 kG80MethodOffset2 = 0x0864;
inline constexpr u32 kG80MethodSize = 0x0868;
inline constexpr u32 kG80MethodStorage = 0x086c;
inline constexpr u32 kG80MethodParams = 0x0870;
inline constexpr u32 kG80MethodIsoDma = 0x0874;
inline constexpr u32 kG80MethodCursorControl = 0x0880;
inline constexpr u32 kG80MethodCursorOffset = 0x0884;
inline constexpr u32 kG80MethodCursorDma = 0x089c;
inline constexpr u32 kG80MethodDither = 0x08a0;
inline constexpr u32 kG80MethodScaler = 0x08a4;
inline constexpr u32 kG80MethodProcamp = 0x08a8;
inline constexpr u32 kG80MethodViewportIn = 0x08c0;
inline constexpr u32 kG80MethodViewportSizeIn = 0x08c8;
inline constexpr u32 kG80MethodViewportSizeOut = 0x08d8;
inline constexpr u32 kG80MethodViewportSizeOutMin = 0x08dc;
inline constexpr u32 kG80MethodBaseUsage = 0x0900;
inline constexpr u32 kG80MethodOverlayUsage = 0x0904;

inline constexpr u32 kG80HeadMethodsOffset = 0x400;
inline constexpr u32 kG80HeadRegistersOffset = 0x540;

inline constexpr u32 kG80LutEntries = 257;
inline constexpr u32 kG80LutEntryBytes = 8;
inline constexpr u32 kG80LutBytes = kG80LutEntries * kG80LutEntryBytes;
inline constexpr u32 kG80CursorBytes = 64 * 64 * 4;
inline constexpr u32 kG80CursorSlotBytes = 16u << 10;
// Bit 31 of HEAD_SET_BASE_LUT_LO enables the LUT; bit 31 of
// HEAD_SET_CONTROL_CURSOR shows the cursor.
inline constexpr u32 kG80LutEnable = 1u << 31;
inline constexpr u32 kG80CursorShow = 1u << 31;

struct MethodRegister {
    u32 method;
    u32 reg;
};

// The readback pairs outside the per-head block: the two global methods,
// the three DACs, the two SORs and the three PIORs.
inline constexpr MethodRegister kG80GlobalMethods[] = {
    {kG80MethodNotifierControl, 0x610bb8},
    {kG80MethodNotifierDma, 0x610b9c},
};

inline constexpr MethodRegister kG80DacMethods[] = {
    {kG80MethodDacControl, 0x610b58},
    {0x0404, 0x610bdc},
    {0x0420, 0x610bc4},
};

inline constexpr MethodRegister kG80SorMethods[] = {
    {kG80MethodSorControl, 0x610b70},
};

inline constexpr MethodRegister kG80PiorMethods[] = {
    {kG80MethodPiorControl, 0x610b80},
};

// The head methods of head 0; head 1 adds 0x400 to the method and 0x540 to
// the register.
inline constexpr MethodRegister kG80HeadMethods[] = {
    {0x0800, 0x610ad8}, {kG80MethodPixelClock, 0x610ad0}, {kG80MethodHeadControl, 0x610a48},
    {0x080c, 0x610a78}, {kG80MethodOverscan, 0x610ac0}, {kG80MethodRasterSize, 0x610af8},
    {kG80MethodRasterSyncEnd, 0x610b00}, {kG80MethodRasterBlankEnd, 0x610ae8},
    {kG80MethodRasterBlankStart, 0x610af0}, {kG80MethodRasterVertBlank2, 0x610b08},
    {kG80MethodRasterVertBlankDmi, 0x610b10}, {kG80MethodDefaultBaseColor, 0x610a68},
    {0x0830, 0x610a60}, {0x0838, 0x610a40}, {kG80MethodLutLo, 0x610a24},
    {kG80MethodLutHi, 0x610a2c}, {0x0848, 0x610aa8}, {0x084c, 0x610ab0},
    {kG80MethodLutDma, 0x610c5c}, {kG80MethodOffset, 0x610a84}, {kG80MethodOffset2, 0x610a90},
    {kG80MethodSize, 0x610b18}, {kG80MethodStorage, 0x610b20}, {kG80MethodParams, 0x610ac8},
    {kG80MethodIsoDma, 0x610a38}, {0x0878, 0x610c50}, {kG80MethodCursorControl, 0x610a58},
    {kG80MethodCursorOffset, 0x610a9c}, {kG80MethodCursorDma, 0x610c68},
    {kG80MethodDither, 0x610a70}, {kG80MethodScaler, 0x610a50}, {kG80MethodProcamp, 0x610ae0},
    {kG80MethodViewportIn, 0x610b28}, {0x08c4, 0x610b30}, {kG80MethodViewportSizeIn, 0x610b40},
    {0x08d4, 0x610b38}, {kG80MethodViewportSizeOut, 0x610b48},
    {kG80MethodViewportSizeOutMin, 0x610b50}, {kG80MethodBaseUsage, 0x610a18},
    {kG80MethodOverlayUsage, 0x610ab8}, {0x0910, 0x610c70}, {0x0914, 0x610c78},
};

constexpr bool g80_is_dac_method(u32 method) {
    return method >= 0x0400 && method < 0x0580;
}

constexpr bool g80_is_sor_method(u32 method) {
    return method >= 0x0600 && method < 0x0680;
}

constexpr bool g80_is_pior_method(u32 method) {
    return method >= 0x0700 && method < 0x0800;
}

constexpr bool g80_is_head_method(u32 method) {
    return method >= 0x0800 && method < 0x1000;
}

// The head a method belongs to, 0 or 1; 0 for a method outside the head
// blocks.
constexpr u32 g80_method_head(u32 method) {
    return method >= 0x0c00 && method < 0x1000 ? 1 : 0;
}

// The method with its head offset removed.
constexpr u32 g80_head_relative_method(u32 method) {
    return method - g80_method_head(method) * kG80HeadMethodsOffset;
}

// The pending copy's register of a core method, 0 when the method has none.
constexpr u32 g80_method_register(u32 method) {
    for (const MethodRegister& entry : kG80GlobalMethods) {
        if (method == entry.method) {
            return entry.reg;
        }
    }
    if (g80_is_dac_method(method)) {
        const u32 index = (method - 0x0400) / 0x80;
        for (const MethodRegister& entry : kG80DacMethods) {
            if (method == entry.method + index * 0x80) {
                return entry.reg + index * 8;
            }
        }
        return 0;
    }
    if (g80_is_sor_method(method)) {
        const u32 index = (method - 0x0600) / 0x40;
        return method == kG80MethodSorControl + index * 0x40 ? 0x610b70 + index * 8 : 0;
    }
    if (g80_is_pior_method(method)) {
        const u32 index = (method - 0x0700) / 0x40;
        return method == kG80MethodPiorControl + index * 0x40 ? 0x610b80 + index * 8 : 0;
    }
    if (!g80_is_head_method(method)) {
        return 0;
    }
    const u32 head = g80_method_head(method);
    const u32 relative = g80_head_relative_method(method);
    for (const MethodRegister& entry : kG80HeadMethods) {
        if (relative == entry.method) {
            return entry.reg + head * kG80HeadRegistersOffset;
        }
    }
    return 0;
}

// A method whose value the takeover must leave alone.
constexpr bool g80_has_frozen_method(u32 method) {
    if (method == kG80MethodNotifierControl || method == kG80MethodNotifierDma) {
        return true;
    }
    if (g80_is_dac_method(method) || g80_is_sor_method(method) || g80_is_pior_method(method)) {
        return true;
    }
    if (!g80_is_head_method(method)) {
        return false;
    }
    switch (g80_head_relative_method(method)) {
    case 0x0800:
    case kG80MethodPixelClock:
    case kG80MethodHeadControl:
    case 0x080c:
    case kG80MethodOverscan:
    case kG80MethodRasterSize:
    case kG80MethodRasterSyncEnd:
    case kG80MethodRasterBlankEnd:
    case kG80MethodRasterBlankStart:
    case kG80MethodRasterVertBlank2:
    case kG80MethodRasterVertBlankDmi:
    case kG80MethodDefaultBaseColor:
    case 0x0830:
    case 0x0838:
    case 0x0848:
    case 0x084c:
    case 0x0878:
    case kG80MethodDither:
    case kG80MethodProcamp:
    case 0x08c4:
    case 0x08d4:
    case kG80MethodBaseUsage:
    case kG80MethodOverlayUsage:
    case 0x0910:
    case 0x0914:
        return true;
    default:
        return false;
    }
}

// The methods xf86-video-nv sets to 0 once it holds the core channel: the
// notifier and, on the head it drives, the present control, the overscan
// colour and the default base colour. The first batch of a takeover clears
// them the same way, and a rollback writes the firmware's values back.
constexpr bool g80_has_cleared_method(u32 method, u32 head) {
    if (method == kG80MethodNotifierControl || method == kG80MethodNotifierDma) {
        return true;
    }
    if (!g80_is_head_method(method) || g80_method_head(method) != head) {
        return false;
    }
    switch (g80_head_relative_method(method)) {
    case kG80MethodPresentControl:
    case kG80MethodOverscan:
    case kG80MethodDefaultBaseColor:
        return true;
    default:
        return false;
    }
}

// A frozen method that the hardware documents well enough to write its
// effective value back.
constexpr bool g80_has_replayable_method(u32 method) {
    if (g80_is_dac_method(method)) {
        return (method - 0x0400) % 0x80 == 0;
    }
    if (g80_is_sor_method(method)) {
        return (method - 0x0600) % 0x40 == 0;
    }
    if (g80_is_pior_method(method)) {
        return (method - 0x0700) % 0x40 == 0;
    }
    if (!g80_is_head_method(method)) {
        return false;
    }
    const u32 relative = g80_head_relative_method(method);
    if (relative >= kG80MethodPixelClock && relative <= kG80MethodDefaultBaseColor) {
        return true;
    }
    switch (relative) {
    case kG80MethodDither:
    case kG80MethodProcamp:
    case kG80MethodBaseUsage:
    case kG80MethodOverlayUsage:
        return true;
    default:
        return false;
    }
}

// A method the takeover sets on the head that drives the panel.
constexpr bool g80_has_scanout_method(u32 method) {
    if (!g80_is_head_method(method)) {
        return false;
    }
    switch (g80_head_relative_method(method)) {
    case kG80MethodLutLo:
    case kG80MethodLutHi:
    case kG80MethodLutDma:
    case kG80MethodOffset:
    case kG80MethodOffset2:
    case kG80MethodSize:
    case kG80MethodStorage:
    case kG80MethodParams:
    case kG80MethodIsoDma:
    case kG80MethodCursorControl:
    case kG80MethodCursorOffset:
    case kG80MethodCursorDma:
    case kG80MethodScaler:
    case kG80MethodViewportIn:
    case kG80MethodViewportSizeIn:
    case kG80MethodViewportSizeOut:
    case kG80MethodViewportSizeOutMin:
        return true;
    default:
        return false;
    }
}

// A method whose pending value the takeover overwrites before its first
// update: the scan-out and cleared methods of the panel's head, and the
// replayable methods, which get their effective value back.
constexpr bool g80_driver_writes(u32 method, u32 head) {
    if (g80_has_cleared_method(method, head) || g80_has_replayable_method(method)) {
        return true;
    }
    return g80_has_scanout_method(method) && g80_method_head(method) == head;
}

constexpr u32 g80_align_up(u32 value, u32 alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

constexpr u32 g80_width(u32 size) {
    return size & 0x7fff;
}

constexpr u32 g80_height(u32 size) {
    return (size >> 16) & 0x7fff;
}

constexpr u32 g80_encode_size(u32 width, u32 height) {
    return (width & 0x7fff) | (height & 0x7fff) << 16;
}

constexpr u32 g80_encode_pixel_clock(u32 khz) {
    return (khz & 0x3fffff) | 2u << 22;
}

constexpr u32 g80_encode_storage(u32 pitch_bytes) {
    return (pitch_bytes & 0x3ff00) | 1u << 20;
}

constexpr u32 g80_storage_pitch(u32 storage) {
    return storage & 0x3ff00;
}

constexpr u32 g80_encode_lut_lo() {
    return 0xC0000000;
}

constexpr u32 g80_encode_lut_hi(u64 offset) {
    return static_cast<u32>(offset >> 8);
}

constexpr u32 g80_encode_buffer_offset(u64 offset) {
    return static_cast<u32>(offset >> 8);
}

constexpr u32 g80_encode_scaler(u32 taps) {
    return taps & 0x1f;
}

// FORMAT 15:8 selects A8R8G8B8. Every other field, KIND and PART_STRIDE
// among them, keeps the value the firmware armed.
constexpr u32 g80_encode_params(u32 armed) {
    return (armed & ~0x0000FF00u) | 0x0000CF00u;
}

constexpr u32 g80_encode_cursor_control(bool visible) {
    return 0x05000000 | (visible ? kG80CursorShow : 0);
}

constexpr u32 g80_encode_sor_control(u32 owner, u32 protocol, bool hsync, bool vsync, bool de) {
    return (owner & 0xf) | (protocol & 0xf) << 8 | (hsync ? 1u << 12 : 0) |
           (vsync ? 1u << 13 : 0) | (de ? 1u << 14 : 0);
}

constexpr u32 g80_sor_owner(u32 control) {
    return control & 0xf;
}

constexpr u32 g80_sor_protocol(u32 control) {
    return (control >> 8) & 0xf;
}

}
