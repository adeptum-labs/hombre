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
#include "../../common/gfx/g80/g80_layout.hpp"

namespace hombre {

class MmioMapper;

}

namespace hombre::g80 {

// The one G84 the kernel drives. Probing finds it on the PCI bus, maps its
// registers and reads what the two drivers need to know of its memory. It
// changes no device register; the BAR size probe writes only BAR1's PCI
// config address dwords and the command register's memory decoding bit, and
// puts them back. It runs at boot from one caller at a time.
class G80Device {
public:
    G80Device() = default;

    // Finds 10de:0407, maps BAR0 uncached and fills facts(). False, with
    // the reason on serial, when the card is absent or cannot be used.
    bool probe(const BootInfo& info, MmioMapper& mmio);
    bool present() const { return present_; }

    u32 rd32(u32 reg) const;
    void wr32(u32 reg, u32 value) const;

    // Maps video memory [offset, offset + bytes) through BAR1
    // write-combining. Offsets are absolute video memory addresses, as the
    // display driver uses them.
    bool map_vram(u64 offset, u64 bytes);
    u8* vram_cpu(u64 offset) const;
    void vram_flush() const;

    // Video memory through the BAR0 aperture, whose window register is put
    // back after each access.
    u32 pramin_rd32(u64 offset) const;
    void pramin_wr32(u64 offset, u32 value) const;

    // The option ROM shadow at physical 0xC0000, or 0 when it does not
    // start with a ROM signature.
    u32 legacy_rom(u8* out, u32 bytes) const;

    u64 vram_bytes() const { return vram_bytes_; }
    u64 bar1_bytes() const { return bar1_bytes_; }
    u64 bar1_phys() const { return bar1_phys_; }
    const gfx::g80::G80Probe& facts() const { return facts_; }

private:
    bool fail(const char* reason);
    bool aperture(u64 offset, u64& out) const;

    MmioMapper* mmio_ = nullptr;
    volatile u32* bar0_ = nullptr;
    volatile u8* vram_ = nullptr;
    u64 vram_mapped_at_ = 0;
    u64 vram_mapped_bytes_ = 0;
    u64 direct_map_base_ = 0;
    u64 vram_bytes_ = 0;
    u64 bar1_phys_ = 0;
    u64 bar1_bytes_ = 0;
    bool present_ = false;
    bool probed_ = false;
    gfx::g80::G80Probe facts_{};
};

// The card the boot found; probe() sets it up once.
G80Device& g80_device();

}
