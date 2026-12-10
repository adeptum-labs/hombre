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

// The virtio-net device's own facts: its PCI ids, feature and status bits,
// queue numbers, configuration offsets and buffer layout. None of it touches
// hardware, so it runs the same on the host and in the kernel.

namespace hombre::net {

inline constexpr u16 kVirtioNetModernDevice = 0x1041;
inline constexpr u16 kVirtioNetTransitionalDevice = 0x1000;
inline constexpr u64 kVirtioNetFeatureMac = 1ull << 5;
inline constexpr u64 kVirtioNetFeatureStatus = 1ull << 16;
inline constexpr u16 kVirtioNetStatusLinkUp = 1;
inline constexpr u16 kVirtioNetRxQueue = 0, kVirtioNetTxQueue = 1;
inline constexpr u32 kVirtioNetConfigMac = 0, kVirtioNetConfigStatus = 6;
inline constexpr u32 kVirtioNetBufferBytes = 2048;
inline constexpr u16 kVirtioNetQueueLimit = 64;

// struct virtio_net_hdr, which begins every receive and transmit buffer.
struct VirtioNetHeader {
    u8 flags;
    u8 gso_type;
    u16 hdr_len;
    u16 gso_size;
    u16 csum_start;
    u16 csum_offset;
    u16 num_buffers;
};

static_assert(sizeof(VirtioNetHeader) == 12);
static_assert(sizeof(VirtioNetHeader) + kMaxFrameBytes <= kVirtioNetBufferBytes);

// The frame in a used receive buffer of used_len bytes: false below
// header + 14 or above header + kMaxFrameBytes or kVirtioNetBufferBytes.
constexpr bool virtio_net_rx_frame(u32 used_len, u32& frame_bytes) {
    constexpr u32 header_bytes = sizeof(VirtioNetHeader);
    constexpr u32 ethernet_header_bytes = 14;
    if (used_len < header_bytes + ethernet_header_bytes ||
        used_len > header_bytes + kMaxFrameBytes || used_len > kVirtioNetBufferBytes) {
        return false;
    }
    frame_bytes = used_len - header_bytes;
    return true;
}

}