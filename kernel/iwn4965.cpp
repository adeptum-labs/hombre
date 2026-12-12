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

// Attach follows iwn_attach, iwn_hw_prepare, iwn_apm_init, iwn_read_eeprom
// and iwn_apm_stop. Where upstream spins on a register at boot, attach
// waits with io_wait; only the EEPROM's word reads spin, 5 us at a time, as
// iwn_read_prom_data does.
//
// Starting the card follows iwn_init, iwn_hw_init, iwn4965_load_firmware
// and iwn4965_post_alive as steps of the network tick, which runs with
// interrupts off and never waits: a step does its register work and the
// next tick looks at what it waits for. The only spins are DELAYs of at
// most 50 us, 5 looks 10 us apart, where upstream looks for a register
// bit; a bit that takes longer is looked at again next tick. The tick logs
// through the monitor's queue, never to the port itself.

#include "iwn4965.hpp"

#include <cstring>

#include "../common/format.hpp"
#include "../common/net/iwn4965_calib.hpp"
#include "../common/net/net_types.hpp"
#include "../common/serial.hpp"
#include "clock.hpp"
#include "io_wait.hpp"
#include "monitor.hpp"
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
constexpr u64 kBelow4GiB = u64{1} << 32;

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
// PCI_PCIE_LCSR, PCI_PCIE_LCSR_ASPM_L0S and PCI_PCIE_LCSR_ASPM_L1.
constexpr u8 kPcieLinkControl = 0x10;
constexpr u32 kPcieLinkAspmL0s = 1u << 0;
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
// The EEPROM's signature: IWN_EEPROM_GP's low 3 bits are 0 without one.
constexpr u32 kEepromSignatureMask = 0x7;
constexpr u32 kEepromDumpBytesPerLine = 32;

// The DELAY of the tick's spins, and how many looks each makes: 50 us.
constexpr u64 kSpinStepUs = 10;
constexpr u32 kQuickTries = 5;
// iwn_nic_lock, iwn_hw_stop's TX and RX idle waits and
// iwn_apm_stop_master, at upstream lengths, for quiesce and attach.
constexpr u32 kLockTries = 1000;
constexpr u32 kTxIdleTries = 200;
constexpr u32 kRxIdleTries = 1000;
constexpr u32 kMasterTries = 100;
// iwn4965_load_bootcode: 1000 x 10 us for the boot code's copy.
constexpr u64 kBootLoadUs = 10000;

// How long a step may take before the card is stopped and started again.
// A step that only needs the NIC lock has twice upstream's wait for it.
constexpr u64 kSecondUs = 1000000;
constexpr u64 kLockStepUs = 2 * kNicLockUs;
constexpr u64 kAliveUs = kSecondUs;
constexpr u64 kRestartUs = 5 * kSecondUs;
constexpr u32 kMostTries = 3;
// A card that stays up this long has its tries counted afresh.
constexpr u64 kSettledUs = 60 * kSecondUs;
constexpr u64 kSwitchPollUs = kSecondUs;
constexpr u64 kReportUs = 60 * kSecondUs;
// The receive buffers handled in one tick.
constexpr u32 kEventsPerPoll = 32;
// The most register and notification lines a trace kernel logs for one
// bring-up, so that a card that misbehaves does not flood the log.
constexpr u32 kMostNotes = 24;
// The commands posted to the card, as iwn_cmd does: queue 4, an answer
// within a second. A command larger than a slot goes from the large buffer,
// at most MCLBYTES with its header.
constexpr u32 kCommandQueue = 4;
constexpr u64 kCommandUs = kSecondUs;
constexpr u32 kCommandHeaderBytes = 4;
constexpr u32 kLargeCommandBytes = 2048 - kCommandHeaderBytes;
// iwn_calib_timeout: every 500 ms; statistics are asked for when none came
// for 120 of those.
constexpr u64 kCalibUs = 500000;
constexpr u32 kCalibStatsTicks = 120;
// A scan of the 2.4 GHz channels takes under 2 s; one that has not ended
// after this is aborted.
constexpr u64 kScanMostUs = 10 * kSecondUs;
// The scans a trace kernel logs in full; after them, every 16th is
// summed up.
constexpr u32 kScansLogged = 4;
constexpr u32 kScanSummaryEvery = 16;
// IWN_LAST_RX_VALID and IWN_LAST_RX_AMPDU.
constexpr u8 kLastRxValid = 1u << 0;
constexpr u8 kLastRxAmpdu = 1u << 1;
// The shortest frame kept, a struct ieee80211_frame.
constexpr u32 kShortestFrame = 24;
// IWN_TX_RING_HIMARK: send refuses frames beyond it.
constexpr u32 kTxHighMark = 224;
// iwn_watchdog: frames the card has not reported on for 5 s mean it hangs.
constexpr u64 kTxStuckUs = 5 * kSecondUs;
// iwn_auth waits three beacon intervals after RXON so that the firmware
// hears the access point before the first frame goes; the wait ends at
// the first beacon or probe response from it, and after a second at most.
constexpr u64 kTuUs = 1024;
constexpr u64 kSettleBeacons = 3;
constexpr u64 kSettleMostUs = kSecondUs;
// The frames the card has when an association ends go out for this long
// before the RXON that ends it.
constexpr u64 kDrainUs = 300000;
// The commands of joining, associating and leaving, so that each finds
// room for all of its commands before it posts the first.
constexpr u32 kJoinCommands = 4;
constexpr u32 kAssociateCommands = 8;
constexpr u32 kLeaveCommands = 4;
// The failed frames each association logs, and the management and EAPOL
// frames a trace kernel logs; the rest are counted.
constexpr u32 kFailuresLogged = 8;
constexpr u32 kFramesLogged = 24;
// IWN_ID_BSS's retry table starts at the BSS's highest rate.
constexpr u32 kHighestRate = 0xFFFFFFFFu;
constexpr u8 kFcTypeMask = 0x0C;
constexpr u8 kFcTypeData = 0x08;
constexpr u8 kFcBeacon = 0x80;
constexpr u32 kA2Offset = 10;
constexpr u8 kTxQueueMask = 0x0F;

// iwn_hw_stop's results, as a mask: a DMA channel that did not go idle
// sets its own bit.
constexpr u32 kStopRxBusy = 1u << 8;
constexpr u32 kStopMasterBusy = 1u << 9;
constexpr u32 kStopNoLock = 1u << 10;

// The interrupt causes the tick acknowledges without a word: receive and
// transmit progress, which the RX status page shows anyway.
constexpr u32 kIntRoutine = iwn::kIntFhRx | iwn::kIntSwRx | iwn::kIntFhTx |
                            iwn::kIntRxPeriodic | iwn::kIntSched;

// The block of memory the card uses, in pages, each part page aligned:
// that covers the 16-byte, 256-byte, 1 KiB and 4 KiB alignments upstream
// asks for.
constexpr u64 pages_for(u64 bytes) {
    return (bytes + kPageBytes - 1) / kPageBytes;
}
constexpr u32 kTxPayloadBytes = 2304;
// The largest frame kept for the station, as large as it takes one.
constexpr u32 kFrameSlotBytes = 2400;
constexpr u64 kRxStatusOffset = 2048;
constexpr u64 kFwPages = pages_for(iwn::k4965Fwsz);
constexpr u64 kSchedPages = pages_for(iwn::k4965Schedsz);
constexpr u64 kKwPages = 1;
constexpr u64 kRxRingPages = 1;
constexpr u64 kRxBufferPages = pages_for(u64{iwn::kRxRingCount} * iwn::kRbufSize);
constexpr u64 kLargeCmdPages = 1;
constexpr u64 kTxDescPages = pages_for(u64{iwn::kTxRingCount} * sizeof(iwn::TxDesc));
constexpr u64 kTxCmdPages = pages_for(u64{iwn::kTxRingCount} * sizeof(iwn::TxCmd));
constexpr u64 kTxRingPages = kTxDescPages + kTxCmdPages;
constexpr u64 kTxPayloadPages = pages_for(u64{iwn::kTxRingCount} * kTxPayloadBytes);
constexpr u32 kFrameCount = 32;
constexpr u64 kFramePages = pages_for(u64{kFrameCount} * kFrameSlotBytes);
constexpr u64 kDmaPages = kFwPages + kSchedPages + kKwPages + kRxRingPages + kRxBufferPages +
                          kLargeCmdPages + iwn::k4965Ntxqueues * kTxRingPages +
                          kTxPayloadPages + kFramePages;
static_assert(iwn::kRxRingCount * sizeof(u32) <= kRxStatusOffset);
static_assert(kRxStatusOffset + sizeof(iwn::RxStatus) <= kPageBytes);
static_assert(iwn::kRbufSize == kPageBytes);

// One log line, built in place and written with its newline; what does not
// fit is cut off. send() writes it to the port, for normal context; queue()
// hands it to the monitor, which writes it between lines from the timer
// interrupt, for the tick.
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

    void queue() {
        buffer_[length_] = '\0';
        monitor_log(buffer_);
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

// Looks at done() up to tries + 1 times with a DELAY of kSpinStepUs between.
template <typename Done>
bool spin_until(Done done, u32 tries) {
    for (u32 i = 0; i < tries; ++i) {
        if (done()) {
            return true;
        }
        delay_us(kSpinStepUs);
    }
    return done();
}

// Ring and buffer writes reach memory before the register write that tells
// the card about them.
void dma_barrier() {
    asm volatile("mfence" : : : "memory");
}

u32 load_le32(const u8* at) {
    u32 value;
    std::memcpy(&value, at, sizeof value);
    return value;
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

// iwn_mem_read and iwn_mem_write: the firmware's SRAM, the same way.
u32 Iwn4965::mem_read(u32 addr) {
    write(iwn::kMemRaddr, addr);
    return read(iwn::kMemRdata);
}

void Iwn4965::mem_write(u32 addr, u32 value) {
    write(iwn::kMemWaddr, addr);
    write(iwn::kMemWdata, value);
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

bool Iwn4965::nic_lock_spin(u32 tries) {
    set_bits(iwn::kGpCntrl, iwn::kGpCntrlMacAccessReq);
    return spin_until(
        [this] {
            return (read(iwn::kGpCntrl) & (iwn::kGpCntrlMacAccessEna | iwn::kGpCntrlSleep)) ==
                   iwn::kGpCntrlMacAccessEna;
        },
        tries);
}

void Iwn4965::nic_unlock() {
    clear_bits(iwn::kGpCntrl, iwn::kGpCntrlMacAccessReq);
    nic_locked_ = false;
}

// iwn_apm_init for the 4965 at attach: powers the card up. Returns the
// step that failed, or nullptr. Keeps the PCIe link control register for
// the tick, which reads no configuration space.
const char* Iwn4965::apm_init() {
    powered_ = true;
    set_bits(iwn::kGioChicken, iwn::kGioChickenDisL0sTimer);
    set_bits(iwn::kGioChicken, iwn::kGioChickenL1aNoL0sRx);
    set_bits(iwn::kDbgHpetMem, 0xFFFF0000u);
    set_bits(iwn::kHwIfConfig, iwn::kHwIfConfigHapWakeL1a);
    link_control_ =
        pcie_cap_ != 0 ? pci_read32(address_, static_cast<u8>(pcie_cap_ + kPcieLinkControl)) : 0;
    if ((link_control_ & kPcieLinkAspmL1) != 0) {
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
            .hex(link_control_ & 0xFFFF)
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

bool Iwn4965::apm_stop_master(u32 tries) {
    set_bits(iwn::kReset, iwn::kResetStopMaster);
    return spin_until([this] { return (read(iwn::kReset) & iwn::kResetMasterDisabled) != 0; },
                      tries);
}

// iwn_apm_stop: stops the card's DMA and resets it, which powers it down.
// False when the bus master did not report itself stopped first.
bool Iwn4965::apm_stop(u32 tries) {
    const bool stopped = apm_stop_master(tries);
    set_bits(iwn::kReset, iwn::kResetSw);
    delay_us(10);
    clear_bits(iwn::kGpCntrl, iwn::kGpCntrlInitDone);
    powered_ = false;
    return stopped;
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
    if (powered_ && !apm_stop(kMasterTries)) {
        Line().add("iwn: bus master did not stop, RESET ").hex(read(iwn::kReset)).send();
    }
    if (eeprom_locked_) {
        eeprom_unlock();
    }
    pci_set_command(address_, 0, kPciCommandBusMaster);
    attached_ = false;
    state_ = RadioState::Failed;
    step_ = Step::Failed;
    return false;
}

// Bus mastering stays off until the card has been reset at the end, so
// that a card an earlier kernel left running cannot write to memory now.
bool Iwn4965::attach(PciAddress address, MmioMapper& mmio) {
    address_ = address;
    device_id_ = pci_read16(address, kPciDeviceOffset);
    state_ = RadioState::Failed;
    step_ = Step::Failed;
    power_up();
    pci_set_command(address, kPciCommandMemorySpace | kPciCommandInterruptDisable,
                    kPciCommandBusMaster);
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
    if (!apm_stop(kMasterTries)) {
        Line().add("iwn: bus master did not stop, RESET ").hex(read(iwn::kReset)).send();
    }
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

    pci_set_command(address_, kPciCommandBusMaster, 0);
    attached_ = true;
    state_ = RadioState::NoFirmware;
    step_ = Step::Idle;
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

// One block below 4 GiB for everything the card reads and writes, zeroed,
// with the RX ring pointing at its buffers once and for all.
bool Iwn4965::alloc_dma(PhysAllocator& pages) {
    const u64 phys = pages.alloc_pages(kDmaPages);
    if (phys == 0) {
        return false;
    }
    if (phys + kDmaPages * kPageBytes > kBelow4GiB) {
        pages.free_pages(phys, kDmaPages);
        return false;
    }
    dma_phys_ = phys;
    u64 at = phys;
    const auto take = [&](u64 count) {
        const u64 part = at;
        at += count * kPageBytes;
        return part;
    };
    fw_dma_phys_ = take(kFwPages);
    fw_dma_ = pages.to_ptr(fw_dma_phys_);
    sched_phys_ = take(kSchedPages);
    sched_ = reinterpret_cast<u16*>(pages.to_ptr(sched_phys_));
    kw_phys_ = take(kKwPages);
    rx_desc_phys_ = take(kRxRingPages);
    rx_desc_ = reinterpret_cast<u32*>(pages.to_ptr(rx_desc_phys_));
    rx_status_phys_ = rx_desc_phys_ + kRxStatusOffset;
    rx_status_ =
        reinterpret_cast<volatile iwn::RxStatus*>(pages.to_ptr(rx_desc_phys_) + kRxStatusOffset);
    const u64 rx_buffers_phys = take(kRxBufferPages);
    rx_buffers_ = pages.to_ptr(rx_buffers_phys);
    large_cmd_phys_ = take(kLargeCmdPages);
    large_cmd_ = pages.to_ptr(large_cmd_phys_);
    for (TxRing& ring : tx_) {
        ring.desc_phys = take(kTxDescPages);
        ring.desc = reinterpret_cast<iwn::TxDesc*>(pages.to_ptr(ring.desc_phys));
        ring.cmd_phys = take(kTxCmdPages);
        ring.cmd = reinterpret_cast<iwn::TxCmd*>(pages.to_ptr(ring.cmd_phys));
        ring.cur = 0;
    }
    tx_payload_phys_ = take(kTxPayloadPages);
    tx_payload_ = pages.to_ptr(tx_payload_phys_);
    frames_ = pages.to_ptr(take(kFramePages));

    // The physical address of each RX buffer, 256-byte aligned, >> 8.
    for (u32 i = 0; i < iwn::kRxRingCount; ++i) {
        rx_desc_[i] = static_cast<u32>((rx_buffers_phys + u64{i} * iwn::kRbufSize) >> 8);
    }
    if constexpr (kTrace) {
        Line()
            .add("iwn: card memory ")
            .hex(phys)
            .add(" to ")
            .hex(at)
            .add(", rx ring ")
            .hex(rx_desc_phys_)
            .add(", scheduler ")
            .hex(sched_phys_)
            .send();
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
    if (!alloc_dma(pages)) {
        serial::write("iwn: no memory below 4 GiB for the card\n");
        pages.free_pages(phys, (static_cast<u64>(bytes) + kPageBytes - 1) / kPageBytes);
        state_ = RadioState::Failed;
        step_ = Step::Failed;
        return;
    }
    firmware_phys_ = phys;
    firmware_file_ = pages.to_ptr(phys);
    firmware_bytes_ = bytes;
    firmware_ = image;
    state_ = switch_on_ ? RadioState::Starting : RadioState::SwitchedOff;
    step_ = switch_on_ ? Step::Idle : Step::SwitchedOff;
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

// iwn_hw_stop. Interrupts go masked and acknowledged, the scheduler and
// every DMA channel stop, the rings empty, and the card is reset. Patient,
// it waits as long as upstream; from the tick each wait is one 50 us spin,
// as the reset at the end stops what is left. Returns a mask of what did
// not stop in time: a TX channel's own bit, kStopRxBusy, kStopMasterBusy
// and kStopNoLock.
u32 Iwn4965::hw_stop(bool patient) {
    const u32 lock_tries = patient ? kLockTries : kQuickTries;
    const u32 tx_tries = patient ? kTxIdleTries : kQuickTries;
    const u32 rx_tries = patient ? kRxIdleTries : kQuickTries;
    const u32 master_tries = patient ? kMasterTries : kQuickTries;
    u32 problems = 0;

    write(iwn::kReset, iwn::kResetNevo);
    write(iwn::kIntMask, 0);
    write(iwn::kInt, 0xFFFFFFFFu);
    write(iwn::kFhInt, 0xFFFFFFFFu);
    nic_unlock();
    prph_write(iwn::k4965SchedTxfact, 0);

    if (nic_lock_spin(lock_tries)) {
        for (u32 chnl = 0; chnl < iwn::k4965Ndmachnls; ++chnl) {
            write(iwn::fh_tx_config(chnl), 0);
            if (!spin_until(
                    [this, chnl] {
                        return (read(iwn::kFhTxStatus) & iwn::fh_tx_status_idle(chnl)) != 0;
                    },
                    tx_tries)) {
                problems |= 1u << chnl;
            }
        }
        nic_unlock();
    } else {
        problems |= kStopNoLock;
    }

    // iwn_reset_rx_ring.
    if (nic_lock_spin(lock_tries)) {
        write(iwn::kFhRxConfig, 0);
        if (!spin_until(
                [this] { return (read(iwn::kFhRxStatus) & iwn::kFhRxStatusIdle) != 0; },
                rx_tries)) {
            problems |= kStopRxBusy;
        }
        nic_unlock();
    } else {
        problems |= kStopNoLock;
    }
    rx_cur_ = 0;
    rings_up_ = false;

    // iwn_reset_tx_ring for every queue.
    if (dma_phys_ != 0) {
        for (TxRing& ring : tx_) {
            std::memset(ring.desc, 0, kTxDescPages * kPageBytes);
            ring.cur = 0;
        }
    }

    if (nic_lock_spin(lock_tries)) {
        prph_write(iwn::kApmgClkDis, iwn::kApmgClkCtrlDmaClkRqt);
        nic_unlock();
    }
    delay_us(5);
    if (!apm_stop(master_tries)) {
        problems |= kStopMasterBusy;
    }
    return problems;
}

// Bus mastering goes off whatever the card says, so that nothing it does
// later reaches memory.
bool Iwn4965::quiesce() {
    if (regs_ == nullptr) {
        return true;
    }
    bool stopped = true;
    if (powered_ || rings_up_) {
        const u32 problems = hw_stop(true);
        if (problems != 0) {
            Line().add("iwn: DMA still busy after stopping, ").hex(problems).send();
            stopped = false;
        }
    }
    pci_set_command(address_, 0, kPciCommandBusMaster);
    step_ = Step::Failed;
    state_ = RadioState::Failed;
    return stopped;
}

namespace {

const char* step_name(u32 step) {
    static constexpr const char* kNames[] = {
        "Idle",      "SwitchedOff",   "Prepare",     "ApmClock",  "ApmRest",   "NicConfig",
        "Rings",     "LoadInit",      "WaitInitAlive", "LoadRuntime", "WaitAlive", "PostAlive",
        "Configure", "Ready",         "Restart",     "Failed"};
    return step < sizeof kNames / sizeof kNames[0] ? kNames[step] : "?";
}

const char* link_name(u32 link) {
    static constexpr const char* kNames[] = {"Idle",        "Tuning",     "Settling",
                                             "Tuned",       "Associating", "Associated",
                                             "Draining",    "Leaving"};
    return link < sizeof kNames / sizeof kNames[0] ? kNames[link] : "?";
}

Line& add_mac(Line& line, const u8 (&mac)[net::kMacBytes]) {
    char text[18];
    net::format_mac(mac, text);
    return line.add(text);
}

}

void Iwn4965::enter(Step next, u64 now) {
    if constexpr (kTrace) {
        Line()
            .add("iwn: ")
            .add(step_name(static_cast<u32>(next)))
            .add(" after ")
            .add(step_name(static_cast<u32>(step_)))
            .add(", ")
            .dec(step_ticks_)
            .add(" ticks ")
            .dec(now - step_since_us_)
            .add(" us")
            .queue();
    }
    step_ = next;
    step_since_us_ = now;
    step_ticks_ = 0;
    phase_ = 0;
}

bool Iwn4965::timed_out(u64 now, u64 limit) const {
    return now - step_since_us_ >= limit;
}

void Iwn4965::reset_software() {
    nic_locked_ = false;
    rings_up_ = false;
    init_alive_ = false;
    runtime_alive_ = false;
    alive_failed_ = false;
    radio_disabled_ = false;
    rx_broken_ = false;
    rx_cur_ = 0;
    errptr_ = 0;
    notes_logged_ = 0;
    interrupts_logged_ = 0;
    std::memset(types_seen_, 0, sizeof types_seen_);
    script_.clear();
    cmd_outstanding_ = false;
    replies_logged_ = 0;
    calib_cnt_ = 0;
    scan_active_ = false;
    last_rx_valid_ = 0;
    frame_head_ = 0;
    frame_count_ = 0;
    missed_beacons_ = 0;
    first_frame_logged_ = false;
    link_ = Link::Idle;
    beacon_seen_ = false;
    tsf_known_ = false;
    for (TxSlot& slot : tx_slots_) {
        slot.used = false;
        slot.logged = false;
    }
    tx_queued_ = 0;
    tx_held_ = 0;
    tx_kicked_ = 0;
}

void Iwn4965::begin_bringup(u64 now) {
    reset_software();
    state_ = RadioState::Starting;
    enter(Step::Prepare, now);
}

// The registers that say most about a card that stopped answering, from the
// tick.
void Iwn4965::log_registers_from_tick() {
    Line()
        .add("iwn: GP_CNTRL ")
        .hex(read(iwn::kGpCntrl))
        .add(" HW_IF_CONFIG ")
        .hex(read(iwn::kHwIfConfig))
        .add(" RESET ")
        .hex(read(iwn::kReset))
        .add(" INT ")
        .hex(read(iwn::kInt))
        .add(" FH_INT ")
        .hex(read(iwn::kFhInt))
        .add(" FH_RX_STATUS ")
        .hex(read(iwn::kFhRxStatus))
        .add(" FH_TX_STATUS ")
        .hex(read(iwn::kFhTxStatus))
        .queue();
    if (rings_up_) {
        Line()
            .add("iwn: rx closed ")
            .dec(rx_status_->closed_count)
            .add(" at ")
            .dec(rx_cur_)
            .add(", step ")
            .add(step_name(static_cast<u32>(step_)))
            .add(" phase ")
            .dec(phase_)
            .queue();
    }
}

// The card stops, and starts again in kRestartUs, or stays Failed after
// kMostTries. Callers log what went wrong first.
void Iwn4965::fail_card(u64 now) {
    log_registers_from_tick();
    if (link_ != Link::Idle) {
        log_link_summary();
    }
    if (nic_locked_) {
        nic_unlock();
    }
    const u32 problems = hw_stop(false);
    if (problems != 0) {
        Line().add("iwn: DMA still busy after stopping, ").hex(problems).queue();
    }
    if (tries_ >= kMostTries) {
        Line().add("iwn: card stopped after ").dec(tries_).add(" tries").queue();
        enter(Step::Failed, now);
        state_ = RadioState::Failed;
        return;
    }
    restart_at_us_ = now + kRestartUs;
    enter(Step::Restart, now);
    state_ = RadioState::Failed;
}

void Iwn4965::time_out(u64 now) {
    Line()
        .add("iwn: ")
        .add(step_name(static_cast<u32>(step_)))
        .add(" timed out after ")
        .dec((now - step_since_us_) / 1000)
        .add(" ms")
        .queue();
    fail_card(now);
}

// A step that could not have the NIC lock tries again next tick, until its
// time is up.
void Iwn4965::lock_or_time_out(u64 now) {
    if (timed_out(now, kLockStepUs)) {
        Line().add("iwn: no NIC lock").queue();
        time_out(now);
    }
}

// The switch turned off with the card running: upstream's STATE_CHANGED
// stop. The card is checked again once a second.
void Iwn4965::switch_off(u64 now) {
    Line().add("iwn: radio switched off by its switch").queue();
    if (link_ != Link::Idle) {
        log_link_summary();
    }
    switch_on_ = false;
    if (step_ != Step::Prepare) {
        if (nic_locked_) {
            nic_unlock();
        }
        const u32 problems = hw_stop(false);
        if (problems != 0) {
            Line().add("iwn: DMA still busy after stopping, ").hex(problems).queue();
        }
    }
    next_switch_poll_us_ = now + kSwitchPollUs;
    enter(Step::SwitchedOff, now);
    state_ = RadioState::SwitchedOff;
}

// Switched off, GP_CNTRL still shows the switch, so it is read once a
// second; the card starts once it turns on.
void Iwn4965::poll_switch(u64 now) {
    if (now < next_switch_poll_us_) {
        return;
    }
    next_switch_poll_us_ = now + kSwitchPollUs;
    if ((read(iwn::kGpCntrl) & iwn::kGpCntrlRfkill) == 0) {
        return;
    }
    Line().add("iwn: radio switch on").queue();
    switch_on_ = true;
    tries_ = 1;
    begin_bringup(now);
}

// iwn_hw_prepare and the start of iwn_init. NIC_READY gets one 50 us spin;
// a card the management engine holds gets PREPARE and is looked at each
// tick for up to 150 ms.
void Iwn4965::step_prepare(u64 now) {
    const auto ready = [this] { return (read(iwn::kHwIfConfig) & iwn::kHwIfConfigNicReady) != 0; };
    if (phase_ == 0) {
        set_bits(iwn::kHwIfConfig, iwn::kHwIfConfigNicReady);
        if (spin_until(ready, kQuickTries)) {
            prepared(now);
            return;
        }
        if constexpr (kTrace) {
            Line().add("iwn: not ready, HW_IF_CONFIG ").hex(read(iwn::kHwIfConfig)).queue();
        }
        set_bits(iwn::kHwIfConfig, iwn::kHwIfConfigPrepare);
        phase_ = 1;
        return;
    }
    if ((read(iwn::kHwIfConfig) & iwn::kHwIfConfigPrepareDone) == 0) {
        set_bits(iwn::kHwIfConfig, iwn::kHwIfConfigNicReady);
        if (spin_until(ready, kQuickTries)) {
            prepared(now);
            return;
        }
        time_out(now);
        return;
    }
    if (timed_out(now, kPrepareUs)) {
        time_out(now);
    }
}

// iwn_init after iwn_hw_prepare: the switch, then iwn_hw_init's start.
void Iwn4965::prepared(u64 now) {
    if ((read(iwn::kGpCntrl) & iwn::kGpCntrlRfkill) == 0) {
        switch_off(now);
        return;
    }
    switch_on_ = true;
    write(iwn::kInt, 0xFFFFFFFFu);
    enter(Step::ApmClock, now);

    // iwn_apm_init up to iwn_clock_wait.
    powered_ = true;
    set_bits(iwn::kGioChicken, iwn::kGioChickenDisL0sTimer);
    set_bits(iwn::kGioChicken, iwn::kGioChickenL1aNoL0sRx);
    set_bits(iwn::kDbgHpetMem, 0xFFFF0000u);
    set_bits(iwn::kHwIfConfig, iwn::kHwIfConfigHapWakeL1a);
    if ((link_control_ & kPcieLinkAspmL1) != 0) {
        set_bits(iwn::kGio, iwn::kGioL0sEna);
    } else {
        clear_bits(iwn::kGio, iwn::kGioL0sEna);
    }
    set_bits(iwn::kGpCntrl, iwn::kGpCntrlInitDone);
}

void Iwn4965::step_clock(u64 now) {
    if ((read(iwn::kGpCntrl) & iwn::kGpCntrlMacClockReady) != 0) {
        enter(Step::ApmRest, now);
        return;
    }
    if (timed_out(now, kClockUs)) {
        time_out(now);
    }
}

// The rest of iwn_apm_init: DMA and the bootstrap state machine clocked,
// L1-Active off.
void Iwn4965::step_apm_rest(u64 now) {
    if (!nic_lock_spin(kQuickTries)) {
        lock_or_time_out(now);
        return;
    }
    prph_write(iwn::kApmgClkEn, iwn::kApmgClkCtrlDmaClkRqt | iwn::kApmgClkCtrlBsmClkRqt);
    delay_us(20);
    prph_write(iwn::kApmgPciStt, prph_read(iwn::kApmgPciStt) | iwn::kApmgPciSttL1aDis);
    nic_unlock();
    enter(Step::NicConfig, now);
}

// iwn_hw_init's power source, then iwn4965_nic_config.
void Iwn4965::step_nic_config(u64 now) {
    if (!nic_lock_spin(kQuickTries)) {
        lock_or_time_out(now);
        return;
    }
    prph_write(iwn::kApmgPs, prph_read(iwn::kApmgPs) & ~iwn::kApmgPsPwrSrcMask);
    nic_unlock();

    // IWN_RFCFG_TYPE, IWN_RFCFG_STEP and IWN_RFCFG_DASH, or'ed in as the
    // vendor driver does, which upstream doubts but keeps.
    const u32 rfcfg = eeprom_.rfcfg;
    const u32 type = rfcfg & 0x3;
    if (type == 1) {
        set_bits(iwn::kHwIfConfig, type | ((rfcfg >> 2) & 0x3) | ((rfcfg >> 4) & 0x3));
    }
    set_bits(iwn::kHwIfConfig, iwn::kHwIfConfigRadioSi | iwn::kHwIfConfigMacSi);
    enter(Step::Rings, now);
}

// iwn_hw_init from the RX ring on. The RX status page is zeroed first, so
// that a count left from before the card stopped is not taken for new.
// INT_MASK stays 0: nothing here waits for an interrupt.
void Iwn4965::step_rings(u64 now) {
    if (phase_ == 0) {
        if (!nic_lock_spin(kQuickTries)) {
            lock_or_time_out(now);
            return;
        }
        std::memset(const_cast<iwn::RxStatus*>(rx_status_), 0, sizeof(iwn::RxStatus));
        rx_cur_ = 0;
        dma_barrier();
        write(iwn::kFhRxConfig, 0);
        write(iwn::kFhRxWptr, 0);
        write(iwn::kFhRxBase, static_cast<u32>(rx_desc_phys_ >> 8));
        write(iwn::kFhStatusWptr, static_cast<u32>(rx_status_phys_ >> 4));
        write(iwn::kFhRxConfig, iwn::kFhRxConfigEna | iwn::kFhRxConfigIgnRxfEmpty |
                                    iwn::kFhRxConfigIrqDstHost | iwn::kFhRxConfigSingleFrame |
                                    iwn::fh_rx_config_rb_timeout(0x11) |
                                    iwn::fh_rx_config_nrbd(iwn::kRxRingCountLog));
        nic_unlock();
        write(iwn::kFhRxWptr, (iwn::kRxRingCount - 1) & ~7u);
        rings_up_ = true;
        phase_ = 1;
    }

    if (!nic_lock_spin(kQuickTries)) {
        lock_or_time_out(now);
        return;
    }
    std::memset(sched_, 0, kSchedPages * kPageBytes);
    for (TxRing& ring : tx_) {
        std::memset(ring.desc, 0, kTxDescPages * kPageBytes);
        ring.cur = 0;
    }
    dma_barrier();
    prph_write(iwn::k4965SchedTxfact, 0);
    write(iwn::kFhKwAddr, static_cast<u32>(kw_phys_ >> 4));
    for (u32 qid = 0; qid < iwn::k4965Ntxqueues; ++qid) {
        write(iwn::fh_cbcc_queue(qid), static_cast<u32>(tx_[qid].desc_phys >> 8));
    }
    nic_unlock();

    for (u32 chnl = 0; chnl < iwn::k4965Ndmachnls; ++chnl) {
        write(iwn::fh_tx_config(chnl), iwn::kFhTxConfigDmaEna | iwn::kFhTxConfigDmaCreditEna);
    }
    write(iwn::kUcodeGp1Clr, iwn::kUcodeGp1Rfkill);
    write(iwn::kUcodeGp1Clr, iwn::kUcodeGp1CmdBlocked);
    write(iwn::kInt, 0xFFFFFFFFu);
    write(iwn::kIntCoalescing, 512 / 8);
    write(iwn::kIntMask, 0);
    write(iwn::kUcodeGp1Clr, iwn::kUcodeGp1Rfkill);
    write(iwn::kUcodeGp1Clr, iwn::kUcodeGp1Rfkill);
    enter(Step::LoadInit, now);
}

// iwn4965_load_firmware's first half and iwn4965_load_bootcode. The init
// sections go where the BSM fetches them, the boot code into BSM SRAM, and
// the BSM copies it in; the NIC lock is held over the ticks that copy
// takes. Then RESET 0 starts the init firmware.
void Iwn4965::step_load_init(u64 now) {
    const iwn::FwImage& fw = firmware_;
    if (phase_ == 0) {
        std::memcpy(fw_dma_, firmware_file_ + fw.init_data.offset, fw.init_data.bytes);
        std::memcpy(fw_dma_ + iwn::k4965FwDataMaxsz, firmware_file_ + fw.init_text.offset,
                    fw.init_text.bytes);
        dma_barrier();
        if (!nic_lock_spin(kQuickTries)) {
            lock_or_time_out(now);
            return;
        }
        prph_write(iwn::kBsmDramDataAddr, static_cast<u32>(fw_dma_phys_ >> 4));
        prph_write(iwn::kBsmDramDataSize, fw.init_data.bytes);
        prph_write(iwn::kBsmDramTextAddr,
                   static_cast<u32>((fw_dma_phys_ + iwn::k4965FwDataMaxsz) >> 4));
        prph_write(iwn::kBsmDramTextSize, fw.init_text.bytes);
        nic_unlock();
        phase_ = 1;
    }

    if (phase_ == 1) {
        if (!nic_lock_spin(kQuickTries)) {
            lock_or_time_out(now);
            return;
        }
        nic_locked_ = true;
        const u32 words = fw.boot.bytes / sizeof(u32);
        for (u32 i = 0; i < words; ++i) {
            prph_write(iwn::kBsmSramBase + i * sizeof(u32),
                       load_le32(firmware_file_ + fw.boot.offset + i * sizeof(u32)));
        }
        prph_write(iwn::kBsmWrMemSrc, 0);
        prph_write(iwn::kBsmWrMemDst, iwn::kFwTextBase);
        prph_write(iwn::kBsmWrDwcount, words);
        prph_write(iwn::kBsmWrCtrl, iwn::kBsmWrCtrlStart);
        phase_ = 2;
        phase_since_us_ = now;
        if constexpr (kTrace) {
            Line()
                .add("iwn: init firmware ")
                .dec(fw.init_text.bytes)
                .add(" + ")
                .dec(fw.init_data.bytes)
                .add(" bytes, boot code ")
                .dec(words)
                .add(" words")
                .queue();
        }
    }

    const auto copied = [this] {
        return (prph_read(iwn::kBsmWrCtrl) & iwn::kBsmWrCtrlStart) == 0;
    };
    if (!spin_until(copied, kQuickTries)) {
        if (now - phase_since_us_ >= kBootLoadUs) {
            Line().add("iwn: boot code not copied, BSM_WR_CTRL ")
                .hex(prph_read(iwn::kBsmWrCtrl))
                .queue();
            time_out(now);
        }
        return;
    }
    prph_write(iwn::kBsmWrCtrl, iwn::kBsmWrCtrlStartEn);
    nic_unlock();
    write(iwn::kReset, 0);
    enter(Step::WaitInitAlive, now);
}

// The init firmware's alive keeps its report, whose temperature sets the
// first TX power; the runtime firmware's alive leads to iwn4965_post_alive.
void Iwn4965::step_wait_alive(u64 now, bool init) {
    if (alive_failed_) {
        Line().add("iwn: firmware did not start, alive not valid").queue();
        fail_card(now);
        return;
    }
    if (init && init_alive_) {
        rawtemp_ = static_cast<u32>(ucode_info_.temp[3].chan20MHz);
        temperature_c_ = iwn::get_temperature_4965(ucode_info_, rawtemp_, false);
        txpower_temp_c_ = temperature_c_;
        Line()
            .add("iwn: init firmware alive, temperature ")
            .sdec(temperature_c_)
            .add(" C")
            .queue();
        if constexpr (kTrace) {
            Line line;
            line.add("iwn: init report volt ")
                .sdec(ucode_info_.volt)
                .add(", temp ")
                .sdec(ucode_info_.temp[0].chan20MHz)
                .add(' ')
                .sdec(ucode_info_.temp[1].chan20MHz)
                .add(' ')
                .sdec(ucode_info_.temp[2].chan20MHz)
                .add(' ')
                .sdec(ucode_info_.temp[3].chan20MHz)
                .add(", atten");
            for (u32 group = 0; group < iwn::kNattenGroups; ++group) {
                line.add(' ')
                    .sdec(ucode_info_.atten[group][0])
                    .add('/')
                    .sdec(ucode_info_.atten[group][1]);
            }
            line.queue();
        }
        enter(Step::LoadRuntime, now);
        return;
    }
    if (!init && runtime_alive_) {
        Line().add("iwn: firmware alive").queue();
        enter(Step::PostAlive, now);
        return;
    }
    if (timed_out(now, kAliveUs)) {
        time_out(now);
    }
}

// iwn4965_load_firmware's second half: the runtime sections take the init
// ones' place, and FW_UPDATED has the BSM load them when the init firmware
// is done.
void Iwn4965::step_load_runtime(u64 now) {
    const iwn::FwImage& fw = firmware_;
    if (phase_ == 0) {
        std::memcpy(fw_dma_, firmware_file_ + fw.main_data.offset, fw.main_data.bytes);
        std::memcpy(fw_dma_ + iwn::k4965FwDataMaxsz, firmware_file_ + fw.main_text.offset,
                    fw.main_text.bytes);
        dma_barrier();
        phase_ = 1;
    }
    if (!nic_lock_spin(kQuickTries)) {
        lock_or_time_out(now);
        return;
    }
    prph_write(iwn::kBsmDramDataAddr, static_cast<u32>(fw_dma_phys_ >> 4));
    prph_write(iwn::kBsmDramDataSize, fw.main_data.bytes);
    prph_write(iwn::kBsmDramTextAddr,
               static_cast<u32>((fw_dma_phys_ + iwn::k4965FwDataMaxsz) >> 4));
    prph_write(iwn::kBsmDramTextSize, iwn::kFwUpdated | fw.main_text.bytes);
    nic_unlock();
    enter(Step::WaitAlive, now);
}

// iwn4965_post_alive: the scheduler's state in SRAM cleared, its rings
// given, and the 7 queues of 4 EDCA, commands and 2 HCCA made active.
void Iwn4965::step_post_alive(u64 now) {
    if (!nic_lock_spin(kQuickTries)) {
        lock_or_time_out(now);
        return;
    }
    sched_base_ = prph_read(iwn::kSchedSramAddr);
    for (u32 i = 0; i < iwn::k4965SchedCtxLen / sizeof(u32); ++i) {
        mem_write(sched_base_ + iwn::k4965SchedCtxOff + i * sizeof(u32), 0);
    }
    prph_write(iwn::k4965SchedDramAddr, static_cast<u32>(sched_phys_ >> 10));
    set_bits(iwn::kFhTxChicken, iwn::kFhTxChickenSchedRetry);
    prph_write(iwn::k4965SchedQchainSel, 0);
    for (u32 qid = 0; qid < iwn::k4965Ntxqueues; ++qid) {
        prph_write(iwn::sched_queue_rdptr_4965(qid), 0);
        write(iwn::kHbusTargWrptr, qid << 8);
        mem_write(sched_base_ + iwn::sched_queue_offset_4965(qid), iwn::kSchedWinsz);
        mem_write(sched_base_ + iwn::sched_queue_offset_4965(qid) + 4, iwn::kSchedLimit << 16);
    }
    prph_write(iwn::k4965SchedIntrMask, 0xFFFF);
    prph_write(iwn::k4965SchedTxfact, 0xFF);
    static constexpr u8 kQid2Fifo[] = {3, 2, 1, 0, 4, 5, 6};
    for (u32 qid = 0; qid < sizeof kQid2Fifo; ++qid) {
        prph_write(iwn::sched_queue_status_4965(qid),
                   iwn::k4965TxqStatusActive | static_cast<u32>(kQid2Fifo[qid]) << 1);
    }
    nic_unlock();
    if constexpr (kTrace) {
        Line().add("iwn: scheduler SRAM at ").hex(sched_base_).queue();
    }
    enter(Step::Configure, now);
}

void Iwn4965::run_step(u64 now) {
    switch (step_) {
    case Step::Prepare:
        step_prepare(now);
        break;
    case Step::ApmClock:
        step_clock(now);
        break;
    case Step::ApmRest:
        step_apm_rest(now);
        break;
    case Step::NicConfig:
        step_nic_config(now);
        break;
    case Step::Rings:
        step_rings(now);
        break;
    case Step::LoadInit:
        step_load_init(now);
        break;
    case Step::WaitInitAlive:
        step_wait_alive(now, true);
        break;
    case Step::LoadRuntime:
        step_load_runtime(now);
        break;
    case Step::WaitAlive:
        step_wait_alive(now, false);
        break;
    case Step::PostAlive:
        step_post_alive(now);
        break;
    case Step::Configure:
        step_configure(now);
        break;
    case Step::Ready:
        if (tries_ > 1 && timed_out(now, kSettledUs)) {
            tries_ = 1;
        }
        calibrate(now);
        check_scan(now);
        link_step(now);
        check_tx(now);
        break;
    default:
        break;
    }
}

// iwn_fatal_intr: the firmware's error log, read from its SRAM.
void Iwn4965::fatal_intr() {
    if (!iwn::error_log_in_range(errptr_)) {
        Line().add("iwn: bad firmware error log address ").hex(errptr_).queue();
        return;
    }
    if (!nic_lock_spin(kQuickTries)) {
        Line().add("iwn: could not read the firmware error log").queue();
        return;
    }
    iwn::FwDump dump{};
    u32 words[sizeof dump / sizeof(u32)];
    for (u32 i = 0; i < sizeof dump / sizeof(u32); ++i) {
        words[i] = mem_read(errptr_ + i * sizeof(u32));
    }
    nic_unlock();
    std::memcpy(&dump, words, sizeof dump);
    if (dump.valid == 0) {
        Line().add("iwn: firmware error log is empty").queue();
        return;
    }
    Line()
        .add("iwn: firmware error ")
        .add(iwn::fw_error_name(dump.id))
        .add(" pc ")
        .hex(dump.pc)
        .add(" line ")
        .dec(dump.src_line)
        .add(" data ")
        .hex(dump.error_data[0])
        .add(' ')
        .hex(dump.error_data[1])
        .add(" time ")
        .dec(dump.time[0])
        .queue();
    if constexpr (kTrace) {
        Line()
            .add("iwn: error id ")
            .hex(dump.id)
            .add(" branch ")
            .hex(dump.branch_link[0])
            .add(' ')
            .hex(dump.branch_link[1])
            .add(" interrupt ")
            .hex(dump.interrupt_link[0])
            .add(' ')
            .hex(dump.interrupt_link[1])
            .add(", command queue at ")
            .dec(tx_[4].cur)
            .add(", rx at ")
            .dec(rx_cur_)
            .queue();
    }
}

// iwn_wakeup_intr: the card left power-down sleep and needs the ring
// positions again.
void Iwn4965::wakeup_intr() {
    write(iwn::kFhRxWptr, rx_cur_ & ~7u);
    for (u32 qid = 0; qid < iwn::k4965Ntxqueues; ++qid) {
        // Held frames stay unknown to the card.
        const u32 cur = qid == kDataQueue ? tx_kicked_ : tx_[qid].cur;
        write(iwn::kHbusTargWrptr, qid << 8 | cur);
    }
}

// iwn_intr without the interrupt: INT and FH_INT are read and acknowledged
// each tick. False when the card was stopped.
bool Iwn4965::check_interrupts(u64 now) {
    const u32 r1 = read(iwn::kInt);
    if (r1 == 0xFFFFFFFFu || (r1 & 0xFFFFFFF0u) == 0xA5A5A5A0u) {
        Line().add("iwn: card gone, INT ").hex(r1).queue();
        fail_card(now);
        return false;
    }
    const u32 r2 = read(iwn::kFhInt);
    if (r1 == 0 && r2 == 0) {
        return true;
    }
    write(iwn::kInt, r1);
    write(iwn::kFhInt, r2);
    if (kTrace && (r1 & ~kIntRoutine) != 0 && interrupts_logged_ < kMostNotes) {
        ++interrupts_logged_;
        Line()
            .add("iwn: INT ")
            .hex(r1)
            .add(" FH_INT ")
            .hex(r2)
            .add(" in ")
            .add(step_name(static_cast<u32>(step_)))
            .queue();
    }
    if ((r1 & iwn::kIntRfToggled) != 0 && (read(iwn::kGpCntrl) & iwn::kGpCntrlRfkill) == 0) {
        switch_off(now);
        return false;
    }
    if ((r1 & iwn::kIntCtReached) != 0) {
        Line().add("iwn: critical temperature, radio off").queue();
        fail_card(now);
        return false;
    }
    if ((r1 & (iwn::kIntSwErr | iwn::kIntHwErr)) != 0) {
        if ((r1 & iwn::kIntSwErr) != 0) {
            fatal_intr();
        }
        if ((r1 & iwn::kIntHwErr) != 0) {
            Line().add("iwn: hardware error").queue();
        }
        fail_card(now);
        return false;
    }
    if ((r1 & iwn::kIntWakeup) != 0) {
        wakeup_intr();
    }
    return true;
}

void Iwn4965::uc_ready(const iwn::RxEvent& event) {
    iwn::UcodeInfo info{};
    if (!iwn::parse_alive(event, info)) {
        Line().add("iwn: alive too short, ").dec(event.bytes).add(" bytes").queue();
        alive_failed_ = true;
        return;
    }
    if constexpr (kTrace) {
        Line()
            .add("iwn: alive subtype ")
            .dec(info.subtype)
            .add(" valid ")
            .dec(info.valid)
            .add(" version ")
            .dec(info.major)
            .add('.')
            .dec(info.minor)
            .add(" errptr ")
            .hex(info.errptr)
            .add(" logptr ")
            .hex(info.logptr)
            .add(", ")
            .dec(event.bytes)
            .add(" bytes")
            .queue();
    }
    if (info.valid != 1) {
        alive_failed_ = true;
        return;
    }
    if (info.subtype == iwn::kUcodeInit) {
        ucode_info_ = info;
        init_alive_ = true;
    } else {
        runtime_alive_ = true;
    }
    errptr_ = info.errptr;
}

// One notification or reply, as iwn_notif_intr hands it on. Its length was
// checked against the buffer; each handler checks it against what it reads.
void Iwn4965::handle_event(const iwn::RxEvent& event, u64 now) {
    ++rx_events_;
    if (event.is_reply) {
        cmd_done(event, now);
    }
    switch (event.type) {
    case iwn::kUcReady:
        uc_ready(event);
        return;
    case iwn::kStateChanged:
        if (event.bytes >= sizeof(u32) && (load_le32(event.data) & 1) != 0) {
            radio_disabled_ = true;
        }
        return;
    case iwn::kRxStatistics:
    case iwn::kBeaconStatistics:
        rx_statistics(event);
        return;
    case iwn::kRxPhy:
        rx_phy(event);
        return;
    case iwn::kRxDone:
    case iwn::kMpduRxDone:
        rx_done(event, now);
        return;
    case iwn::kTxDone:
        tx_done(event, now);
        return;
    case iwn::kBeaconMissed:
        // Counted only while associated, as iwn_notif_intr does in RUN.
        if (event.bytes >= sizeof(iwn::BeaconMissed) && link_ == Link::Associated) {
            // BeaconMissed's first word, consecutive.
            missed_beacons_ = load_le32(event.data);
        }
        return;
    case iwn::kStartScan:
        ++scan_starts_;
        if (kTrace && scan_starts_ == 1 && scans_ <= kScansLogged &&
            event.bytes >= sizeof(iwn::StartScan)) {
            iwn::StartScan start{};
            std::memcpy(&start, event.data, sizeof start);
            Line()
                .add("iwn: scan started on channel ")
                .dec(start.chan)
                .add(", status ")
                .hex(start.status)
                .queue();
        }
        return;
    case iwn::kStopScan:
        stop_scan(event, now);
        return;
    default:
        break;
    }
    if (event.is_reply) {
        return;
    }
    // Anything else is named once a bring-up in a trace kernel.
    const u32 bit = 1u << (event.type & 7);
    u8& seen = types_seen_[event.type >> 3];
    if (kTrace && (seen & bit) == 0 && notes_logged_ < kMostNotes) {
        seen = static_cast<u8>(seen | bit);
        ++notes_logged_;
        Line()
            .add("iwn: notification ")
            .dec(event.type)
            .add(" queue ")
            .hex(event.qid)
            .add(" index ")
            .dec(event.idx)
            .add(", ")
            .dec(event.bytes)
            .add(" bytes in ")
            .add(step_name(static_cast<u32>(step_)))
            .queue();
    }
}

bool Iwn4965::queue_command(u8 code, const void* data, u32 bytes) {
    if (script_.push(code, data, bytes)) {
        return true;
    }
    Line().add("iwn: no room for command ").dec(code).queue();
    return false;
}

// iwn_cmd: the command goes into the ring's slot, or from the large buffer,
// with one segment that says where; the scheduler learns of it and the
// write pointer moves past it. iwn_set_critical_temp clears
// CTEMP_STOP_RF before its command.
void Iwn4965::post_command(const iwn::CommandScript::Command& command, u64 now) {
    TxRing& ring = tx_[kCommandQueue];
    const u32 idx = ring.cur;
    u64 paddr = 0;
    if (command.large) {
        large_cmd_[0] = command.code;
        large_cmd_[1] = 0;
        large_cmd_[2] = static_cast<u8>(idx);
        large_cmd_[3] = static_cast<u8>(kCommandQueue);
        paddr = large_cmd_phys_;
    } else {
        iwn::TxCmd& cmd = ring.cmd[idx];
        cmd.code = command.code;
        cmd.flags = 0;
        cmd.idx = static_cast<u8>(idx);
        cmd.qid = static_cast<u8>(kCommandQueue);
        std::memcpy(cmd.data, command.data, command.bytes);
        paddr = ring.cmd_phys + u64{idx} * sizeof(iwn::TxCmd);
    }
    const u32 total = kCommandHeaderBytes + command.bytes;
    iwn::TxDesc& desc = ring.desc[idx];
    desc.nsegs = 1;
    desc.segs[0].addr = iwn::loaddr(paddr);
    desc.segs[0].len = static_cast<u16>(iwn::hiaddr(paddr) | total << 4);
    iwn::update_sched(sched_, kCommandQueue, idx, 0);
    ring.cur = (idx + 1) % iwn::kTxRingCount;
    if (command.code == iwn::kCmdSetCriticalTemp) {
        write(iwn::kUcodeGp1Clr, iwn::kUcodeGp1CtempStopRf);
    }
    dma_barrier();
    write(iwn::kHbusTargWrptr, kCommandQueue << 8 | ring.cur);

    cmd_outstanding_ = true;
    cmd_code_ = command.code;
    cmd_idx_ = static_cast<u8>(idx);
    cmd_bytes_ = command.bytes;
    cmd_posted_us_ = now;
}

// The next command goes once the card has answered the last. One without an
// answer in kCommandUs stops the card.
void Iwn4965::run_commands(u64 now) {
    if (cmd_outstanding_) {
        if (now - cmd_posted_us_ >= kCommandUs) {
            Line().add("iwn: command ").dec(cmd_code_).add(" got no reply").queue();
            fail_card(now);
        }
        return;
    }
    const iwn::CommandScript::Command* const next = script_.front();
    if (next == nullptr) {
        return;
    }
    post_command(*next, now);
    script_.pop();
}

// The commands the trace kernel posts often enough that their answers go
// unlogged: the statistics it asks for now and then, and the sensitivity
// the receiver calibration tunes while associated.
bool Iwn4965::quiet_reply() const {
    return cmd_code_ == iwn::kCmdGetStatistics ||
           (cmd_code_ == iwn::kCmdSetSensitivity && link_ == Link::Associated);
}

// iwn_cmd_done: an answer on queue 4 completes the command at its index.
// The trace kernel logs each but the quiet ones, with the first word of
// what the answer holds, when it holds anything.
void Iwn4965::cmd_done(const iwn::RxEvent& event, u64 now) {
    if (!cmd_outstanding_ || event.idx != cmd_idx_) {
        if (kTrace && replies_logged_ < kMostNotes) {
            ++replies_logged_;
            Line()
                .add("iwn: reply ")
                .dec(event.type)
                .add(" at ")
                .dec(event.idx)
                .add(" to no command")
                .queue();
        }
        return;
    }
    cmd_outstanding_ = false;
    if (kTrace && !quiet_reply() && replies_logged_ < kMostNotes * 4) {
        ++replies_logged_;
        Line line;
        line.add("iwn: command ")
            .dec(cmd_code_)
            .add(", ")
            .dec(cmd_bytes_)
            .add(" bytes: reply ")
            .dec(event.type)
            .add(" flags ")
            .hex(event.flags)
            .add(" after ")
            .dec(now - cmd_posted_us_)
            .add(" us");
        if (event.bytes != 0) {
            u32 status = 0;
            std::memcpy(&status, event.data, event.bytes < sizeof status ? event.bytes : sizeof status);
            line.add(", ").dec(event.bytes).add(" bytes, status ").hex(status);
        }
        line.queue();
    }
}

// iwn4965_set_txpower for the RXON channel at the temperature of the last
// calibration.
bool Iwn4965::txpower_for(u8 channel, iwn::TxPower4965& cmd) {
    iwn::TxPowerInputs in{};
    in.channel = channel;
    in.five_ghz = false;
    in.temperature_c = txpower_temp_c_;
    in.eeprom = &eeprom_;
    in.init_info = &ucode_info_;
    if (!iwn::set_txpower_4965(in, cmd)) {
        Line().add("iwn: no TX power for channel ").dec(channel).queue();
        return false;
    }
    return true;
}

bool Iwn4965::queue_txpower() {
    iwn::TxPower4965 cmd{};
    if (!txpower_for(rxon_.chan, cmd)) {
        return false;
    }
    if (!queue_command(iwn::kCmdTxpower, &cmd, sizeof cmd)) {
        return false;
    }
    if constexpr (kTrace) {
        Line()
            .add("iwn: TX power for channel ")
            .dec(rxon_.chan)
            .add(" at ")
            .sdec(txpower_temp_c_)
            .add(" C")
            .queue();
    }
    return true;
}

// iwn_config for the 4965: Bluetooth coexistence, RXON on the first
// channel, the broadcast node and its rates, TX power, the critical
// temperature and continuous power, each answered before the next goes.
void Iwn4965::step_configure(u64 now) {
    if (phase_ == 0) {
        u8 channel = 1;
        for (u32 i = 0; i < eeprom_.channel_count && i < net::wifi::kMaxChannels; ++i) {
            if (!eeprom_.channels[i].five_ghz && eeprom_.channels[i].number != 0) {
                channel = eeprom_.channels[i].number;
                break;
            }
        }
        iwn::Bluetooth bluetooth{};
        const u32 bluetooth_bytes = iwn::build_btcoex(bluetooth);
        const u32 rxon_bytes = iwn::build_rxon_config(eeprom_.mac, channel, rxon_);
        static constexpr u8 kBroadcast[net::kMacBytes] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
        iwn::NodeInfo4965 node{};
        const u32 node_bytes = iwn::build_node(kBroadcast, iwn::k4965IdBroadcast, node);
        // The first valid TX antenna of IWN_ANT_AB, as iwn4965_attach sets
        // the chains.
        iwn::LinkQuality linkq{};
        const u32 linkq_bytes = iwn::build_link_quality(
            iwn::k4965IdBroadcast, iwn::kRidxCck1, static_cast<u8>(iwn::kAntA), linkq);
        iwn::CriticalTemp critical{};
        const u32 critical_bytes = iwn::build_critical_temp(critical);
        iwn::PmgtCmd power{};
        const u32 power_bytes =
            iwn::build_power_cam((link_control_ & kPcieLinkAspmL0s) != 0, power);
        if (!queue_command(iwn::kCmdBtCoex, &bluetooth, bluetooth_bytes) ||
            !queue_command(iwn::kCmdRxon, &rxon_, rxon_bytes) ||
            !queue_command(iwn::kCmdAddNode, &node, node_bytes) ||
            !queue_command(iwn::kCmdLinkQuality, &linkq, linkq_bytes) || !queue_txpower() ||
            !queue_command(iwn::kCmdSetCriticalTemp, &critical, critical_bytes) ||
            !queue_command(iwn::kCmdSetPowerMode, &power, power_bytes)) {
            fail_card(now);
            return;
        }
        phase_ = 1;
        return;
    }
    if (cmd_outstanding_ || script_.count() != 0) {
        return;
    }
    Line().add("iwn: radio ready").queue();
    next_calib_us_ = now + kCalibUs;
    calib_cnt_ = 0;
    enter(Step::Ready, now);
    state_ = RadioState::Ready;
}

// iwn_calib_timeout's statistics: asked for when none came for a minute,
// so that the temperature, and with it TX power, is followed.
void Iwn4965::calibrate(u64 now) {
    if (now < next_calib_us_) {
        return;
    }
    next_calib_us_ = now + kCalibUs;
    // A request due during a scan waits for its end.
    if (++calib_cnt_ < kCalibStatsTicks || scan_active_) {
        return;
    }
    calib_cnt_ = 0;
    const u32 flags = 0;
    queue_command(iwn::kCmdGetStatistics, &flags, sizeof flags);
}

// iwn_rx_statistics: a new raw temperature is turned into degrees, and TX
// power set again when it moved 3 degrees from the last setting; the
// statistics of a beacon then go on to the receiver calibration. Only
// once the card is configured, and not during a scan, whose statistics
// upstream ignores.
void Iwn4965::rx_statistics(const iwn::RxEvent& event) {
    if (step_ != Step::Ready || scan_active_) {
        return;
    }
    u32 flags = 0;
    u32 rawtemp = 0;
    if (!iwn::parse_statistics(event, flags, rawtemp)) {
        if (kTrace && notes_logged_ < kMostNotes) {
            ++notes_logged_;
            Line().add("iwn: statistics too short, ").dec(event.bytes).add(" bytes").queue();
        }
        return;
    }
    calib_cnt_ = 0;
    if (rawtemp != rawtemp_) {
        rawtemp_ = rawtemp;
        temperature_c_ = iwn::get_temperature_4965(ucode_info_, rawtemp,
                                                   (flags & iwn::kStatsFlagsBandHt40) != 0);
        if (iwn::power_calibration_due(txpower_temp_c_, temperature_c_)) {
            txpower_temp_c_ = temperature_c_;
            queue_txpower();
        }
    }
    if (event.type == iwn::kBeaconStatistics && link_ == Link::Associated) {
        calibrate_receiver(event);
    }
}

// The rest of iwn_rx_statistics, for the beacons of the BSS while
// associated: iwn_collect_noise sums the noise and signal of each chain
// over 20 beacons and then sets the differential gains of the chains that
// hear; iwn_tune_sensitivity then moves the correlation and energy
// thresholds with the false alarms of each beacon period. Statistics
// without noise or signal are skipped, as upstream skips them.
void Iwn4965::calibrate_receiver(const iwn::RxEvent& event) {
    iwn::RxStats stats{};
    if (!iwn::parse_rx_stats(event, stats)) {
        return;
    }
    noise_dbm_ = iwn::get_noise(stats.general);
    if (noise_dbm_ == -127 || stats.general.flags != 1) {
        return;
    }
    if (sensitivity_.state() == iwn::kCalibStateAssoc) {
        iwn::PhyCalibGain gains{};
        if (!sensitivity_.collect(stats.general, gains)) {
            return;
        }
        gains_ = gains;
        queue_command(iwn::kCmdPhyCalib, &gains, sizeof gains);
        if constexpr (kTrace) {
            Line()
                .add("iwn: receiver chains ")
                .hex(sensitivity_.chainmask())
                .add(", gains ")
                .hex(static_cast<u8>(gains.gain[0]))
                .add(' ')
                .hex(static_cast<u8>(gains.gain[1]))
                .add(' ')
                .hex(static_cast<u8>(gains.gain[2]))
                .add(", noise ")
                .sdec(noise_dbm_)
                .add(" dBm")
                .queue();
        }
        return;
    }
    if (sensitivity_.state() != iwn::kCalibStateRun) {
        return;
    }
    iwn::SensitivityCmd cmd{};
    if (sensitivity_.tune(stats, cmd)) {
        ++sensitivity_changes_;
        queue_command(iwn::kCmdSetSensitivity, &cmd, sizeof cmd);
    }
}

// iwn_scan for the 2.4 GHz channels the EEPROM allows, from the large
// buffer, ended by STOP_SCAN.
bool Iwn4965::scan(const net::wifi::Ssid* ssid, u64 now) {
    if (step_ != Step::Ready || scan_active_ || link_ != Link::Idle || script_.has_large()) {
        return false;
    }
    net::wifi::Radio channels{};
    const u32 count = eeprom_.channel_count < net::wifi::kMaxChannels ? eeprom_.channel_count
                                                                      : net::wifi::kMaxChannels;
    for (u32 i = 0; i < count; ++i) {
        channels.channels[i] = eeprom_.channels[i];
    }
    channels.channel_count = count;
    const u32 bytes = iwn::build_scan(channels, ssid, eeprom_.mac,
                                      large_cmd_ + kCommandHeaderBytes, kLargeCommandBytes);
    if (bytes == 0) {
        Line().add("iwn: scan command does not fit").queue();
        return false;
    }
    if (!script_.push_large(iwn::kCmdScan, bytes)) {
        return false;
    }
    scan_active_ = true;
    scan_posted_us_ = now;
    scan_starts_ = 0;
    scan_frames_ = 0;
    scan_dropped_ = 0;
    ++scans_;
    if (kTrace && scans_ <= kScansLogged) {
        const iwn::ScanHdr* const header =
            reinterpret_cast<const iwn::ScanHdr*>(large_cmd_ + kCommandHeaderBytes);
        Line()
            .add("iwn: scan ")
            .dec(scans_)
            .add(" of ")
            .dec(header->nchan)
            .add(" channels, ")
            .dec(bytes)
            .add(" bytes, ")
            .add(ssid != nullptr && ssid->length != 0 ? "for one network" : "for all")
            .queue();
    }
    return true;
}

// iwn_scan_abort for a scan the card did not end.
void Iwn4965::check_scan(u64 now) {
    if (!scan_active_ || now - scan_posted_us_ < kScanMostUs) {
        return;
    }
    Line()
        .add("iwn: scan did not end in ")
        .dec(kScanMostUs / kSecondUs)
        .add(" s, ")
        .dec(scan_starts_)
        .add(" starts")
        .queue();
    scan_active_ = false;
    queue_command(iwn::kCmdScanAbort, nullptr, 0);
}

void Iwn4965::stop_scan(const iwn::RxEvent& event, u64 now) {
    iwn::StopScan stop{};
    if (event.bytes >= sizeof stop) {
        std::memcpy(&stop, event.data, sizeof stop);
    }
    const bool was_active = scan_active_;
    scan_active_ = false;
    if (kTrace && (scans_ <= kScansLogged || scans_ % kScanSummaryEvery == 0)) {
        Line line;
        line.add("iwn: scan ").dec(scans_);
        if (!was_active) {
            line.add(" (none running)");
        }
        line.add(" done in ")
            .dec((now - scan_posted_us_) / 1000)
            .add(" ms: status ")
            .dec(stop.status)
            .add(", ")
            .dec(stop.nchan)
            .add(" channels, last ")
            .dec(stop.chan)
            .add(", ")
            .dec(scan_frames_)
            .add(" frames, ")
            .dec(scan_dropped_)
            .add(" dropped")
            .queue();
    }
}

// iwn_rx_phy: the statistics the next MPDU_RX_DONE uses.
void Iwn4965::rx_phy(const iwn::RxEvent& event) {
    if (event.bytes < sizeof(iwn::RxStat)) {
        ++rx_errors_;
        return;
    }
    std::memcpy(&last_rx_stat_, event.data, sizeof last_rx_stat_);
    last_rx_valid_ = kLastRxValid;
    if ((last_rx_stat_.flags & iwn::kStatFlagAgg) != 0) {
        last_rx_valid_ |= kLastRxAmpdu;
    }
}

// iwn_rx_done: an RX_DONE carries its own statistics, an MPDU_RX_DONE those
// of the RX_PHY before it. A frame with a bad FCS or too short is dropped;
// one that passes is copied for the station with its signal and channel.
void Iwn4965::rx_done(const iwn::RxEvent& event, u64 now) {
    iwn::RxStat stat{};
    const u8* frame = nullptr;
    u32 bytes = 0;
    if (event.type == iwn::kMpduRxDone) {
        if (last_rx_valid_ == 0) {
            ++rx_errors_;
            return;
        }
        last_rx_valid_ &= static_cast<u8>(~kLastRxValid);
        stat = last_rx_stat_;
        const bool agg = (stat.flags & iwn::kStatFlagAgg) != 0;
        bool damaged = false;
        if (((last_rx_valid_ & kLastRxAmpdu) != 0) != agg || stat.cfg_phy_len > iwn::kStatMaxlen ||
            !iwn::parse_rx_mpdu(event, frame, bytes, &damaged)) {
            ++(damaged ? rx_damaged_ : rx_errors_);
            return;
        }
    } else {
        const iwn::RxStat* at = nullptr;
        bool damaged = false;
        if (!iwn::parse_rx_done(event, frame, bytes, at, &damaged)) {
            ++(damaged ? rx_damaged_ : rx_errors_);
            return;
        }
        std::memcpy(&stat, at, sizeof stat);
    }
    if (bytes < kShortestFrame) {
        ++rx_errors_;
        return;
    }
    ++rx_frames_;
    rx_bytes_ += bytes;
    if (scan_active_) {
        ++scan_frames_;
    }
    i32 signal = iwn::get_rssi_4965(stat);
    signal = signal < -128 ? -128 : signal > 127 ? 127 : signal;
    const u8 channel = stat.chan <= 0xFF ? static_cast<u8>(stat.chan) : 0;
    if (kTrace && !first_frame_logged_) {
        first_frame_logged_ = true;
        Line()
            .add("iwn: first frame by ")
            .dec(event.type)
            .add(", event ")
            .dec(event.bytes)
            .add(" bytes, frame ")
            .dec(bytes)
            .add(", phy ")
            .dec(stat.cfg_phy_len)
            .add(", channel ")
            .dec(stat.chan)
            .add(", signal ")
            .sdec(signal)
            .add(" dBm, kind ")
            .hex(frame[0])
            .queue();
    }
    if (link_ != Link::Idle) {
        note_frame(frame, bytes, signal, now);
    }
    if (bytes > kFrameSlotBytes || frame_count_ == kFrameSlots) {
        ++rx_dropped_;
        if (scan_active_) {
            ++scan_dropped_;
        }
        return;
    }
    static_assert(kFrameSlots == kFrameCount);
    const u32 slot = (frame_head_ + frame_count_) % kFrameSlots;
    std::memcpy(frames_ + u64{slot} * kFrameSlotBytes, frame, bytes);
    RxFrame& meta = frame_meta_[slot];
    meta.bytes = static_cast<u16>(bytes);
    meta.signal_dbm = static_cast<i8>(signal);
    meta.channel = channel;
    ++frame_count_;
}

// What the radio itself takes from the frames of the BSS it is tuned to:
// the timestamp for TIMING, that the access point is heard and how well,
// and in a trace kernel the EAPOL-Key frames it sends.
void Iwn4965::note_frame(const u8* frame, u32 bytes, i32 signal, u64 now) {
    if (std::memcmp(frame + kA2Offset, bss_.bssid, sizeof bss_.bssid) != 0) {
        return;
    }
    ++link_rx_;
    u64 tsf = 0;
    if (iwn::frame_tsf(frame, bytes, bss_.bssid, tsf)) {
        tsf_ = tsf;
        tsf_at_us_ = now;
        tsf_known_ = true;
        beacon_seen_ = true;
        if (frame[0] == kFcBeacon) {
            missed_beacons_ = 0;
            beacon_dbm_ = signal;
        }
        return;
    }
    u16 info = 0;
    if (kTrace && frames_logged_ < kFramesLogged && iwn::eapol_key_info(frame, bytes, info)) {
        ++frames_logged_;
        Line()
            .add("iwn: EAPOL-Key in, ")
            .dec(bytes)
            .add(" bytes, key info ")
            .hex(info)
            .add(", link ")
            .add(link_name(static_cast<u32>(link_)))
            .queue();
    }
}

bool Iwn4965::commands_idle() const {
    return !cmd_outstanding_ && script_.count() == 0;
}

bool Iwn4965::link_busy() const {
    return link_ == Link::Tuning || link_ == Link::Settling || link_ == Link::Associating ||
           link_ == Link::Draining || link_ == Link::Leaving;
}

// Frames wait in the ring, unknown to the card, while its configuration
// changes under them: a frame for the BSS node before the node exists
// would be refused.
bool Iwn4965::holding_tx() const {
    return link_ == Link::Tuning || link_ == Link::Settling || link_ == Link::Associating ||
           link_ == Link::Draining;
}

void Iwn4965::enter_link(Link next, u64 now) {
    if constexpr (kTrace) {
        Line()
            .add("iwn: link ")
            .add(link_name(static_cast<u32>(next)))
            .add(" after ")
            .add(link_name(static_cast<u32>(link_)))
            .add(", ")
            .dec((now - link_since_us_) / 1000)
            .add(" ms")
            .queue();
    }
    link_ = next;
    link_since_us_ = now;
}

// The broadcast node and its rates, as iwn_add_broadcast_node adds them
// after each RXON, which clears the firmware's node table.
bool Iwn4965::queue_broadcast_node() {
    static constexpr u8 kBroadcast[net::kMacBytes] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    iwn::NodeInfo4965 node{};
    const u32 node_bytes = iwn::build_node(kBroadcast, iwn::k4965IdBroadcast, node);
    iwn::LinkQuality linkq{};
    const u32 linkq_bytes = iwn::build_link_quality(
        iwn::k4965IdBroadcast, iwn::kRidxCck1, static_cast<u8>(iwn::kAntA), linkq);
    return queue_command(iwn::kCmdAddNode, &node, node_bytes) &&
           queue_command(iwn::kCmdLinkQuality, &linkq, linkq_bytes);
}

// iwn_auth: RXON with the BSS's channel and BSSID, TX power for that
// channel and the broadcast node again. Nothing is posted when the card
// is not ready, a scan runs, the radio is tuned already or the channel is
// not one the EEPROM allows on 2.4 GHz.
bool Iwn4965::join(const net::wifi::JoinParams& params, u64 now) {
    if (step_ != Step::Ready || scan_active_ || link_ != Link::Idle || params.five_ghz) {
        return false;
    }
    bool allowed = false;
    for (u32 i = 0; i < eeprom_.channel_count && i < net::wifi::kMaxChannels; ++i) {
        const net::wifi::RadioChannel& channel = eeprom_.channels[i];
        allowed = allowed || (!channel.five_ghz && channel.number == params.channel &&
                              params.channel != 0);
    }
    if (!allowed) {
        Line().add("iwn: channel ").dec(params.channel).add(" is not one the card allows").queue();
        return false;
    }
    iwn::TxPower4965 power{};
    if (script_.count() + kJoinCommands > iwn::CommandScript::kCapacity ||
        !txpower_for(params.channel, power)) {
        return false;
    }

    bss_ = params;
    if (bss_.rate_count > sizeof bss_.rates) {
        bss_.rate_count = sizeof bss_.rates;
    }
    tx_rates_.data_ridx = iwn::highest_ridx(bss_.rates, bss_.rate_count);
    tx_rates_.basic_ridx = iwn::min_basic_ridx(bss_.rates, bss_.rate_count);
    tx_rates_.protection = bss_.protection;
    iwn::Rxon rxon{};
    const u32 rxon_bytes = iwn::build_rxon_auth(rxon_, bss_, rxon);
    rxon_ = rxon;
    if (!queue_command(iwn::kCmdRxon, &rxon_, rxon_bytes) ||
        !queue_command(iwn::kCmdTxpower, &power, sizeof power) || !queue_broadcast_node()) {
        fail_card(now);
        return false;
    }

    beacon_seen_ = false;
    tsf_known_ = false;
    missed_beacons_ = 0;
    link_tx_ = 0;
    link_tx_failed_ = 0;
    link_retries_ = 0;
    link_rx_ = 0;
    link_last_failure_ = 0;
    failures_logged_ = 0;
    frames_logged_ = 0;
    replies_logged_ = 0;
    {
        Line line;
        line.add("iwn: join ");
        add_mac(line, bss_.bssid)
            .add(" channel ")
            .dec(rxon_.chan)
            .add(", flags ")
            .hex(rxon_.flags)
            .add(" filter ")
            .hex(rxon_.filter)
            .add(" cck ")
            .hex(rxon_.cck_mask)
            .add(" ofdm ")
            .hex(rxon_.ofdm_mask)
            .add(", rates ")
            .dec(bss_.rate_count)
            .add(" top ")
            .dec(tx_rates_.data_ridx)
            .add(" basic ")
            .dec(tx_rates_.basic_ridx)
            .queue();
    }
    enter_link(Link::Tuning, now);
    return true;
}

// iwn_run: TIMING from the beacon's timestamp, RXON with the association
// id and the BSS filter, TX power, the BSS node and its rates, and the
// initial sensitivity and gains with a request for statistics, as
// iwn_init_sensitivity sends them; the request has the card report its
// statistics after each beacon from then on. The station may hand over
// frames at once; they wait until the card has all of this.
bool Iwn4965::associate(const net::wifi::JoinParams& params, u64 now) {
    if (step_ != Step::Ready || link_ != Link::Tuned ||
        std::memcmp(params.bssid, bss_.bssid, sizeof bss_.bssid) != 0) {
        return false;
    }
    iwn::TxPower4965 power{};
    if (script_.count() + kAssociateCommands > iwn::CommandScript::kCapacity ||
        !txpower_for(rxon_.chan, power)) {
        return false;
    }
    bss_.aid = params.aid;
    bss_.short_slot = params.short_slot;
    bss_.short_preamble = params.short_preamble;

    // The timestamp moves on by a microsecond each microsecond.
    const u64 tsf = tsf_known_ ? tsf_ + (now - tsf_at_us_) : 0;
    iwn::CmdTiming timing{};
    const u32 timing_bytes = iwn::build_timing(bss_, tsf, timing);
    iwn::Rxon rxon{};
    const u32 rxon_bytes = iwn::build_rxon_run(rxon_, bss_, rxon);
    rxon_ = rxon;
    iwn::NodeInfo4965 node{};
    const u32 node_bytes = iwn::build_node(bss_.bssid, iwn::kIdBss, node);
    iwn::LinkQuality linkq{};
    const u32 linkq_bytes = iwn::build_link_quality_bss(
        iwn::kIdBss, bss_.rates, bss_.rate_count, kHighestRate, static_cast<u8>(iwn::kAntA), linkq);
    iwn::SensitivityCmd table{};
    const iwn::PhyCalibGain gains = sensitivity_.init(table);
    const u32 statistics_flags = 0;
    if (!queue_command(iwn::kCmdTiming, &timing, timing_bytes) ||
        !queue_command(iwn::kCmdRxon, &rxon_, rxon_bytes) ||
        !queue_command(iwn::kCmdTxpower, &power, sizeof power) ||
        !queue_command(iwn::kCmdAddNode, &node, node_bytes) ||
        !queue_command(iwn::kCmdLinkQuality, &linkq, linkq_bytes) ||
        !queue_command(iwn::kCmdSetSensitivity, &table, sizeof table) ||
        !queue_command(iwn::kCmdPhyCalib, &gains, sizeof gains) ||
        !queue_command(iwn::kCmdGetStatistics, &statistics_flags, sizeof statistics_flags)) {
        fail_card(now);
        return false;
    }
    // The calibration waits on the beacons that come once all of this is
    // in place, as iwn_run sets IWN_CALIB_STATE_ASSOC after it.
    sensitivity_.associate();
    gains_ = gains;
    noise_dbm_ = -127;
    sensitivity_changes_ = 0;
    missed_beacons_ = 0;
    {
        Line line;
        line.add("iwn: associate id ")
            .dec(rxon_.associd)
            .add(", flags ")
            .hex(rxon_.flags)
            .add(" filter ")
            .hex(rxon_.filter)
            .add(" cck ")
            .hex(rxon_.cck_mask)
            .add(" ofdm ")
            .hex(rxon_.ofdm_mask)
            .add(", timestamp ")
            .add(tsf_known_ ? "heard " : "not heard ")
            .hex(tsf)
            .add(", next beacon in ")
            .dec(timing.binitval)
            .add(" us, rates");
        for (u32 i = 0; i < 4; ++i) {
            line.add(' ').hex(linkq.retry[i].plcp);
        }
        line.queue();
    }
    enter_link(Link::Associating, now);
    return true;
}

// iwn_newstate leaving RUN or ASSOC. The frames given before go out
// first, the deauthentication among them.
bool Iwn4965::leave(u64 now) {
    if (step_ != Step::Ready) {
        link_ = Link::Idle;
        return true;
    }
    if (link_ == Link::Idle || link_ == Link::Draining || link_ == Link::Leaving) {
        return true;
    }
    log_link_summary();
    enter_link(Link::Draining, now);
    return true;
}

// The RXON of iwn_newstate: no association id and no BSS filter; then TX
// power and the broadcast node again, as after any RXON, so that a scan's
// probe requests have their node. Frames still held then never reach the
// card.
void Iwn4965::post_leave(u64 now) {
    if (script_.count() + kLeaveCommands > iwn::CommandScript::kCapacity) {
        return;
    }
    drop_held_tx();
    iwn::Rxon rxon{};
    const u32 rxon_bytes = iwn::build_rxon_leave(rxon_, rxon);
    rxon_ = rxon;
    iwn::TxPower4965 power{};
    const bool has_power = txpower_for(rxon_.chan, power);
    if (!queue_command(iwn::kCmdRxon, &rxon_, rxon_bytes) ||
        (has_power && !queue_command(iwn::kCmdTxpower, &power, sizeof power)) ||
        !queue_broadcast_node()) {
        fail_card(now);
        return;
    }
    enter_link(Link::Leaving, now);
}

void Iwn4965::link_step(u64 now) {
    switch (link_) {
    case Link::Tuning:
        if (commands_idle()) {
            const u64 interval = u64{bss_.beacon_interval} * kTuUs * kSettleBeacons;
            settle_us_ = interval < kSettleMostUs ? interval : kSettleMostUs;
            enter_link(Link::Settling, now);
            beacon_seen_ = false;
        }
        return;
    case Link::Settling:
        if (beacon_seen_ || now - link_since_us_ >= settle_us_) {
            if constexpr (kTrace) {
                Line()
                    .add("iwn: tuned, ")
                    .add(beacon_seen_ ? "access point heard" : "access point not heard")
                    .add(" after ")
                    .dec((now - link_since_us_) / 1000)
                    .add(" ms")
                    .queue();
            }
            enter_link(Link::Tuned, now);
            kick_tx(now);
        }
        return;
    case Link::Associating:
        if (commands_idle()) {
            enter_link(Link::Associated, now);
            kick_tx(now);
        }
        return;
    case Link::Draining:
        // Frames held for commands still running go once those finish.
        if (tx_held_ != 0 && commands_idle()) {
            kick_tx(now);
        }
        if (tx_queued_ == 0 || now - link_since_us_ >= kDrainUs) {
            post_leave(now);
        }
        return;
    case Link::Leaving:
        if (commands_idle()) {
            drop_held_tx();
            enter_link(Link::Idle, now);
        }
        return;
    default:
        return;
    }
}

// One line for each association that ends: what went, what failed and
// how, and what was heard from the access point.
void Iwn4965::log_link_summary() {
    Line line;
    line.add("iwn: left ");
    add_mac(line, bss_.bssid)
        .add(" in ")
        .add(link_name(static_cast<u32>(link_)))
        .add(": ")
        .dec(link_tx_)
        .add(" frames sent, ")
        .dec(link_tx_failed_)
        .add(" failed, ")
        .dec(link_retries_)
        .add(" retries, ")
        .dec(link_rx_)
        .add(" frames heard");
    if (link_tx_failed_ != 0) {
        line.add(", last failure ").add(iwn::tx_status_name(link_last_failure_));
    }
    line.queue();
}

// iwn_tx: the command and the frame's header in the ring's slot, its body
// in the slot's payload buffer as the second segment. False when the
// ring is full, the radio is not tuned to a BSS, or the frame is one the
// card cannot take; data needs the association.
bool Iwn4965::send(const u8* frame, u32 bytes, u64 now) {
    const bool tuned = link_ == Link::Tuning || link_ == Link::Settling ||
                       link_ == Link::Tuned || link_ == Link::Associating ||
                       link_ == Link::Associated;
    if (step_ != Step::Ready || !tuned || frame == nullptr || bytes < kShortestFrame) {
        ++tx_refused_;
        return false;
    }
    const bool data = (frame[0] & kFcTypeMask) == kFcTypeData;
    if (data && link_ != Link::Associating && link_ != Link::Associated) {
        ++tx_refused_;
        return false;
    }
    TxRing& ring = tx_[kDataQueue];
    const u32 idx = ring.cur;
    if (tx_queued_ >= kTxHighMark || tx_slots_[idx].used) {
        ++tx_refused_;
        return false;
    }
    const u64 slot_phys = ring.cmd_phys + u64{idx} * sizeof(iwn::TxCmd);
    u32 body = 0;
    const u32 command_bytes = iwn::build_tx_frame(frame, bytes, tx_rates_, kDataQueue,
                                                  static_cast<u8>(idx), slot_phys, ring.cmd[idx],
                                                  body);
    if (command_bytes == 0 || bytes - body > kTxPayloadBytes) {
        ++tx_refused_;
        return false;
    }
    const u32 body_bytes = bytes - body;
    const u64 payload_phys = tx_payload_phys_ + u64{idx} * kTxPayloadBytes;
    std::memcpy(tx_payload_ + u64{idx} * kTxPayloadBytes, frame + body, body_bytes);

    iwn::TxDesc& desc = ring.desc[idx];
    std::memset(&desc, 0, sizeof desc);
    desc.nsegs = body_bytes != 0 ? 2 : 1;
    desc.segs[0].addr = iwn::loaddr(slot_phys);
    desc.segs[0].len = static_cast<u16>(iwn::hiaddr(slot_phys) | command_bytes << 4);
    if (body_bytes != 0) {
        desc.segs[1].addr = iwn::loaddr(payload_phys);
        desc.segs[1].len = static_cast<u16>(iwn::hiaddr(payload_phys) | body_bytes << 4);
    }
    iwn::update_sched(sched_, kDataQueue, idx, bytes);
    ring.cur = (idx + 1) % iwn::kTxRingCount;

    TxSlot& slot = tx_slots_[idx];
    slot.used = true;
    slot.fc = frame[0];
    slot.logged = false;
    ++tx_queued_;
    ++tx_frames_;
    tx_bytes_ += bytes;
    ++link_tx_;
    u16 info = 0;
    const bool eapol = data && iwn::eapol_key_info(frame, bytes, info);
    if (kTrace && (!data || eapol) && frames_logged_ < kFramesLogged) {
        ++frames_logged_;
        slot.logged = true;
        Line line;
        line.add("iwn: ");
        if (eapol) {
            line.add("EAPOL-Key out, key info ").hex(info);
        } else {
            line.add("frame ").hex(frame[0]).add(" out");
        }
        line.add(", ")
            .dec(bytes)
            .add(" bytes at ")
            .dec(idx)
            .add(", link ")
            .add(link_name(static_cast<u32>(link_)))
            .queue();
    }
    if (holding_tx()) {
        ++tx_held_;
    } else {
        kick_tx(now);
    }
    return true;
}

// The card learns of every frame up to the ring's position.
void Iwn4965::kick_tx(u64 now) {
    const TxRing& ring = tx_[kDataQueue];
    if (tx_kicked_ == ring.cur) {
        return;
    }
    const u32 unkicked = (ring.cur + iwn::kTxRingCount - tx_kicked_) % iwn::kTxRingCount;
    if (tx_queued_ == unkicked) {
        // The card had nothing, so the watchdog starts from now.
        tx_progress_us_ = now;
    }
    tx_held_ = 0;
    dma_barrier();
    write(iwn::kHbusTargWrptr, kDataQueue << 8 | ring.cur);
    tx_kicked_ = ring.cur;
}

// The held frames lie between the position the card knows and the ring's;
// the card never saw them, so the ring simply moves back.
void Iwn4965::drop_held_tx() {
    TxRing& ring = tx_[kDataQueue];
    while (tx_held_ != 0 && ring.cur != tx_kicked_) {
        ring.cur = (ring.cur + iwn::kTxRingCount - 1) % iwn::kTxRingCount;
        tx_slots_[ring.cur].used = false;
        --tx_held_;
        --tx_queued_;
    }
    tx_held_ = 0;
}

// iwn4965_tx_done and iwn_tx_done: the slot is free again; a frame that
// did not go is counted, and the first few of each association logged
// with why.
void Iwn4965::tx_done(const iwn::RxEvent& event, u64 now) {
    iwn::TxDone done{};
    // The queue's low four bits, as iwn4965_tx_done takes them.
    if ((event.qid & kTxQueueMask) != kDataQueue || !iwn::parse_tx_done(event, done)) {
        ++tx_stray_;
        if (kTrace && notes_logged_ < kMostNotes) {
            ++notes_logged_;
            Line()
                .add("iwn: TX_DONE for queue ")
                .hex(event.qid)
                .add(" index ")
                .dec(event.idx)
                .add(", ")
                .dec(event.bytes)
                .add(" bytes, ")
                .dec(done.nframes)
                .add(" frames")
                .queue();
        }
        return;
    }
    TxSlot& slot = tx_slots_[event.idx];
    if (!slot.used) {
        ++tx_stray_;
        return;
    }
    slot.used = false;
    --tx_queued_;
    tx_progress_us_ = now;
    link_retries_ += done.ackfailcnt;
    const bool ok = iwn::tx_status_ok(done.status);
    if (!ok) {
        ++tx_failed_;
        ++link_tx_failed_;
        link_last_failure_ = done.status;
    }
    if ((!ok && failures_logged_ < kFailuresLogged) || (kTrace && slot.logged)) {
        if (!ok) {
            ++failures_logged_;
        }
        Line()
            .add("iwn: frame ")
            .hex(slot.fc)
            .add(" at ")
            .dec(event.idx)
            .add(ok ? " sent: " : " not sent: ")
            .add(iwn::tx_status_name(done.status))
            .add(" (")
            .hex(done.status)
            .add("), ")
            .dec(done.ackfailcnt)
            .add(" acks missed, ")
            .dec(done.rtsfailcnt)
            .add(" RTS failed, rate ")
            .hex(done.rate)
            .add(", link ")
            .add(link_name(static_cast<u32>(link_)))
            .queue();
    }
}

// iwn_watchdog: frames the card has had for kTxStuckUs without a word.
void Iwn4965::check_tx(u64 now) {
    if (tx_queued_ == tx_held_ || now - tx_progress_us_ < kTxStuckUs) {
        return;
    }
    Line()
        .add("iwn: transmit stuck, ")
        .dec(tx_queued_ - tx_held_)
        .add(" frames waiting since ")
        .dec((now - tx_progress_us_) / 1000)
        .add(" ms")
        .queue();
    fail_card(now);
}

// iwn_notif_intr: the buffers the card closed since the last look, as the
// RX status page counts them, at most kEventsPerPoll a tick. The write
// pointer then gives the card the drained buffers back. False when the
// card was stopped.
bool Iwn4965::process_rx(u64 now) {
    const u32 closed = rx_status_->closed_count & 0xFFF;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (closed >= iwn::kRxRingCount) {
        Line().add("iwn: RX count out of range, ").dec(closed).queue();
        fail_card(now);
        return false;
    }
    u32 handled = 0;
    while (rx_cur_ != closed && handled < kEventsPerPoll) {
        const u8* const buffer = rx_buffers_ + u64{rx_cur_} * iwn::kRbufSize;
        iwn::RxEvent event{};
        if (iwn::parse_rx_buffer(buffer, iwn::kRbufSize, event)) {
            handle_event(event, now);
        } else {
            ++rx_bad_;
            if (kTrace && !rx_broken_) {
                rx_broken_ = true;
                Line()
                    .add("iwn: RX buffer ")
                    .dec(rx_cur_)
                    .add(" too long, word ")
                    .hex(load_le32(buffer))
                    .queue();
            }
        }
        rx_cur_ = (rx_cur_ + 1) % iwn::kRxRingCount;
        ++handled;
        if (step_ == Step::Restart || step_ == Step::Failed || step_ == Step::SwitchedOff) {
            return false;
        }
    }
    if (handled != 0) {
        write(iwn::kFhRxWptr, iwn::rx_write_pointer(rx_cur_));
    }
    return true;
}

RadioState Iwn4965::service(u64 now) {
    switch (step_) {
    case Step::Idle:
        if (state_ == RadioState::Starting) {
            tries_ = 1;
            begin_bringup(now);
        }
        return state_;
    case Step::SwitchedOff:
        poll_switch(now);
        return state_;
    case Step::Restart:
        if (now >= restart_at_us_) {
            ++tries_;
            Line().add("iwn: restarting the card, try ").dec(tries_).queue();
            begin_bringup(now);
        }
        return state_;
    case Step::Failed:
        return state_;
    default:
        break;
    }

    ++step_ticks_;
    if (rings_up_ && (!check_interrupts(now) || !process_rx(now))) {
        return state_;
    }
    if (now >= next_switch_poll_us_) {
        next_switch_poll_us_ = now + kSwitchPollUs;
        if (step_ != Step::Prepare && (read(iwn::kGpCntrl) & iwn::kGpCntrlRfkill) == 0) {
            switch_off(now);
            return state_;
        }
    }
    if (radio_disabled_) {
        radio_disabled_ = false;
        if ((read(iwn::kGpCntrl) & iwn::kGpCntrlRfkill) == 0) {
            switch_off(now);
        } else {
            Line().add("iwn: card turned its radio off").queue();
            fail_card(now);
        }
        return state_;
    }
    run_step(now);
    if (step_ == Step::Configure || step_ == Step::Ready) {
        run_commands(now);
    }
    return state_;
}

// The trace kernel times each call and reports the longest once a minute.
RadioState Iwn4965::service_entry(void* ctx) {
    Iwn4965& self = *static_cast<Iwn4965*>(ctx);
    if (!self.attached_ || self.dma_phys_ == 0) {
        return self.state_;
    }
    const u64 from = clock_us();
    const RadioState state = self.service(from);
    if constexpr (kTrace) {
        const u64 to = clock_us();
        if (to - from > self.longest_service_us_) {
            self.longest_service_us_ = to - from;
        }
        if (self.next_report_us_ == 0) {
            self.next_report_us_ = to + kReportUs;
        } else if (to >= self.next_report_us_) {
            self.next_report_us_ = to + kReportUs;
            self.log_report();
        }
    }
    return state;
}

// The trace kernel's report of the minute: the counts since the card was
// found, and the bytes of the frames heard and sent this minute; while
// associated, the receiver calibration as it stands.
void Iwn4965::log_report() {
    Line()
        .add("iwn: ")
        .add(step_name(static_cast<u32>(step_)))
        .add(", temperature ")
        .sdec(temperature_c_)
        .add(" C, longest service ")
        .dec(longest_service_us_)
        .add(" us, ")
        .dec(rx_events_)
        .add(" events, ")
        .dec(rx_bad_)
        .add(" bad, ")
        .dec(rx_frames_)
        .add(" frames, ")
        .dec(rx_dropped_)
        .add(" dropped, ")
        .dec(rx_damaged_)
        .add(" damaged, ")
        .dec(rx_errors_)
        .add(" malformed, ")
        .dec(rx_bytes_)
        .add(" bytes in the minute")
        .queue();
    Line()
        .add("iwn: link ")
        .add(link_name(static_cast<u32>(link_)))
        .add(", ")
        .dec(tx_frames_)
        .add(" frames sent, ")
        .dec(tx_failed_)
        .add(" failed, ")
        .dec(tx_refused_)
        .add(" refused, ")
        .dec(tx_stray_)
        .add(" stray reports, ")
        .dec(tx_queued_)
        .add(" waiting, ")
        .dec(tx_bytes_)
        .add(" bytes in the minute")
        .queue();
    if (link_ == Link::Associated) {
        iwn::SensitivityCmd table{};
        sensitivity_.table(table);
        Line()
            .add("iwn: beacon ")
            .sdec(beacon_dbm_)
            .add(" dBm, noise ")
            .sdec(noise_dbm_)
            .add(" dBm, ")
            .add(sensitivity_.state() == iwn::kCalibStateRun ? "chains " : "collecting, chains ")
            .hex(sensitivity_.chainmask())
            .add(", sensitivity ")
            .dec(table.corr_ofdm_x1)
            .add(' ')
            .dec(table.corr_ofdm_mrc_x1)
            .add(' ')
            .dec(table.corr_ofdm_x4)
            .add(' ')
            .dec(table.corr_ofdm_mrc_x4)
            .add(' ')
            .dec(table.corr_cck_x4)
            .add(' ')
            .dec(table.corr_cck_mrc_x4)
            .add(' ')
            .dec(table.energy_cck)
            .add(", ")
            .dec(sensitivity_changes_)
            .add(" changes")
            .queue();
    }
    longest_service_us_ = 0;
    rx_bytes_ = 0;
    tx_bytes_ = 0;
    sensitivity_changes_ = 0;
}

bool Iwn4965::busy_entry(void* ctx) {
    const Iwn4965& self = *static_cast<const Iwn4965*>(ctx);
    return self.step_ == Step::Ready && (self.scan_active_ || self.link_busy());
}

bool Iwn4965::scan_entry(void* ctx, const net::wifi::Ssid* ssid) {
    return static_cast<Iwn4965*>(ctx)->scan(ssid, clock_us());
}

bool Iwn4965::join_entry(void* ctx, const net::wifi::JoinParams& params) {
    return static_cast<Iwn4965*>(ctx)->join(params, clock_us());
}

bool Iwn4965::associate_entry(void* ctx, const net::wifi::JoinParams& params) {
    return static_cast<Iwn4965*>(ctx)->associate(params, clock_us());
}

bool Iwn4965::leave_entry(void* ctx) {
    return static_cast<Iwn4965*>(ctx)->leave(clock_us());
}

bool Iwn4965::send_entry(void* ctx, const u8* frame, u32 bytes) {
    return static_cast<Iwn4965*>(ctx)->send(frame, bytes, clock_us());
}

// A frame larger than capacity is not copied; its length tells the
// station so.
u32 Iwn4965::receive_entry(void* ctx, u8* out, u32 capacity, net::wifi::RxInfo& info) {
    Iwn4965& self = *static_cast<Iwn4965*>(ctx);
    if (self.frame_count_ == 0) {
        return 0;
    }
    const u32 slot = self.frame_head_;
    const RxFrame& meta = self.frame_meta_[slot];
    const u32 bytes = meta.bytes;
    if (out != nullptr && bytes <= capacity) {
        std::memcpy(out, self.frames_ + u64{slot} * kFrameSlotBytes, bytes);
    }
    info.signal_dbm = meta.signal_dbm;
    info.channel = meta.channel;
    self.frame_head_ = (slot + 1) % kFrameSlots;
    --self.frame_count_;
    return bytes;
}

u32 Iwn4965::missed_beacons_entry(void* ctx) {
    const Iwn4965& self = *static_cast<const Iwn4965*>(ctx);
    return self.link_ == Link::Associated ? self.missed_beacons_ : 0;
}

}
