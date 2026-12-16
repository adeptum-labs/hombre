/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND ISC AND BSD-3-Clause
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

/*
 * Ported from OpenBSD sys/dev/pci/if_iwx.c 1.230, if_iwxreg.h 1.75 and
 * if_iwxvar.h 1.50.
 *
 * Copyright (c) 2014, 2016 genua gmbh <info@genua.de>
 *   Author: Stefan Sperling <stsp@openbsd.org>
 * Copyright (c) 2014 Fixup Software Ltd.
 * Copyright (c) 2017, 2019, 2020 Stefan Sperling <stsp@openbsd.org>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 *
 * Based on BSD-licensed source modules in the Linux iwlwifi driver,
 * which were used as the reference documentation for this implementation.
 *
 ******************************************************************************
 *
 * This file is provided under a dual BSD/GPLv2 license.  When using or
 * redistributing this file, you may do so under either license.
 *
 * GPL LICENSE SUMMARY
 *
 * Copyright(c) 2017 Intel Deutschland GmbH
 * Copyright(c) 2018 - 2019 Intel Corporation
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of version 2 of the GNU General Public License as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * BSD LICENSE
 *
 * Copyright(c) 2017 Intel Deutschland GmbH
 * Copyright(c) 2018 - 2019 Intel Corporation
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 *  * Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *  * Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in
 *    the documentation and/or other materials provided with the
 *    distribution.
 *  * Neither the name Intel Corporation nor the names of its
 *    contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 *****************************************************************************
 *
 * Copyright (c) 2007-2010 Damien Bergamini <damien.bergamini@free.fr>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include "iwx.hpp"

#include "../common/format.hpp"
#include "../common/net/iwx_dma.hpp"
#include "../common/net/net_types.hpp"
#include "clock.hpp"
#include "monitor.hpp"

namespace hombre {

namespace {

#ifdef HOMBRE_IWN_TRACE
constexpr bool kTrace = true;
#else
constexpr bool kTrace = false;
#endif

constexpr u16 kVendorIntel = 0x8086;
constexpr u16 kDeviceAx200 = 0x2723;
constexpr u64 kRegisterBytes = 0x4000;
constexpr u64 kPageBytes = 4096;
constexpr u64 kBelow4GiB = u64{1} << 32;
constexpr u8 kPciDeviceOffset = 0x02;
constexpr u8 kPciBar0Offset = 0x10;
constexpr u8 kPciRetryTimeout = 0x40;
constexpr u32 kPciRetryByteMask = 0xFF00u;
constexpr u32 kSpinMostUs = 50;

class Line {
public:
    Line& add(const char* text) {
        while (text != nullptr && *text != '\0' && length_ + 1 < kBytes) {
            buffer_[length_++] = *text++;
        }
        return *this;
    }

    Line& add(char c) {
        if (length_ + 1 < kBytes) {
            buffer_[length_++] = c;
        }
        return *this;
    }

    Line& dec(u64 value) { return number(value, 10); }

    Line& hex(u64 value) { return add("0x").number(value, 16); }

    Line& hex_digits(u64 value, u32 digits) {
        for (u32 i = digits; i > 0; --i) {
            add("0123456789abcdef"[(value >> (4 * (i - 1))) & 0xf]);
        }
        return *this;
    }

    void queue() {
        buffer_[length_] = '\0';
        monitor_log(buffer_);
    }

private:
    static constexpr u32 kBytes = 256;

    Line& number(u64 value, unsigned base) {
        char digits[24];
        if (format_u64(digits, sizeof digits, value, base) != 0) {
            add(digits);
        }
        return *this;
    }

    char buffer_[kBytes]{};
    u32 length_ = 0;
};

[[maybe_unused]] Line& add_location(Line& line, PciAddress address) {
    return line.hex_digits(address.bus, 2)
        .add(':')
        .hex_digits(address.device, 2)
        .add('.')
        .hex_digits(address.function, 1);
}

[[maybe_unused]] Line& add_mac(Line& line, const net::wifi::Radio& radio) {
    char text[18];
    net::format_mac(radio.mac, text);
    return line.add(text);
}

const char* fw_error_name(net::iwx::FwError error) {
    using net::iwx::FwError;
    switch (error) {
    case FwError::Ok: return "ok";
    case FwError::TooShort: return "too short";
    case FwError::BadMagic: return "bad magic";
    case FwError::BadTlv: return "bad TLV";
    case FwError::TooManySections: return "too many sections";
    case FwError::NoSections: return "no sections";
    case FwError::BadLayout: return "bad layout";
    }
    return "unknown";
}

void log_fw_error(net::iwx::FwError error) {
    Line().add("iwx: firmware not valid: ")
        .add(fw_error_name(error))
        .add(" (")
        .dec(static_cast<u8>(error))
        .add(")")
        .queue();
}

u64 page_count(u32 bytes) {
    return (static_cast<u64>(bytes) + kPageBytes - 1) / kPageBytes;
}

bool match_device(void* ctx, PciAddress address, u16 vendor, u16 device) {
    if (vendor != kVendorIntel || device != kDeviceAx200) {
        return false;
    }
    *static_cast<PciAddress*>(ctx) = address;
    return true;
}

}

bool iwx_find(PciAddress& found) {
    PciAddress address{0xff, 0xff, 0xff};
    pci_scan(&match_device, &address);
    if (address.device == 0xff) {
        return false;
    }
    found = address;
    return true;
}

u32 IwxAx200::read_reg(u32 offset) const {
    return *reinterpret_cast<volatile u32*>(regs_ + offset);
}

void IwxAx200::write_reg(u32 offset, u32 value) {
    *reinterpret_cast<volatile u32*>(regs_ + offset) = value;
}

u32 IwxAx200::read_entry(void* ctx, u32 offset) {
    return static_cast<IwxAx200*>(ctx)->read_reg(offset);
}

void IwxAx200::write_entry(void* ctx, u32 offset, u32 value) {
    static_cast<IwxAx200*>(ctx)->write_reg(offset, value);
}

u64 IwxAx200::now_entry(void*) {
    return clock_us();
}

void IwxAx200::pause_for(void*, u32 us) {
    if (us > kSpinMostUs) {
        us = kSpinMostUs;
    }
    if (us != 0) {
        delay_us(us);
    }
}

// The core's lines already start with "iwx:".
void IwxAx200::log_entry(void*, const char* text) {
    if constexpr (kTrace) {
        Line().add(text).queue();
    }
}

void IwxAx200::release_rings(PhysAllocator& pages) {
    if (rings_phys_ != 0 && rings_pages_ != 0) {
        pages.free_pages(rings_phys_, rings_pages_);
    }
    rings_phys_ = 0;
    rings_pages_ = 0;
}

bool IwxAx200::attach(PciAddress address, PhysAllocator& pages, MmioMapper& mmio) {
    address_ = address;
    attached_ = false;
    const auto fail = [this, &pages]() -> bool {
        release_rings(pages);
        core_.attach(net::iwx::Bus{}, net::iwx::PciFacts{},
                     net::iwx::DmaBlock{nullptr, 0, 0});
        return false;
    };
    [[maybe_unused]] const u16 device_id = pci_read16(address, kPciDeviceOffset);
    pci_power_up(address);
    pci_set_command(address, kPciCommandMemorySpace | kPciCommandInterruptDisable,
                    kPciCommandBusMaster);
    pci_disable_msi(address);
    pcie_clear_no_snoop(address);

    const PciBar bar =
        pci_decode_bar(pci_read32(address, kPciBar0Offset),
                       pci_read32(address, static_cast<u8>(kPciBar0Offset + 4)));
    if (bar.is_io || bar.phys == 0) {
        if constexpr (kTrace) {
            Line().add("iwx: BAR0 is not memory").queue();
        }
        return fail();
    }
    regs_ = static_cast<volatile u8*>(mmio.map(bar.phys, kRegisterBytes));
    if (regs_ == nullptr) {
        if constexpr (kTrace) {
            Line().add("iwx: cannot map BAR0").queue();
        }
        return fail();
    }
    const u32 retry = pci_read32(address, kPciRetryTimeout);
    if ((retry & kPciRetryByteMask) != 0) {
        pci_write32(address, kPciRetryTimeout, retry & ~kPciRetryByteMask);
    }

    constexpr net::iwx::RingLayout layout = net::iwx::ring_layout();
    const u64 ring_pages = layout.pages;
    const u64 ring_bytes = ring_pages * kPageBytes;
    const u64 rings_phys = pages.alloc_pages(ring_pages);
    if (rings_phys == 0 || rings_phys > kBelow4GiB ||
        ring_bytes > kBelow4GiB - rings_phys) {
        if (rings_phys != 0) {
            pages.free_pages(rings_phys, ring_pages);
        }
        if constexpr (kTrace) {
            Line().add("iwx: no ring memory below 4 GiB").queue();
        }
        return fail();
    }
    u8* const rings_virt = pages.to_ptr(rings_phys);
    if (rings_virt == nullptr) {
        pages.free_pages(rings_phys, ring_pages);
        return fail();
    }
    rings_phys_ = rings_phys;
    rings_pages_ = ring_pages;

    const u32 hw_rev = read_reg(net::iwx::kCsrHwRev);
    [[maybe_unused]] const u8 pm = pci_find_capability(address, kCapPowerManagement);
    [[maybe_unused]] const u8 msi = pci_find_capability(address, kCapMsi);
    [[maybe_unused]] const u8 msix = pci_find_capability(address, kCapMsix);
    [[maybe_unused]] const u8 pcie = pci_find_capability(address, kCapPciExpress);
    const u16 link_control = pcie_link_control(address);
    const u16 device_control2 = pcie_device_control2(address);
    net::iwx::PciFacts facts{};
    facts.link_control = link_control;
    facts.device_control2 = device_control2;
    facts.hw_rev = hw_rev;
    net::iwx::Bus bus{};
    bus.ctx = this;
    bus.read32 = &IwxAx200::read_entry;
    bus.write32 = &IwxAx200::write_entry;
    bus.now_us = &IwxAx200::now_entry;
    bus.spin_us = &IwxAx200::pause_for;
    bus.log = &IwxAx200::log_entry;
    const net::iwx::DmaBlock rings{rings_virt, rings_phys, ring_bytes};
    const bool ok = core_.attach(bus, facts, rings);
    if constexpr (kTrace) {
        Line line;
        line.add("iwx: ")
            .hex_digits(kVendorIntel, 4)
            .add(':')
            .hex_digits(device_id, 4)
            .add(" at ");
        add_location(line, address);
        line.add(", BAR0 ")
            .hex(bar.phys)
            .add(", HW_REV ")
            .hex(hw_rev)
            .add(", caps PM ")
            .hex(pm)
            .add(" MSI ")
            .hex(msi)
            .add(" MSI-X ")
            .hex(msix)
            .add(" PCIe ")
            .hex(pcie)
            .add(", link ")
            .hex(link_control)
            .add(", devctl2 ")
            .hex(device_control2)
            .add(", MAC ");
        const net::wifi::Radio radio = core_.radio();
        if (core_.mac_ready()) {
            add_mac(line, radio);
        } else {
            line.add("unknown");
        }
        line.queue();
    }
    if (!ok) {
        return fail();
    }
    attached_ = true;
    return true;
}

void IwxAx200::take_firmware(PhysAllocator& pages, u64 phys, u32 bytes) {
    const u64 file_pages = page_count(bytes);
    if (!attached_) {
        if (phys != 0 && file_pages != 0) {
            pages.free_pages(phys, file_pages);
        }
        return;
    }
    const u8* const file = phys != 0 ? pages.to_ptr(phys) : nullptr;
    if (file == nullptr) {
        log_fw_error(net::iwx::FwError::TooShort);
        if (phys != 0 && file_pages != 0) {
            pages.free_pages(phys, file_pages);
        }
        return;
    }
    net::iwx::FwInfo info{};
    const net::iwx::FwError error = net::iwx::parse_firmware(file, bytes, info);
    if (error != net::iwx::FwError::Ok) {
        log_fw_error(error);
        pages.free_pages(phys, file_pages);
        return;
    }
    const net::iwx::FwLayout layout = net::iwx::fw_layout(info);
    if (!layout.valid || layout.pages == 0) {
        log_fw_error(net::iwx::FwError::BadLayout);
        pages.free_pages(phys, file_pages);
        return;
    }
    const u64 fw_pages = layout.pages;
    const u64 fw_bytes = fw_pages * kPageBytes;
    const u64 fw_phys = pages.alloc_pages(fw_pages);
    if (fw_phys == 0 || fw_phys > kBelow4GiB ||
        fw_bytes > kBelow4GiB - fw_phys) {
        if (fw_phys != 0) {
            pages.free_pages(fw_phys, fw_pages);
        }
        Line().add("iwx: no firmware memory below 4 GiB").queue();
        pages.free_pages(phys, file_pages);
        return;
    }
    u8* const fw_virt = pages.to_ptr(fw_phys);
    if (fw_virt == nullptr) {
        pages.free_pages(fw_phys, fw_pages);
        pages.free_pages(phys, file_pages);
        return;
    }
    const net::iwx::FwError handed = core_.take_firmware(
        file, bytes, net::iwx::DmaBlock{fw_virt, fw_phys, fw_bytes});
    if (handed != net::iwx::FwError::Ok) {
        log_fw_error(handed);
        pages.free_pages(fw_phys, fw_pages);
        pages.free_pages(phys, file_pages);
        return;
    }
    // Loading the firmware is the first thing the card needs memory for.
    pci_set_command(address_, kPciCommandBusMaster, 0);
    if constexpr (kTrace) {
        Line().add("iwx: DMA rings ")
            .hex(rings_phys_)
            .add('-')
            .hex(rings_phys_ + rings_pages_ * kPageBytes)
            .add(", firmware ")
            .hex(fw_phys)
            .add('-')
            .hex(fw_phys + fw_bytes)
            .queue();
    }
}

net::wifi::Radio IwxAx200::radio() {
    return core_.radio();
}

bool IwxAx200::quiesce() {
    if (!attached_) {
        return true;
    }
    const bool stopped = core_.quiesce();
    pci_set_command(address_, 0, kPciCommandBusMaster);
    return stopped;
}

}
