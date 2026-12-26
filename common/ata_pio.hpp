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

#include "types.hpp"

// The ATA protocol by programmed I/O on one IDE channel: what sits at its two
// device positions, IDENTIFY DEVICE, the read of logical sectors in a row or
// the write of one a command with 28-bit or 48-bit addresses, and the cache flush. Nothing
// here touches hardware: the channel's registers come from a Bus, which has
//
//   u8 read(u8 reg), void write(u8 reg, u8 value)  the command block
//   u8 alt_status(), void control(u8 value)        the control block
//   void read_data(void* to, u32 words)            from the data register
//   void write_data(const void* from, u32 words)   to the data register
//   bool wait(Done done, u32 ms)                   true once done() holds,
//                                                  false once ms have passed
//   void hold_us(u32 us)                           waits at least us
//
// The devices' interrupt stays off (nIEN): every wait looks at the alternate
// status, and the status register is read once as a command ends, which
// clears the device's interrupt. One caller at a time per channel, as its two
// devices share the registers.

namespace hombre {

// Command block registers, from the command block's base port.
inline constexpr u8 kAtaRegData = 0;
inline constexpr u8 kAtaRegError = 1;
inline constexpr u8 kAtaRegSectorCount = 2;
inline constexpr u8 kAtaRegLbaLow = 3;
inline constexpr u8 kAtaRegLbaMid = 4;
inline constexpr u8 kAtaRegLbaHigh = 5;
inline constexpr u8 kAtaRegDevice = 6;
inline constexpr u8 kAtaRegStatus = 7;
inline constexpr u8 kAtaRegCommand = 7;

inline constexpr u8 kAtaStatusErr = 1u << 0;
inline constexpr u8 kAtaStatusDrq = 1u << 3;
inline constexpr u8 kAtaStatusDf = 1u << 5;
inline constexpr u8 kAtaStatusDrdy = 1u << 6;
inline constexpr u8 kAtaStatusBsy = 1u << 7;
// What a position without a device reads: a floating bus, or one pulled
// down on bit 7, as the ICH reads its SATA ports without a disk.
inline constexpr u8 kAtaStatusFloating = 0xFF;
inline constexpr u8 kAtaStatusPulledDown = 0x7F;

inline constexpr u8 kAtaControlNien = 1u << 1;
inline constexpr u8 kAtaControlSrst = 1u << 2;

// The Device register: the obsolete bits 7 and 5 set, as hosts write them.
inline constexpr u8 kAtaDeviceBase = 0xA0;
inline constexpr u8 kAtaDeviceLba = 1u << 6;
inline constexpr u8 kAtaDeviceOne = 1u << 4;

inline constexpr u8 kAtaCmdReadSectors = 0x20;
inline constexpr u8 kAtaCmdReadSectorsExt = 0x24;
inline constexpr u8 kAtaCmdWriteSectors = 0x30;
inline constexpr u8 kAtaCmdWriteSectorsExt = 0x34;
inline constexpr u8 kAtaCmdFlushCache = 0xE7;
inline constexpr u8 kAtaCmdFlushCacheExt = 0xEA;
inline constexpr u8 kAtaCmdIdentify = 0xEC;

inline constexpr u32 kAtaSectorBytes = 512;
inline constexpr u32 kAtaMaxSectorBytes = 4096;
inline constexpr u32 kAtaIdentifyWords = 256;
// CompactFlash cards answer IDENTIFY DEVICE with this word 0.
inline constexpr u16 kAtaCompactFlash = 0x848A;
// LBA28 commands go no further than sector 0x0FFFFFFE: some drives refuse
// one that reaches 0x0FFFFFFF.
inline constexpr u64 kAtaLba28Limit = 0x0FFFFFFF;

// How long to wait, in milliseconds unless named otherwise.
inline constexpr u32 kAtaReadyMs = 10000;    // a disk spinning up leaves BSY
inline constexpr u32 kAtaCommandMs = 30000;  // a disk may spin up or empty a large cache
// The firmware has had every disk spun up since power-on, so a position
// still busy this long at boot is passed over: an empty port that reads
// busy costs seconds, not minutes.
inline constexpr u32 kAtaProbeBusyMs = 3000;
inline constexpr u32 kAtaResetHoldUs = 10;      // SRST is held at least 5 us
inline constexpr u32 kAtaResetSettleUs = 2000;  // no status is read for 2 ms after SRST

// The parts of IDENTIFY DEVICE data the driver uses.
struct AtaIdentify {
    u64 sectors;        // logical sectors
    u32 sector_bytes;   // logical sector size
    bool lba48;         // 48-bit addresses
    bool dma;           // a DMA mode is set, by the firmware
    u8 flush_command;   // FLUSH CACHE, FLUSH CACHE EXT, or 0 without either
    char model[41];     // words 27 to 46, the padding trimmed
};

enum class AtaIdentifyError : u8 { Ok, NotAta, Checksum, NoLba, NoSectors, SectorSize };

namespace ata_detail {

// Words 83 and 106 mean something only with bit 14 set and bit 15 clear.
constexpr bool valid_word(u16 word) {
    return (word & 0xC000u) == 0x4000u;
}

// The bytes of the 256 words sum to 0 when word 255 carries a checksum.
constexpr bool checksum_ok(const u16* words) {
    u32 sum = 0;
    for (u32 i = 0; i < kAtaIdentifyWords; ++i) {
        sum += (words[i] & 0xFFu) + (words[i] >> 8);
    }
    return (sum & 0xFFu) == 0;
}

}

// True for a logical sector size one transfer can move through a page.
constexpr bool ata_sector_size_ok(u32 bytes) {
    return bytes >= kAtaSectorBytes && bytes <= kAtaMaxSectorBytes &&
           (bytes % kAtaSectorBytes) == 0;
}

// Fills `info` from IDENTIFY DEVICE data. Every field is filled whatever
// the result, the model first, so a skipped device can still be named.
constexpr AtaIdentifyError ata_parse_identify(const u16* words, AtaIdentify& info) {
    info = AtaIdentify{};
    for (u32 i = 0; i < 20; ++i) {
        info.model[i * 2] = static_cast<char>(words[27 + i] >> 8);
        info.model[i * 2 + 1] = static_cast<char>(words[27 + i] & 0xFFu);
    }
    for (u32 end = 40; end > 0 && (info.model[end - 1] == ' ' || info.model[end - 1] == '\0');
         --end) {
        info.model[end - 1] = '\0';
    }
    const u16 features = ata_detail::valid_word(words[83]) ? words[83] : 0;
    const u64 sectors28 = u64{words[60]} | (u64{words[61]} << 16);
    const u64 sectors48 = u64{words[100]} | (u64{words[101]} << 16) |
                          (u64{words[102]} << 32) | (u64{words[103]} << 48);
    info.lba48 = (features & (1u << 10)) != 0;
    info.sectors = info.lba48 && sectors48 != 0 ? sectors48 : sectors28;
    info.flush_command = (features & (1u << 12)) != 0 ? kAtaCmdFlushCache
                         : info.lba48 && (features & (1u << 13)) != 0 ? kAtaCmdFlushCacheExt
                                                                       : 0;
    // The mode selected is in the upper byte: Ultra DMA in word 88, which
    // bit 2 of word 53 says is valid, and multiword DMA in word 63.
    info.dma = (words[49] & (1u << 8)) != 0 &&
               (((words[53] & (1u << 2)) != 0 && (words[88] & 0x7F00u) != 0) ||
                (words[63] & 0x0700u) != 0);
    info.sector_bytes = kAtaSectorBytes;
    if (ata_detail::valid_word(words[106]) && (words[106] & (1u << 12)) != 0) {
        const u64 bytes = (u64{words[117]} | (u64{words[118]} << 16)) * 2;
        info.sector_bytes = bytes > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<u32>(bytes);
    }
    if ((words[0] & 0x8000u) != 0 && words[0] != kAtaCompactFlash) {
        return AtaIdentifyError::NotAta;
    }
    if ((words[255] & 0xFFu) == 0xA5u && !ata_detail::checksum_ok(words)) {
        return AtaIdentifyError::Checksum;
    }
    if ((words[49] & (1u << 9)) == 0) {
        return AtaIdentifyError::NoLba;
    }
    if (info.sectors == 0) {
        return AtaIdentifyError::NoSectors;
    }
    return ata_sector_size_ok(info.sector_bytes) ? AtaIdentifyError::Ok
                                                 : AtaIdentifyError::SectorSize;
}

// Where a 512-byte disk sector sits in the logical sector that holds it.
struct AtaSectorPlace {
    u64 logical;
    u32 offset;
};

constexpr AtaSectorPlace ata_sector_place(u64 sector, u32 sector_bytes) {
    const u32 per_logical = sector_bytes / kAtaSectorBytes;
    return AtaSectorPlace{sector / per_logical,
                          static_cast<u32>((sector % per_logical) * kAtaSectorBytes)};
}

// The disk's size in 512-byte sectors.
constexpr u64 ata_disk_sectors(u64 logical_sectors, u32 sector_bytes) {
    return logical_sectors * (sector_bytes / kAtaSectorBytes);
}

// The Device register selecting device 0 or 1.
constexpr u8 ata_device_bits(u8 device) {
    return static_cast<u8>(kAtaDeviceBase | (device != 0 ? kAtaDeviceOne : 0));
}

constexpr bool ata_lba28_fits(u64 lba) {
    return lba < kAtaLba28Limit;
}

struct AtaRegWrite {
    u8 reg;
    u8 value;
};

// The registers of a command on `sectors` logical sectors, 1 to 255: the Device register,
// written as the device is selected, then `count` writes in order, then the
// command.
struct AtaTaskFile {
    u8 device;
    u8 command;
    u32 count;
    AtaRegWrite writes[8];
};

// LBA28 where the sectors fit, else LBA48, whose registers keep the byte
// written before: the high bytes go first.
constexpr AtaTaskFile ata_task_file(u8 device, u64 lba, bool write, u8 sectors = 1) {
    AtaTaskFile file{};
    const auto put = [&file](u8 reg, u64 value) {
        file.writes[file.count++] = AtaRegWrite{reg, static_cast<u8>(value)};
    };
    if (ata_lba28_fits(lba + sectors - 1)) {
        file.device = static_cast<u8>(ata_device_bits(device) | kAtaDeviceLba | ((lba >> 24) & 0x0Fu));
        file.command = write ? kAtaCmdWriteSectors : kAtaCmdReadSectors;
    } else {
        file.device = static_cast<u8>(ata_device_bits(device) | kAtaDeviceLba);
        file.command = write ? kAtaCmdWriteSectorsExt : kAtaCmdReadSectorsExt;
        put(kAtaRegSectorCount, 0);
        put(kAtaRegLbaLow, lba >> 24);
        put(kAtaRegLbaMid, lba >> 32);
        put(kAtaRegLbaHigh, lba >> 40);
    }
    put(kAtaRegSectorCount, sectors);
    put(kAtaRegLbaLow, lba);
    put(kAtaRegLbaMid, lba >> 8);
    put(kAtaRegLbaHigh, lba >> 16);
    return file;
}

// What a device that aborted IDENTIFY DEVICE leaves in LBA mid and high.
enum class AtaSignature : u8 { Ata, Atapi, Other };

constexpr AtaSignature ata_classify_signature(u8 lba_mid, u8 lba_high) {
    if (lba_mid == 0x14 && lba_high == 0xEB) {
        return AtaSignature::Atapi;
    }
    return lba_mid == 0 && lba_high == 0 ? AtaSignature::Ata : AtaSignature::Other;
}

enum class AtaResult : u8 { Ok, Error, Timeout };
// Busy: still busy after kAtaProbeBusyMs. Stuck: holds DRQ from a transfer
// cut short, which only a reset ends.
enum class AtaPresence : u8 { Absent, Present, Busy, Stuck };
enum class AtaFound : u8 { Ata, Atapi, Absent, Failed, Timeout };

// The disk a command goes to.
struct AtaTarget {
    u8 device;         // 0 or 1
    bool lba48;        // takes 48-bit addresses
    u32 sector_words;  // words in one logical sector
};

struct AtaProbe {
    AtaPresence device[2];
    bool reset;  // a device held DRQ, so the channel was reset
};

namespace ata_detail {

constexpr bool empty_bus(u8 status) {
    return status == kAtaStatusFloating || status == kAtaStatusPulledDown;
}

// A device may take 400 ns to show the status of a command or a selection;
// four reads of the alternate status take longer. Returns the last.
template <typename Bus>
u8 settle(Bus& bus) {
    bus.alt_status();
    bus.alt_status();
    bus.alt_status();
    return bus.alt_status();
}

// Waits until BSY is clear or the bus reads as empty, leaving the last
// status in `status`. False once ms have passed.
template <typename Bus>
bool wait_not_busy(Bus& bus, u32 ms, u8& status) {
    return bus.wait(
        [&] {
            status = bus.alt_status();
            return (status & kAtaStatusBsy) == 0 || empty_bus(status);
        },
        ms);
}

template <typename Bus>
bool wait_idle(Bus& bus) {
    return bus.wait(
        [&] { return (bus.alt_status() & (kAtaStatusBsy | kAtaStatusDrq)) == 0; }, kAtaReadyMs);
}

// The device selection: BSY and DRQ clear on the device selected before,
// the Device register written, and both clear on the one selected now. The
// position selected before may hold no device, which reads as BSY or DRQ
// for good.
template <typename Bus>
bool select(Bus& bus, u8 device_register) {
    const auto idle_or_empty = [&] {
        const u8 status = bus.alt_status();
        return empty_bus(status) || (status & (kAtaStatusBsy | kAtaStatusDrq)) == 0;
    };
    if (!bus.wait(idle_or_empty, kAtaReadyMs)) {
        return false;
    }
    bus.write(kAtaRegDevice, device_register);
    settle(bus);
    return wait_idle(bus);
}

}

// Pulses SRST, which resets both devices of the channel and selects device
// 0, and waits for each to leave BSY. False when one stays busy.
template <typename Bus>
bool ata_reset_channel(Bus& bus) {
    bus.control(kAtaControlNien | kAtaControlSrst);
    bus.hold_us(kAtaResetHoldUs);
    bus.control(kAtaControlNien);
    bus.hold_us(kAtaResetSettleUs);
    u8 status = 0;
    if (!ata_detail::wait_not_busy(bus, kAtaReadyMs, status)) {
        return false;
    }
    bus.write(kAtaRegDevice, ata_device_bits(1));
    ata_detail::settle(bus);
    return ata_detail::wait_not_busy(bus, kAtaReadyMs, status);
}

namespace ata_detail {

// Ends a failed command. The status read clears the device's interrupt; a
// device still holding BSY or DRQ takes no other command until a reset, and
// Timeout says the reset did not bring the channel back.
template <typename Bus>
AtaResult fail(Bus& bus) {
    const u8 status = bus.read(kAtaRegStatus);
    if ((status & (kAtaStatusBsy | kAtaStatusDrq)) == 0) {
        return AtaResult::Error;
    }
    return ata_reset_channel(bus) ? AtaResult::Error : AtaResult::Timeout;
}

// Waits for the device to finish a command and checks how it ended.
template <typename Bus>
AtaResult end_command(Bus& bus) {
    settle(bus);
    u8 status = 0;
    if (!wait_not_busy(bus, kAtaCommandMs, status)) {
        return AtaResult::Timeout;
    }
    status = bus.read(kAtaRegStatus);
    if ((status & (kAtaStatusErr | kAtaStatusDf | kAtaStatusDrq)) == 0) {
        return AtaResult::Ok;
    }
    return fail(bus);
}

// Waits until the device asks for a data block or offers one.
template <typename Bus>
AtaResult await_block(Bus& bus) {
    settle(bus);
    u8 status = 0;
    if (!wait_not_busy(bus, kAtaCommandMs, status)) {
        return AtaResult::Timeout;
    }
    if ((status & (kAtaStatusErr | kAtaStatusDf)) != 0 || (status & kAtaStatusDrq) == 0) {
        return fail(bus);
    }
    return AtaResult::Ok;
}

// Selects the disk and issues a command.
template <typename Bus>
bool issue(Bus& bus, const AtaTaskFile& file) {
    if (!select(bus, file.device)) {
        return false;
    }
    for (u32 i = 0; i < file.count; ++i) {
        bus.write(file.writes[i].reg, file.writes[i].value);
    }
    bus.write(kAtaRegCommand, file.command);
    return true;
}

// Issues a command on logical sectors in a row and waits for the first data
// block.
template <typename Bus>
AtaResult start_sectors(Bus& bus, const AtaTarget& target, u64 lba, bool write, u8 sectors) {
    if (!ata_lba28_fits(lba + sectors - 1) && !target.lba48) {
        return AtaResult::Error;
    }
    return issue(bus, ata_task_file(target.device, lba, write, sectors)) ? await_block(bus)
                                                                         : AtaResult::Timeout;
}

// Whether the registers keep what is written to them, as they do where a
// device answers; an empty position reads back 0xFF, 0x7F or 0.
template <typename Bus>
bool registers_hold(Bus& bus) {
    bus.write(kAtaRegSectorCount, 0x55);
    bus.write(kAtaRegLbaLow, 0xAA);
    bus.write(kAtaRegSectorCount, 0xAA);
    bus.write(kAtaRegLbaLow, 0x55);
    bus.write(kAtaRegSectorCount, 0x55);
    bus.write(kAtaRegLbaLow, 0xAA);
    return bus.read(kAtaRegSectorCount) == 0x55 && bus.read(kAtaRegLbaLow) == 0xAA;
}

// Looks at one device position without a command. A selection written while
// the other device is busy is ignored, so it is written again once BSY
// clears.
template <typename Bus>
AtaPresence probe_device(Bus& bus, u8 device) {
    u8 status = 0;
    for (u32 look = 0; look < 2; ++look) {
        bus.write(kAtaRegDevice, ata_device_bits(device));
        status = settle(bus);
        if (empty_bus(status)) {
            return AtaPresence::Absent;
        }
        if ((status & kAtaStatusBsy) == 0) {
            break;
        }
        if (!wait_not_busy(bus, kAtaProbeBusyMs, status)) {
            return AtaPresence::Busy;
        }
    }
    if ((status & kAtaStatusBsy) != 0) {
        return AtaPresence::Busy;
    }
    if ((status & kAtaStatusDrq) != 0) {
        return AtaPresence::Stuck;
    }
    return registers_hold(bus) ? AtaPresence::Present : AtaPresence::Absent;
}

}

// Turns the devices' interrupt off and finds what sits at both positions,
// resetting the channel once when a device holds DRQ.
template <typename Bus>
AtaProbe ata_probe_channel(Bus& bus) {
    bus.control(kAtaControlNien);
    AtaProbe probe{{ata_detail::probe_device(bus, 0), ata_detail::probe_device(bus, 1)}, false};
    if (probe.device[0] != AtaPresence::Stuck && probe.device[1] != AtaPresence::Stuck) {
        return probe;
    }
    probe.reset = true;
    if (ata_reset_channel(bus)) {
        probe.device[0] = ata_detail::probe_device(bus, 0);
        probe.device[1] = ata_detail::probe_device(bus, 1);
    }
    return probe;
}

// IDENTIFY DEVICE into `words`. An ATAPI device aborts it and leaves its
// signature; a missing device 1 runs nothing, and device 0 answers for it
// with status 0.
template <typename Bus>
AtaFound ata_identify(Bus& bus, u8 device, u16* words) {
    if (!ata_detail::select(bus, ata_device_bits(device))) {
        return AtaFound::Timeout;
    }
    bus.write(kAtaRegCommand, kAtaCmdIdentify);
    u8 status = ata_detail::settle(bus);
    if (status == 0 || ata_detail::empty_bus(status)) {
        return AtaFound::Absent;
    }
    if (!ata_detail::wait_not_busy(bus, kAtaReadyMs, status)) {
        return AtaFound::Timeout;
    }
    if ((status & (kAtaStatusErr | kAtaStatusDf)) != 0 || (status & kAtaStatusDrq) == 0) {
        const u8 lba_mid = bus.read(kAtaRegLbaMid);
        const u8 lba_high = bus.read(kAtaRegLbaHigh);
        if (ata_detail::fail(bus) == AtaResult::Timeout) {
            return AtaFound::Timeout;
        }
        return ata_classify_signature(lba_mid, lba_high) == AtaSignature::Atapi
                   ? AtaFound::Atapi
                   : AtaFound::Failed;
    }
    bus.read_data(words, kAtaIdentifyWords);
    switch (ata_detail::end_command(bus)) {
    case AtaResult::Ok: return AtaFound::Ata;
    case AtaResult::Error: return AtaFound::Failed;
    case AtaResult::Timeout: return AtaFound::Timeout;
    }
    return AtaFound::Failed;
}

// Reads `sectors` logical sectors, 1 to 255, with one command. The device
// offers them one block at a time.
template <typename Bus>
AtaResult ata_read_sectors(Bus& bus, const AtaTarget& target, u64 lba, u8 sectors, void* to) {
    u8* out = static_cast<u8*>(to);
    AtaResult ready = ata_detail::start_sectors(bus, target, lba, false, sectors);
    for (u32 left = sectors; ready == AtaResult::Ok; ready = ata_detail::await_block(bus)) {
        bus.read_data(out, target.sector_words);
        out += static_cast<usize>(target.sector_words) * 2;
        if (--left == 0) {
            return ata_detail::end_command(bus);
        }
    }
    return ready;
}

template <typename Bus>
AtaResult ata_read_sector(Bus& bus, const AtaTarget& target, u64 lba, void* to) {
    return ata_read_sectors(bus, target, lba, 1, to);
}

template <typename Bus>
AtaResult ata_write_sector(Bus& bus, const AtaTarget& target, u64 lba, const void* from) {
    const AtaResult started = ata_detail::start_sectors(bus, target, lba, true, 1);
    if (started != AtaResult::Ok) {
        return started;
    }
    bus.write_data(from, target.sector_words);
    return ata_detail::end_command(bus);
}

// Puts the device's write cache on the medium; `command` is
// AtaIdentify::flush_command, and 0 needs nothing.
template <typename Bus>
AtaResult ata_flush(Bus& bus, u8 device, u8 command) {
    if (command == 0) {
        return AtaResult::Ok;
    }
    if (!ata_detail::select(bus, static_cast<u8>(ata_device_bits(device) | kAtaDeviceLba))) {
        return AtaResult::Timeout;
    }
    bus.write(kAtaRegCommand, command);
    return ata_detail::end_command(bus);
}

}
