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

#include "net_types.hpp"

namespace hombre::net {

// The card driver's three entry points are polled from the timer interrupt:
// they never wait, never allocate from the heap and take no lock, and work
// with the card's interrupts off (PCI INTx disabled or masked), so a panic
// can still send through them. Init and quiesce instead wait with io_wait.
struct NetDevice {
    void* ctx = nullptr;
    LinkKind kind = LinkKind::Wired;
    const char* name = "";  // "virtio-net", "BCM5787M"
    u8 mac[kMacBytes]{};
    // Copies one frame (destination address first, no FCS, at most kMaxFrameBytes)
    // to the card. False when the card has no room now.
    bool (*transmit)(void* ctx, const u8* frame, u32 bytes) = nullptr;
    // Copies the next received frame into out and returns its length; 0 when none
    // waits. A frame longer than capacity is dropped.
    u32 (*receive)(void* ctx, u8* out, u32 capacity) = nullptr;
    // Takes sent buffers back, refills the receive ring, reports the link.
    LinkStatus (*service)(void* ctx) = nullptr;
};

}
