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

#include "g80_device.hpp"

#include "../../common/serial.hpp"
#include "../../common/spin_lock.hpp"
#include "../mmio.hpp"
#include "../pci.hpp"
#include "g80_regs.hpp"

namespace hombre::g80 {

namespace {

constexpr u32 kVramSizeRegister = 0x10020c;
constexpr u32 kBar1ModeRegister = 0x1708;
constexpr u32 kBar1ObjectRegister = 0x1704;
constexpr u32 kBar1RemapRegister = 0x1900;
constexpr u32 kBar1RemapCount = 8;
constexpr u32 kBar0Bytes = 16u << 20;
constexpr u32 kDisplayClass = 0x03;
constexpr u32 kLegacyRom = 0xC0000;
constexpr u32 kLegacyRomBytes = 0x40000;
constexpr u32 kDmaObjectWords = 6;
constexpr u32 kDmaTargetVram = 1;

void log(const char* reason) {
    serial::write("g80: ");
    serial::write(reason);
    serial::write("\n");
}

struct Search {
    PciAddress address{};
    bool found = false;
};

bool find_card(void* ctx, PciAddress address, u16 vendor, u16 device) {
    Search& search = *static_cast<Search*>(ctx);
    if (vendor != kG80VendorNvidia || device != kG80DeviceG84m) {
        return false;
    }
    search.address = address;
    search.found = true;
    return true;
}

constinit G80Device device{};

}

bool G80Device::probe(const BootInfo& info, MmioMapper& mmio) {
    if (probed_) {
        return present_;
    }
    probed_ = true;
    mmio_ = &mmio;
    direct_map_base_ = info.direct_map_base;

    Search search;
    pci_scan(&find_card, &search);
    if (!search.found) {
        return false;
    }
    if ((pci_read32(search.address, 0x08) >> 24) != kDisplayClass) {
        return fail("not a display");
    }

    const PciBar bar0 = pci_decode_bar(pci_read32(search.address, 0x10), 0);
    if (bar0.is_io || bar0.is_64bit || bar0.phys == 0) {
        return fail("bar0");
    }
    volatile void* const registers = mmio.map(bar0.phys, kBar0Bytes);
    if (registers == nullptr) {
        return fail("bar0");
    }
    bar0_ = static_cast<volatile u32*>(registers);

    const u32 boot = rd32(kG80PmcBoot0);
    if (((boot >> 20) & 0x1ff) != kG80ChipsetG84) {
        return fail("chipset");
    }

    const u32 size = rd32(kVramSizeRegister);
    vram_bytes_ = static_cast<u64>(size & ~0x3ffu) | (static_cast<u64>(size & 1u) << 32);

    const PciBar bar1 = pci_decode_bar(pci_read32(search.address, 0x14),
                                       pci_read32(search.address, 0x18));
    if (bar1.is_io || bar1.phys == 0) {
        return fail("bar1");
    }
    // The boot log draws in BAR1, which does not decode while it is sized:
    // gathered writes go out first, and no interrupt here draws meanwhile.
    asm volatile("sfence" : : : "memory");
    const u64 interrupts = CpuInterrupts::save();
    const u64 bar1_size = pci_probe_bar_size(search.address, 0x14);
    CpuInterrupts::restore(interrupts);
    if (bar1_size == 0) {
        return fail("bar1");
    }
    bar1_phys_ = bar1.phys;
    bar1_bytes_ = bar1_size < gfx::g80::kBar1Clamp ? bar1_size : gfx::g80::kBar1Clamp;

    const u32 mode = rd32(kBar1ModeRegister);
    facts_.bar1_direct = (mode & 0x80000000u) == 0;
    if (!facts_.bar1_direct) {
        const u64 object = (static_cast<u64>(rd32(kBar1ObjectRegister) & 0x0fffffffu) << 12) |
                           (static_cast<u64>(mode & 0xffffu) << 4);
        if (object > vram_bytes_ || vram_bytes_ - object < kDmaObjectWords * 4) {
            return fail("bar1 object");
        }
        u32 word[kDmaObjectWords] = {};
        for (u32 i = 0; i < kDmaObjectWords; ++i) {
            word[i] = pramin_rd32(object + i * 4);
        }
        facts_.bar1_object_target = (word[0] >> 16) & 3u;
        if (facts_.bar1_object_target != kDmaTargetVram) {
            return fail("bar1 target");
        }
        facts_.bar1_object_base =
            static_cast<u64>(word[2]) | (static_cast<u64>(word[3] & 0xffu) << 32);
    }

    for (u32 i = 0; i < kBar1RemapCount; ++i) {
        if (rd32(kBar1RemapRegister + i * 4) != 0) {
            facts_.remapped = true;
            return fail("remap");
        }
    }

    const u32 rom = rd32(kG80RomWindow) >> 8;
    facts_.vbios_shadow_linear = rom != 0 ? static_cast<u64>(rom) << 16 : 0;

    if (info.fb.phys >= bar1_phys_) {
        const u64 offset = info.fb.phys - bar1_phys_;
        if (offset < bar1_bytes_) {
            facts_.framebuffer_linear =
                facts_.bar1_direct ? offset : facts_.bar1_object_base + offset;
            facts_.framebuffer_bytes =
                static_cast<u64>(info.fb.pitch_bytes) * info.fb.height;
        }
    }

    facts_.chipset = (boot >> 20) & 0x1ff;
    facts_.vram_bytes = vram_bytes_;
    facts_.bar1_bytes = bar1_bytes_;
    present_ = true;
    return true;
}

bool G80Device::fail(const char* reason) {
    log(reason);
    return false;
}

bool G80Device::aperture(u64 offset, u64& out) const {
    if (facts_.bar1_direct) {
        out = offset;
        return true;
    }
    if (offset < facts_.bar1_object_base) {
        return false;
    }
    out = offset - facts_.bar1_object_base;
    return true;
}

u32 G80Device::rd32(u32 reg) const {
    return bar0_ == nullptr ? 0 : bar0_[reg >> 2];
}

void G80Device::wr32(u32 reg, u32 value) const {
    if (bar0_ != nullptr) {
        bar0_[reg >> 2] = value;
    }
}

bool G80Device::map_vram(u64 offset, u64 bytes) {
    u64 at = 0;
    if (mmio_ == nullptr || bytes == 0 || !aperture(offset, at) || at > bar1_bytes_ ||
        bytes > bar1_bytes_ - at) {
        return false;
    }
    volatile void* const mapped = mmio_->map_write_combining(bar1_phys_ + at, bytes);
    if (mapped == nullptr) {
        return false;
    }
    vram_ = static_cast<volatile u8*>(mapped);
    vram_mapped_at_ = offset;
    vram_mapped_bytes_ = bytes;
    return true;
}

u8* G80Device::vram_cpu(u64 offset) const {
    if (vram_ == nullptr || offset < vram_mapped_at_ ||
        offset - vram_mapped_at_ >= vram_mapped_bytes_) {
        return nullptr;
    }
    return const_cast<u8*>(vram_ + (offset - vram_mapped_at_));
}

void G80Device::vram_flush() const {
    asm volatile("sfence" : : : "memory");
}

u32 G80Device::pramin_rd32(u64 offset) const {
    if (bar0_ == nullptr) {
        return 0;
    }
    volatile u32* const window = bar0_ + (kG80PraminWindow >> 2);
    const u32 saved = *window;
    *window = static_cast<u32>(offset >> 16);
    const u32 value = bar0_[(kG80PraminBar + (offset & 0xffffu)) >> 2];
    *window = saved;
    return value;
}

void G80Device::pramin_wr32(u64 offset, u32 value) const {
    if (bar0_ == nullptr) {
        return;
    }
    volatile u32* const window = bar0_ + (kG80PraminWindow >> 2);
    const u32 saved = *window;
    *window = static_cast<u32>(offset >> 16);
    bar0_[(kG80PraminBar + (offset & 0xffffu)) >> 2] = value;
    *window = saved;
}

u32 G80Device::legacy_rom(u8* out, u32 bytes) const {
    if (out == nullptr || bytes == 0 || direct_map_base_ == 0) {
        return 0;
    }
    const u8* const rom = reinterpret_cast<const u8*>(direct_map_base_ + kLegacyRom);
    u16 signature = 0;
    __builtin_memcpy(&signature, rom, sizeof signature);
    if (signature != 0xAA55 && signature != 0xBB77 && signature != 0x4E56) {
        return 0;
    }
    const u32 count = bytes < kLegacyRomBytes ? bytes : kLegacyRomBytes;
    __builtin_memcpy(out, rom, count);
    return count;
}

G80Device& g80_device() {
    return device;
}

}
