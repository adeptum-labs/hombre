/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND ISC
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
 * Ported from OpenBSD sys/dev/pci/if_iwn.c 1.264.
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

#pragma once

#include "../common/net/iwn4965_eeprom.hpp"
#include "../common/net/iwn4965_fw.hpp"
#include "../common/net/wifi_radio.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"
#include "pci.hpp"

// A polled driver for Intel's WiFi Link 4965AGN. Its interrupt stays masked
// and PCI INTx off: the network tick looks at the card.

namespace hombre {

class Iwn4965 {
public:
    // Maps the card, powers it up long enough to read its EEPROM, and powers
    // it down again. Returns false, logged with the registers that tell why,
    // with bus mastering off and the radio Failed, when a step fails. Normal
    // context, at boot.
    bool attach(PciAddress address, MmioMapper& mmio);

    // Whether attach read the EEPROM.
    bool attached() const { return attached_; }

    // Takes the firmware file the caller read into `pages` at phys. A file
    // that does not parse is logged and its pages freed, and the radio
    // stays NoFirmware. Normal context, after attach.
    void take_firmware(PhysAllocator& pages, u64 phys, u32 bytes);

    // The card as the station sees it: ctx this, name "Intel 4965AGN", the
    // EEPROM's address and channels. Also for a card whose attach failed,
    // which then reports Failed.
    net::wifi::Radio radio();

    // Leaves the card touching no memory, for a warm restart. Interrupts
    // may be off. False when it did not stop.
    bool quiesce();

private:
    static net::wifi::RadioState service_entry(void* ctx);
    static bool busy_entry(void* ctx);
    static bool scan_entry(void* ctx, const net::wifi::Ssid* ssid);
    static bool join_entry(void* ctx, const net::wifi::JoinParams& params);
    static bool associate_entry(void* ctx, const net::wifi::JoinParams& params);
    static bool leave_entry(void* ctx);
    static bool send_entry(void* ctx, const u8* frame, u32 bytes);
    static u32 receive_entry(void* ctx, u8* out, u32 capacity, net::wifi::RxInfo& info);
    static u32 missed_beacons_entry(void* ctx);

    u32 read(u32 reg) const;
    void write(u32 reg, u32 value);
    void set_bits(u32 reg, u32 bits);
    void clear_bits(u32 reg, u32 bits);
    u32 prph_read(u32 addr);
    void prph_write(u32 addr, u32 value);

    void power_up();
    bool hw_prepare();
    bool clock_wait();
    bool nic_lock();
    void nic_unlock();
    const char* apm_init();
    void apm_stop_master();
    void apm_stop();
    bool eeprom_lock();
    void eeprom_unlock();
    bool read_eeprom_words();
    void log_attach();
    void log_registers();
    bool fail(const char* step);

    PciAddress address_{};
    u16 device_id_ = 0;
    volatile u8* regs_ = nullptr;
    u32 hw_rev_ = 0;
    // The PCI Express capability, 0 when the card has none.
    u8 pcie_cap_ = 0;
    bool powered_ = false;
    bool eeprom_locked_ = false;
    bool attached_ = false;
    // The radio switch as attach found it: GP_CNTRL bit 27 set is on.
    bool switch_on_ = true;
    net::wifi::RadioState state_ = net::wifi::RadioState::Failed;

    u16 eeprom_words_[net::iwn::kEepromWords]{};
    net::iwn::Eeprom eeprom_{};

    // The firmware file, in pages below 4 GiB, and its sections.
    u64 firmware_phys_ = 0;
    u32 firmware_bytes_ = 0;
    net::iwn::FwImage firmware_{};
};

// Finds the first 4965AGN, 8086:4229 or 8086:4230, on the PCI buses.
bool iwn4965_find(PciAddress& found);

}
