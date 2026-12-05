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

// The display driver reaches the graphics processor only through this bus,
// so a host test can drive the whole display path over a fake adapter.

namespace hombre::g80 {

// Why the display driver declined or failed. None is success. The order is
// the order of the checks a takeover runs, which keeps a test's expectation
// readable next to the value it expects.
enum class Refusal : u8 {
    None,
    ForcedVesa,
    NoVesaFramebuffer,
    NoDevice,
    NoClock,
    WrongChipset,
    VbiosMissing,
    VbiosInvalid,
    NoLvdsInDcb,
    AmbiguousLvds,
    DcbHeadMismatch,
    SorNotLvds,
    SorOwnerInvalid,
    HeadNotActive,
    SorNotPowered,
    RasterInvalid,
    RasterMismatch,
    EdidMismatch,
    SurfaceMismatch,
    ChannelBusy,
    AssemblyDirty,
    ContextHandleUnknown,
    PioMemoryUnknown,
    VramLayoutConflict,
    FirmwareBufferInReserve,
    VramMapFailed,
    Bar1NotIdentity,
    HandoverTimeout,
    AcquireTimeout,
    MethodBusy,
    MethodTimeout,
    ChannelError,
    AssemblyMismatch,
    CursorChannelTimeout,
    VerifyFailed,
    RollbackFailed,
};

class G80Bus {
public:
    virtual ~G80Bus() = default;

    // BAR0 registers, 32-bit, offset in bytes from BAR0.
    virtual u32 rd32(u32 offset) = 0;
    virtual void wr32(u32 offset, u32 value) = 0;

    // Microseconds since an arbitrary start, monotonic. 0 means no
    // calibrated clock, and the driver then refuses.
    virtual u64 now_us() = 0;
    virtual void delay_us(u32 us) = 0;

    // Video memory through BAR1. Offsets are absolute video memory offsets;
    // only the range handed to map_vram may be touched.
    virtual bool map_vram(u64 offset, u64 bytes) = 0;
    virtual u8* vram_cpu(u64 offset) = 0;
    virtual void vram_flush() = 0;

    // Video memory through the BAR0 aperture at 0x700000.
    virtual u32 pramin_rd32(u64 vram_offset) = 0;
    virtual void pramin_wr32(u64 vram_offset, u32 value) = 0;

    // The option ROM shadow at physical 0xC0000. Copies up to `bytes` into
    // out and returns the byte count, 0 when the shadow is absent.
    virtual u32 legacy_rom(u8* out, u32 bytes) = 0;

    virtual u64 vram_bytes() = 0;
    virtual u64 bar1_bytes() = 0;
    virtual u64 bar1_phys() = 0;
};

}
