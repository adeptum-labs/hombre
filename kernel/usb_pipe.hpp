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

#include "../common/types.hpp"
#include "../common/usb_desc.hpp"

namespace hombre {

// How one transfer on a pipe ended.
enum class UsbXfer : u8 {
    Ok,      // done; fewer bytes than asked for is still Ok
    Stall,   // the endpoint answered STALL and is halted until cleared
    Error,   // any other failure; the host side of the endpoint is reset
    Timeout, // no answer in time; the transfer is cancelled
    Stuck    // could not be cancelled: the buffer may still be written
};

// The endpoints of one configured USB mass storage interface, whatever host
// controller it sits behind. The controller driver fills one in for each
// device it configured, with the device already set to the configuration
// and its bulk endpoints ready. Every call waits for its transfer, with a
// deadline, and may be made from task context with interrupts on; calls on
// one pipe must not overlap.
struct UsbPipe {
    void* ctx = nullptr;
    // Which of the devices that ctx has stood for this pipe reaches.
    u32 generation = 0;

    // A control transfer on the default endpoint. `data` is ordinary memory
    // of at least setup.length bytes, copied through the controller's own
    // buffer; at most kUsbControlMaxBytes.
    UsbXfer (*control)(void* ctx, u32 generation, const SetupPacket& setup, u8* data, u32& transferred) = nullptr;

    // A bulk transfer of `length` bytes at physical address `phys`, which
    // must be contiguous and lie below dma_limit. `in` picks the bulk IN
    // endpoint, otherwise the bulk OUT one.
    UsbXfer (*bulk)(void* ctx, u32 generation, bool in, u64 phys, u32 length, u32& transferred) = nullptr;

    // Clears a halt on the endpoint with that address, on the host side
    // (which also restarts its data toggle or sequence number) and with
    // CLEAR_FEATURE(ENDPOINT_HALT) on the device. True when both took.
    bool (*clear_halt)(void* ctx, u32 generation, u8 endpoint) = nullptr;

    // Sets how long each later bulk transfer is waited for before it is
    // cancelled and reported as a Timeout: kUsbBulkTimeoutUs until set.
    void (*set_bulk_timeout)(void* ctx, u32 generation, u64 timeout_us) = nullptr;

    // Buffers for bulk must end at or below this physical address.
    u64 dma_limit = 0;
    // The largest bulk transfer one call takes.
    u32 max_bulk = 0;

    u16 vendor = 0;
    u16 product = 0;
    u8 interface_number = 0;
    u8 bulk_in = 0;  // endpoint addresses, IN with bit 7 set
    u8 bulk_out = 0;
    u8 max_lun = 0;
    // Names the controller in the log, "xhci" for example.
    const char* host = nullptr;
};

inline constexpr u32 kUsbControlMaxBytes = 512;

// A bulk transfer of a mass storage device may wait for the medium: a write
// that the stick's controller has to erase blocks for, or a slow card
// reader. Five seconds covers those and still lets a dead device be given
// up on.
inline constexpr u64 kUsbBulkTimeoutUs = 5000000;

}
