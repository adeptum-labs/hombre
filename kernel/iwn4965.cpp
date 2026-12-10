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

// The steps follow iwn_attach, iwn_hw_prepare, iwn_apm_init, iwn_read_eeprom
// and iwn_apm_stop. Where upstream spins on a register at boot, this waits
// with io_wait; only the EEPROM's word reads spin, 5 us at a time, as
// iwn_read_prom_data does.

#include "iwn4965.hpp"

#include "../common/format.hpp"
#include "../common/net/net_types.hpp"
#include "../common/serial.hpp"
#include "clock.hpp"
#include "io_wait.hpp"
#include "virtio_pci.hpp"

namespace hombre {

namespace {

namespace iwn = net::iwn;
using net::wifi::RadioState;

#ifdef HOMBRE_IWN_TRACE
constexpr bool kTrace = true;
#else
constexpr bool kTrace = false;
#endif

constexpr u16 kVendorIntel = 0x8086;
constexpr u16 kDevice4965First = 0x4229;
constexpr u16 kDevice4965Second = 0x4230;
constexpr u64 kRegisterBytes = 0x2000;
constexpr u64 kPageBytes = 4096;

constexpr u8 kPciDeviceOffset = 0x02;
constexpr u8 kPciStatusOffset = 0x06;
constexpr u16 kPciStatusCapabilities = 1u << 4;
constexpr u8 kPciCapabilityPointer = 0x34;
constexpr u32 kMaxCapabilities = 48;
constexpr u8 kCapPowerManagement = 0x01;
constexpr u8 kCapPciExpress = 0x10;
// The power management control and status register, and its state bits.
constexpr u8 kPmControl = 0x04;
constexpr u32 kPmStateMask = 3;
// PCI_PCIE_LCSR and PCI_PCIE_LCSR_ASPM_L1.
constexpr u8 kPcieLinkControl = 0x10;
constexpr u32 kPcieLinkAspmL1 = 1u << 1;
// The dword holding the device's PCI retry timeout, register 0x41.
constexpr u8 kPciRetryTimeout = 0x40;

// A device leaving D3hot needs 10 ms before it answers again.
constexpr u64 kWakeUs = 10000;
// iwn_hw_prepare: 5 x 10 us for NIC_READY, 15000 x 10 us for PREPARE_DONE.
constexpr u64 kNicReadyUs = 50;
constexpr u64 kPrepareUs = 150000;
// iwn_clock_wait: 2500 x 10 us.
constexpr u64 kClockUs = 25000;
// iwn_nic_lock: 1000 x 10 us.
constexpr u64 kNicLockUs = 10000;
// iwn_eeprom_lock: 100 requests, each looked at 100 x 10 us.
constexpr u32 kEepromLockRequests = 100;
constexpr u64 kEepromLockUs = 1000;
// iwn_read_prom_data: 10 x 5 us for each word.
constexpr u32 kEepromWordTries = 10;
constexpr u64 kEepromWordDelayUs = 5;
// iwn_apm_stop_master: 100 x 10 us.
constexpr u64 kStopMasterUs = 1000;
// The EEPROM's signature: IWN_EEPROM_GP's low 3 bits are 0 without one.
constexpr u32 kEepromSignatureMask = 0x7;
constexpr u32 kEepromDumpBytesPerLine = 32;

// One log line, built in place and written with its newline; what does not
// fit is cut off.
class Line {
public:
    Line& add(const char* text) {
        while (*text != '\0' && length_ < kRoom) {
            buffer_[length_++] = *text++;
        }
        return *this;
    }

    Line& add(char c) {
        if (length_ < kRoom) {
            buffer_[length_++] = c;
        }
        return *this;
    }

    Line& dec(u64 value) { return number(value, 10); }

    Line& sdec(i64 value) {
        if (value < 0) {
            add('-');
            return number(static_cast<u64>(-value), 10);
        }
        return number(static_cast<u64>(value), 10);
    }

    Line& hex(u64 value) { return add("0x").number(value, 16); }

    // value in exactly `digits` hex digits, without a prefix.
    Line& hex_digits(u64 value, u32 digits) {
        for (u32 i = digits; i > 0; --i) {
            add("0123456789abcdef"[(value >> (4 * (i - 1))) & 0xF]);
        }
        return *this;
    }

    void send() {
        buffer_[length_] = '\n';
        buffer_[length_ + 1] = '\0';
        serial::write(buffer_);
    }

private:
    static constexpr u32 kBytes = 200;
    static constexpr u32 kRoom = kBytes - 2;

    Line& number(u64 value, unsigned base) {
        char digits[24];
        if (format_u64(digits, sizeof digits, value, base) != 0) {
            add(digits);
        }
        return *this;
    }

    char buffer_[kBytes];
    u32 length_ = 0;
};

Line& add_location(Line& line, PciAddress address) {
    return line.hex_digits(address.bus, 2)
        .add(':')
        .hex_digits(address.device, 2)
        .add('.')
        .hex_digits(address.function, 1);
}

void pause_for(u64 us) {
    io_wait([] { return false; }, us);
}

bool match_device(void* ctx, PciAddress address, u16 vendor, u16 device) {
    if (vendor != kVendorIntel || (device != kDevice4965First && device != kDevice4965Second)) {
        return false;
    }
    *static_cast<PciAddress*>(ctx) = address;
    return true;
}

// The configuration space offset of the capability `id`, 0 when the
// device has none. The walk is bounded, as a broken list may loop.
u8 find_capability(PciAddress address, u8 id) {
    if ((pci_read16(address, kPciStatusOffset) & kPciStatusCapabilities) == 0) {
        return 0;
    }
    u8 at = pci_read8(address, kPciCapabilityPointer) & 0xFC;
    for (u32 n = 0; n < kMaxCapabilities && at >= 0x40; ++n) {
        const u32 header = pci_read32(address, at);
        if ((header & 0xFF) == id) {
            return at;
        }
        at = static_cast<u8>(header >> 8) & 0xFC;
    }
    return 0;
}

// The EEPROM as read, 32 bytes a line with the byte offset in front, for a
// trace kernel's log.
void log_eeprom(const u16* words) {
    constexpr u32 kWordsPerLine = kEepromDumpBytesPerLine / 2;
    for (u32 first = 0; first < iwn::kEepromWords; first += kWordsPerLine) {
        Line line;
        line.add("iwn: eeprom ").hex_digits(first * 2, 3).add(':');
        for (u32 i = 0; i < kWordsPerLine; ++i) {
            const u16 word = words[first + i];
            line.add(' ').hex_digits(word & 0xFF, 2).add(' ').hex_digits(word >> 8, 2);
        }
        line.send();
    }
}

// Each channel as <number>:<a|p|r><max dBm>, for active, passive only and
// radar, for a trace kernel's log.
void log_channels(const iwn::Eeprom& eeprom) {
    Line line;
    line.add("iwn: channels");
    for (u32 i = 0; i < eeprom.channel_count; ++i) {
        const net::wifi::RadioChannel& channel = eeprom.channels[i];
        line.add(' ').dec(channel.number).add(':');
        line.add(channel.radar ? 'r' : channel.active ? 'a' : 'p').sdec(channel.max_dbm);
    }
    line.send();
}

}

bool iwn4965_find(PciAddress& found) {
    PciAddress address{0xFF, 0xFF, 0xFF};
    pci_scan(&match_device, &address);
    if (address.device == 0xFF) {
        return false;
    }
    found = address;
    return true;
}

u32 Iwn4965::read(u32 reg) const {
    return *reinterpret_cast<volatile u32*>(regs_ + reg);
}

void Iwn4965::write(u32 reg, u32 value) {
    *reinterpret_cast<volatile u32*>(regs_ + reg) = value;
}

void Iwn4965::set_bits(u32 reg, u32 bits) {
    write(reg, read(reg) | bits);
}

void Iwn4965::clear_bits(u32 reg, u32 bits) {
    write(reg, read(reg) & ~bits);
}

// iwn_prph_read and iwn_prph_write: the card's internal registers, through
// an address and a data register. The caller holds the NIC lock.
u32 Iwn4965::prph_read(u32 addr) {
    write(iwn::kPrphRaddr, iwn::kPrphDword | addr);
    return read(iwn::kPrphRdata);
}

void Iwn4965::prph_write(u32 addr, u32 value) {
    write(iwn::kPrphWaddr, iwn::kPrphDword | addr);
    write(iwn::kPrphWdata, value);
}

// Brings a card that firmware or an earlier kernel left in a low power
// state back to D0, keeping its BAR, which the move may clear.
void Iwn4965::power_up() {
    const u8 pm = find_capability(address_, kCapPowerManagement);
    if (pm == 0) {
        return;
    }
    const u8 control_offset = static_cast<u8>(pm + kPmControl);
    const u32 control = pci_read32(address_, control_offset);
    if ((control & kPmStateMask) == 0) {
        return;
    }
    const u32 low = pci_read32(address_, static_cast<u8>(iwn::kPciBar0));
    const u32 high = pci_read32(address_, static_cast<u8>(iwn::kPciBar0 + 4));
    pci_write32(address_, control_offset, control & ~kPmStateMask);
    pause_for(kWakeUs);
    pci_write32(address_, static_cast<u8>(iwn::kPciBar0), low);
    pci_write32(address_, static_cast<u8>(iwn::kPciBar0 + 4), high);
    Line().add("iwn: card woken from D").dec(control & kPmStateMask).send();
}

// iwn_hw_prepare: takes the card over from the management engine, which
// some machines let use it.
bool Iwn4965::hw_prepare() {
    const auto ready = [this] { return (read(iwn::kHwIfConfig) & iwn::kHwIfConfigNicReady) != 0; };
    set_bits(iwn::kHwIfConfig, iwn::kHwIfConfigNicReady);
    if (io_wait(ready, kNicReadyUs)) {
        return true;
    }
    if constexpr (kTrace) {
        Line().add("iwn: not ready, HW_IF_CONFIG ").hex(read(iwn::kHwIfConfig)).send();
    }
    set_bits(iwn::kHwIfConfig, iwn::kHwIfConfigPrepare);
    if (!io_wait([this] { return (read(iwn::kHwIfConfig) & iwn::kHwIfConfigPrepareDone) == 0; },
                 kPrepareUs)) {
        return false;
    }
    set_bits(iwn::kHwIfConfig, iwn::kHwIfConfigNicReady);
    return io_wait(ready, kNicReadyUs);
}

bool Iwn4965::clock_wait() {
    set_bits(iwn::kGpCntrl, iwn::kGpCntrlInitDone);
    return io_wait([this] { return (read(iwn::kGpCntrl) & iwn::kGpCntrlMacClockReady) != 0; },
                   kClockUs);
}

bool Iwn4965::nic_lock() {
    set_bits(iwn::kGpCntrl, iwn::kGpCntrlMacAccessReq);
    return io_wait(
        [this] {
            return (read(iwn::kGpCntrl) & (iwn::kGpCntrlMacAccessEna | iwn::kGpCntrlSleep)) ==
                   iwn::kGpCntrlMacAccessEna;
        },
        kNicLockUs);
}

void Iwn4965::nic_unlock() {
    clear_bits(iwn::kGpCntrl, iwn::kGpCntrlMacAccessReq);
}

// iwn_apm_init for the 4965: powers the card up. Returns the step that
// failed, or nullptr.
const char* Iwn4965::apm_init() {
    powered_ = true;
    set_bits(iwn::kGioChicken, iwn::kGioChickenDisL0sTimer);
    set_bits(iwn::kGioChicken, iwn::kGioChickenL1aNoL0sRx);
    set_bits(iwn::kDbgHpetMem, 0xFFFF0000u);
    set_bits(iwn::kHwIfConfig, iwn::kHwIfConfigHapWakeL1a);
    const u32 link =
        pcie_cap_ != 0 ? pci_read32(address_, static_cast<u8>(pcie_cap_ + kPcieLinkControl)) : 0;
    if ((link & kPcieLinkAspmL1) != 0) {
        set_bits(iwn::kGio, iwn::kGioL0sEna);
    } else {
        clear_bits(iwn::kGio, iwn::kGioL0sEna);
    }

    const u64 from = clock_us();
    if (!clock_wait()) {
        return "clock";
    }
    if constexpr (kTrace) {
        Line()
            .add("iwn: clock ready after ")
            .dec(clock_us() - from)
            .add(" us, GP_CNTRL ")
            .hex(read(iwn::kGpCntrl))
            .add(", link control ")
            .hex(link & 0xFFFF)
            .send();
    }
    if (!nic_lock()) {
        return "nic lock";
    }
    prph_write(iwn::kApmgClkEn, iwn::kApmgClkCtrlDmaClkRqt | iwn::kApmgClkCtrlBsmClkRqt);
    delay_us(20);
    prph_write(iwn::kApmgPciStt, prph_read(iwn::kApmgPciStt) | iwn::kApmgPciSttL1aDis);
    nic_unlock();
    return nullptr;
}

void Iwn4965::apm_stop_master() {
    set_bits(iwn::kReset, iwn::kResetStopMaster);
    if (!io_wait([this] { return (read(iwn::kReset) & iwn::kResetMasterDisabled) != 0; },
                 kStopMasterUs)) {
        Line().add("iwn: bus master did not stop, RESET ").hex(read(iwn::kReset)).send();
    }
}

// iwn_apm_stop: stops the card's DMA and resets it, which powers it down.
void Iwn4965::apm_stop() {
    apm_stop_master();
    set_bits(iwn::kReset, iwn::kResetSw);
    delay_us(10);
    clear_bits(iwn::kGpCntrl, iwn::kGpCntrlInitDone);
    powered_ = false;
}

bool Iwn4965::eeprom_lock() {
    for (u32 request = 0; request < kEepromLockRequests; ++request) {
        set_bits(iwn::kHwIfConfig, iwn::kHwIfConfigEepromLocked);
        if (io_wait(
                [this] { return (read(iwn::kHwIfConfig) & iwn::kHwIfConfigEepromLocked) != 0; },
                kEepromLockUs)) {
            eeprom_locked_ = true;
            return true;
        }
    }
    return false;
}

void Iwn4965::eeprom_unlock() {
    clear_bits(iwn::kHwIfConfig, iwn::kHwIfConfigEepromLocked);
    eeprom_locked_ = false;
}

// iwn_read_prom_data over the whole EEPROM. Writing a word's address with
// the command bit clear asks for a read; nothing is ever written to the
// EEPROM itself.
bool Iwn4965::read_eeprom_words() {
    const u64 from = clock_us();
    for (u32 addr = 0; addr < iwn::kEepromWords; ++addr) {
        write(iwn::kEeprom, addr << 2);
        u32 value = 0;
        bool valid = false;
        for (u32 tries = 0; tries < kEepromWordTries; ++tries) {
            value = read(iwn::kEeprom);
            if ((value & iwn::kEepromReadValid) != 0) {
                valid = true;
                break;
            }
            delay_us(kEepromWordDelayUs);
        }
        if (!valid) {
            Line().add("iwn: eeprom word ").hex(addr).add(" not ready, EEPROM ").hex(value).send();
            return false;
        }
        eeprom_words_[addr] = static_cast<u16>(value >> 16);
    }
    if constexpr (kTrace) {
        Line().add("iwn: eeprom read in ").dec(clock_us() - from).add(" us").send();
    }
    return true;
}

void Iwn4965::log_registers() {
    if (regs_ == nullptr) {
        Line()
            .add("iwn: PCI command ")
            .hex(pci_read32(address_, kPciCommandOffset))
            .add(" BAR0 ")
            .hex(pci_read32(address_, static_cast<u8>(iwn::kPciBar0)))
            .add(" BAR1 ")
            .hex(pci_read32(address_, static_cast<u8>(iwn::kPciBar0 + 4)))
            .send();
        return;
    }
    Line()
        .add("iwn: HW_REV ")
        .hex(read(iwn::kHwRev))
        .add(" HW_IF_CONFIG ")
        .hex(read(iwn::kHwIfConfig))
        .add(" GP_CNTRL ")
        .hex(read(iwn::kGpCntrl))
        .add(" RESET ")
        .hex(read(iwn::kReset))
        .add(" EEPROM_GP ")
        .hex(read(iwn::kEepromGp))
        .add(" EEPROM ")
        .hex(read(iwn::kEeprom))
        .add(" GIO ")
        .hex(read(iwn::kGio))
        .send();
}

void Iwn4965::log_attach() {
    Line line;
    line.add("iwn: Intel 4965AGN at ");
    add_location(line, address_)
        .add(" rev ")
        .hex(hw_rev_)
        .add(" sku ")
        .hex(eeprom_.sku_cap)
        .add(" rfcfg ")
        .hex(eeprom_.rfcfg)
        .send();

    char mac[18];
    net::format_mac(eeprom_.mac, mac);
    char domain[5];
    for (u32 i = 0; i < 4; ++i) {
        const char c = eeprom_.domain[i];
        domain[i] = c >= ' ' && c <= '~' ? c : '?';
    }
    domain[4] = '\0';
    Line()
        .add("iwn: mac ")
        .add(mac)
        .add(" domain \"")
        .add(domain)
        .add("\" channels ")
        .dec(eeprom_.channel_count)
        .add(" max power ")
        .dec(eeprom_.maxpwr_2ghz)
        .add('/')
        .dec(eeprom_.maxpwr_5ghz)
        .add(" voltage ")
        .sdec(eeprom_.voltage)
        .send();
}

bool Iwn4965::fail(const char* step) {
    Line().add("iwn: ").add(step).add(" failed").send();
    log_registers();
    if (powered_) {
        apm_stop();
    }
    if (eeprom_locked_) {
        eeprom_unlock();
    }
    pci_set_command(address_, 0, kPciCommandBusMaster);
    attached_ = false;
    state_ = RadioState::Failed;
    return false;
}

bool Iwn4965::attach(PciAddress address, MmioMapper& mmio) {
    address_ = address;
    device_id_ = pci_read16(address, kPciDeviceOffset);
    state_ = RadioState::Failed;
    power_up();
    pci_set_command(address,
                    kPciCommandMemorySpace | kPciCommandBusMaster | kPciCommandInterruptDisable, 0);
    const PciBar bar = pci_decode_bar(pci_read32(address, static_cast<u8>(iwn::kPciBar0)),
                                      pci_read32(address, static_cast<u8>(iwn::kPciBar0 + 4)));
    if constexpr (kTrace) {
        Line line;
        line.add("iwn: ").hex_digits(kVendorIntel, 4).add(':').hex_digits(device_id_, 4);
        line.add(" at ");
        add_location(line, address)
            .add(", BAR0 ")
            .hex(bar.phys)
            .add(", PCI command ")
            .hex(pci_read32(address, kPciCommandOffset))
            .send();
    }
    if (bar.is_io || bar.phys == 0) {
        return fail("registers");
    }
    regs_ = static_cast<volatile u8*>(mmio.map(bar.phys, kRegisterBytes));
    if (regs_ == nullptr) {
        return fail("registers");
    }

    const u32 retry = pci_read32(address, kPciRetryTimeout);
    if ((retry & 0xFF00) != 0) {
        pci_write32(address, kPciRetryTimeout, retry & ~0xFF00u);
    }

    hw_rev_ = read(iwn::kHwRev);
    if (hw_rev_ == 0xFFFFFFFFu) {
        return fail("registers");
    }
    if (((hw_rev_ & iwn::kHwRevTypeMask) >> iwn::kHwRevTypeShift) != iwn::kHwRevType4965) {
        return fail("hardware type");
    }
    pcie_cap_ = find_capability(address, kCapPciExpress);
    // The link control register must lie in the first 256 bytes.
    if (pcie_cap_ > 0xFF - kPcieLinkControl - 3) {
        pcie_cap_ = 0;
    }
    if constexpr (kTrace) {
        Line()
            .add("iwn: HW_REV ")
            .hex(hw_rev_)
            .add(", PCI Express capability at ")
            .hex(pcie_cap_)
            .add(", GP_CNTRL ")
            .hex(read(iwn::kGpCntrl))
            .add(", HW_IF_CONFIG ")
            .hex(read(iwn::kHwIfConfig))
            .send();
    }

    const u64 from = clock_us();
    if (!hw_prepare()) {
        return fail("prepare");
    }
    const u32 gp_cntrl = read(iwn::kGpCntrl);
    switch_on_ = (gp_cntrl & iwn::kGpCntrlRfkill) != 0;
    if constexpr (kTrace) {
        Line()
            .add("iwn: ready after ")
            .dec(clock_us() - from)
            .add(" us, GP_CNTRL ")
            .hex(gp_cntrl)
            .add(", radio switch ")
            .add(switch_on_ ? "on" : "off")
            .send();
    }

    if (const char* step = apm_init(); step != nullptr) {
        return fail(step);
    }
    const u32 signature = read(iwn::kEepromGp);
    if constexpr (kTrace) {
        Line().add("iwn: EEPROM_GP ").hex(signature).send();
    }
    if ((signature & kEepromSignatureMask) == 0) {
        return fail("eeprom signature");
    }
    if (!eeprom_lock()) {
        return fail("eeprom lock");
    }
    if (!read_eeprom_words()) {
        return fail("eeprom read");
    }
    apm_stop();
    eeprom_unlock();

    if constexpr (kTrace) {
        log_eeprom(eeprom_words_);
    }
    if (!iwn::parse_eeprom(eeprom_words_, iwn::kEepromWords, false, eeprom_)) {
        return fail("eeprom contents");
    }
    // Zero, all ones and group addresses are no station's own.
    u32 mac_ones = 0;
    u32 mac_zeros = 0;
    for (const u8 byte : eeprom_.mac) {
        mac_ones += byte == 0xFF ? 1 : 0;
        mac_zeros += byte == 0 ? 1 : 0;
    }
    if (mac_ones == sizeof eeprom_.mac || mac_zeros == sizeof eeprom_.mac ||
        (eeprom_.mac[0] & 1) != 0) {
        log_attach();
        return fail("eeprom address");
    }

    attached_ = true;
    state_ = RadioState::NoFirmware;
    log_attach();
    if constexpr (kTrace) {
        log_channels(eeprom_);
        Line()
            .add("iwn: GP_CNTRL ")
            .hex(read(iwn::kGpCntrl))
            .add(", radio switch ")
            .add(switch_on_ ? "on" : "off")
            .send();
    }
    if (!switch_on_) {
        serial::write("iwn: radio switched off by its switch\n");
    }
    return true;
}

void Iwn4965::take_firmware(PhysAllocator& pages, u64 phys, u32 bytes) {
    iwn::FwImage image{};
    const iwn::FwError error = iwn::parse_firmware(pages.to_ptr(phys), bytes, image);
    if (error != iwn::FwError::None || !attached_) {
        if (error != iwn::FwError::None) {
            Line().add("iwn: firmware file not valid: ").add(iwn::fw_error_text(error)).send();
        }
        pages.free_pages(phys, (static_cast<u64>(bytes) + kPageBytes - 1) / kPageBytes);
        return;
    }
    firmware_phys_ = phys;
    firmware_bytes_ = bytes;
    firmware_ = image;
    char version[24];
    iwn::format_fw_version(image.version, version);
    Line()
        .add("iwn: firmware ")
        .add(version)
        .add(" api ")
        .dec(image.api)
        .add(' ')
        .dec(bytes)
        .add(" bytes")
        .send();
    state_ = switch_on_ ? RadioState::Starting : RadioState::SwitchedOff;
}

net::wifi::Radio Iwn4965::radio() {
    net::wifi::Radio out{};
    out.ctx = this;
    out.name = "Intel 4965AGN";
    if (attached_) {
        for (u32 i = 0; i < net::kMacBytes; ++i) {
            out.mac[i] = eeprom_.mac[i];
        }
        const u32 count = eeprom_.channel_count < net::wifi::kMaxChannels
                              ? eeprom_.channel_count
                              : net::wifi::kMaxChannels;
        for (u32 i = 0; i < count; ++i) {
            out.channels[i] = eeprom_.channels[i];
        }
        out.channel_count = count;
    }
    out.service = &Iwn4965::service_entry;
    out.busy = &Iwn4965::busy_entry;
    out.scan = &Iwn4965::scan_entry;
    out.join = &Iwn4965::join_entry;
    out.associate = &Iwn4965::associate_entry;
    out.leave = &Iwn4965::leave_entry;
    out.send = &Iwn4965::send_entry;
    out.receive = &Iwn4965::receive_entry;
    out.missed_beacons = &Iwn4965::missed_beacons_entry;
    return out;
}

// Attach leaves the card reset, with nothing running on it, so only bus
// mastering is left to turn off.
bool Iwn4965::quiesce() {
    if (regs_ == nullptr) {
        return true;
    }
    pci_set_command(address_, 0, kPciCommandBusMaster);
    return true;
}

// The card is not started yet: the radio stays as attach and the firmware
// left it, and asks nothing of it.
net::wifi::RadioState Iwn4965::service_entry(void* ctx) {
    return static_cast<Iwn4965*>(ctx)->state_;
}

bool Iwn4965::busy_entry(void*) {
    return false;
}

bool Iwn4965::scan_entry(void*, const net::wifi::Ssid*) {
    return false;
}

bool Iwn4965::join_entry(void*, const net::wifi::JoinParams&) {
    return false;
}

bool Iwn4965::associate_entry(void*, const net::wifi::JoinParams&) {
    return false;
}

bool Iwn4965::leave_entry(void*) {
    return false;
}

bool Iwn4965::send_entry(void*, const u8*, u32) {
    return false;
}

u32 Iwn4965::receive_entry(void*, u8*, u32, net::wifi::RxInfo&) {
    return 0;
}

u32 Iwn4965::missed_beacons_entry(void*) {
    return 0;
}

}
