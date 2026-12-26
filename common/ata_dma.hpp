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

#include "ata_pio.hpp"

// Reads by bus master DMA on one IDE channel: the controller puts the data
// in memory while the disk sends it, many times as fast as programmed I/O.
// The Bus of ata_pio.hpp has these as well:
//
//   u8 dma_read(u8 reg), void dma_write(u8 reg, u8 value)  the channel's bus
//                                                          master registers
//   void dma_table(u32 phys)                               where the
//                                                          descriptors are
//
// As the device's interrupt stays off, the end of a transfer is seen in the
// alternate status and in the engine's active bit.

namespace hombre {

inline constexpr u8 kDmaRegCommand = 0;
inline constexpr u8 kDmaRegStatus = 2;
inline constexpr u8 kDmaRegTable = 4;

inline constexpr u8 kDmaStart = 1u << 0;
inline constexpr u8 kDmaToMemory = 1u << 3;

inline constexpr u8 kDmaActive = 1u << 0;
inline constexpr u8 kDmaError = 1u << 1;
inline constexpr u8 kDmaInterrupt = 1u << 2;
inline constexpr u8 kDmaSimplex = 1u << 7;  // one channel at a time only

inline constexpr u8 kAtaCmdReadDma = 0xC8;
inline constexpr u8 kAtaCmdReadDmaExt = 0x25;
// The Error register: the data was damaged on the cable.
inline constexpr u8 kAtaErrorCrc = 1u << 7;

inline constexpr u32 kDmaEngineMs = 100;  // the last data reaches memory

// A stretch of memory the engine fills. It may not cross a 64 KiB boundary.
struct DmaDescriptor {
    u32 phys;
    u16 bytes;  // 0 for 64 KiB
    u16 flags;
};

inline constexpr u32 kDmaMostBytes = 65536;
inline constexpr u16 kDmaLast = 0x8000;

constexpr DmaDescriptor dma_descriptor(u32 phys, u32 bytes) {
    return DmaDescriptor{phys, static_cast<u16>(bytes), kDmaLast};
}

// DiskError: the disk could not read a sector. Broken: the transfer itself
// went wrong, so DMA is not to be trusted there, but the channel works.
// Timeout: the channel is lost.
enum class AtaDmaResult : u8 { Ok, DiskError, Broken, Timeout };

// Reads `sectors` logical sectors, 1 to 255, with one command to the memory
// that the descriptors at `table_phys` name.
template <typename Bus>
AtaDmaResult ata_read_dma(Bus& bus, const AtaTarget& target, u64 lba, u8 sectors,
                          u32 table_phys) {
    const bool short_address = ata_lba28_fits(lba + sectors - 1);
    if (!short_address && !target.lba48) {
        return AtaDmaResult::DiskError;
    }
    const auto stop = [&bus] {
        bus.dma_write(kDmaRegCommand, 0);
        const u8 status = bus.dma_read(kDmaRegStatus);
        // The two bits clear when written as 1; the others are kept.
        bus.dma_write(kDmaRegStatus, static_cast<u8>(status | kDmaError | kDmaInterrupt));
        return status;
    };
    const auto recover = [&bus] {
        return ata_reset_channel(bus) ? AtaDmaResult::Broken : AtaDmaResult::Timeout;
    };
    (void)stop();
    bus.dma_table(table_phys);
    bus.dma_write(kDmaRegCommand, kDmaToMemory);

    AtaTaskFile file = ata_task_file(target.device, lba, false, sectors);
    file.command = short_address ? kAtaCmdReadDma : kAtaCmdReadDmaExt;
    if (!ata_detail::issue(bus, file)) {
        return AtaDmaResult::Timeout;
    }
    bus.dma_write(kDmaRegCommand, kDmaToMemory | kDmaStart);
    ata_detail::settle(bus);
    if (!ata_detail::wait_idle(bus)) {
        (void)stop();
        return recover();
    }
    const u8 ended = bus.read(kAtaRegStatus);
    if ((ended & (kAtaStatusErr | kAtaStatusDf)) != 0) {
        const u8 error = bus.read(kAtaRegError);
        (void)stop();
        return (error & kAtaErrorCrc) != 0 ? AtaDmaResult::Broken : AtaDmaResult::DiskError;
    }
    // The disk is done; the engine may have the last of the data left.
    const bool done = bus.wait(
        [&bus] { return (bus.dma_read(kDmaRegStatus) & kDmaActive) == 0; }, kDmaEngineMs);
    const u8 engine = stop();
    return done && (engine & kDmaError) == 0 ? AtaDmaResult::Ok : AtaDmaResult::Broken;
}

}
