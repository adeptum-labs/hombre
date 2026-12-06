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

// EHCI 1.0 queue elements: the transfer descriptor, the queue head whose
// first 48 bytes hold the transfer overlay, the token fields both use, and
// the split of a transfer into a qTD chain. The chain is plain data so it
// can be checked without memory; the driver later turns each plan entry
// into the five page pointers of a qTD.

namespace hombre {

struct alignas(32) Qtd {
    u32 next;
    u32 alt_next;
    u32 token;
    u32 buffer[5];
};

static_assert(sizeof(Qtd) == 32);
static_assert(alignof(Qtd) == 32);
static_assert(__builtin_offsetof(Qtd, token) == 8);
static_assert(__builtin_offsetof(Qtd, buffer) == 12);

struct Qh {
    u32 horizontal;
    u32 characteristics;
    u32 capabilities;
    u32 current;
    u32 next;
    u32 alt_next;
    u32 token;
    u32 buffer[5];
};

static_assert(sizeof(Qh) == 48);
static_assert(__builtin_offsetof(Qh, current) == 12);
static_assert(__builtin_offsetof(Qh, next) == 16);
static_assert(__builtin_offsetof(Qh, token) == 24);
static_assert(__builtin_offsetof(Qh, buffer) == 28);

// A queue head is 48 bytes but must start on a 32 byte boundary, so it is
// placed in aligned storage rather than given an alignment of its own.
inline constexpr usize kQueueHeadAlignment = 32;

inline constexpr u32 kQtdActive = 1u << 7;
inline constexpr u32 kQtdHalted = 1u << 6;
inline constexpr u32 kQtdDataBufferError = 1u << 5;
inline constexpr u32 kQtdBabble = 1u << 4;
inline constexpr u32 kQtdTransactionError = 1u << 3;
inline constexpr u32 kQtdMissedMicroFrame = 1u << 2;
inline constexpr u32 kQtdPidShift = 8;
inline constexpr u32 kQtdPidMask = 0x3u;
inline constexpr u32 kQtdCerrShift = 10;
inline constexpr u32 kQtdCerrMask = 0x3u;
inline constexpr u32 kQtdCurrentPageShift = 12;
inline constexpr u32 kQtdIoc = 1u << 15;
inline constexpr u32 kQtdTotalBytesShift = 16;
inline constexpr u32 kQtdTotalBytesMask = 0x7FFFu;
inline constexpr u32 kQtdDataToggle = 1u << 31;

enum class Pid : u8 {
    Out = 0,
    In = 1,
    Setup = 2,
};

constexpr u32 make_qtd_token(Pid pid, u32 bytes, bool toggle, u32 cerr = 3) {
    return kQtdActive | (static_cast<u32>(pid) << kQtdPidShift) |
           ((cerr & kQtdCerrMask) << kQtdCerrShift) | kQtdIoc |
           ((bytes & kQtdTotalBytesMask) << kQtdTotalBytesShift) |
           (toggle ? kQtdDataToggle : 0);
}

constexpr bool qtd_active(u32 token) {
    return (token & kQtdActive) != 0;
}

constexpr bool qtd_halted(u32 token) {
    return (token & kQtdHalted) != 0;
}

constexpr bool qtd_data_buffer_error(u32 token) {
    return (token & kQtdDataBufferError) != 0;
}

constexpr bool qtd_babble(u32 token) {
    return (token & kQtdBabble) != 0;
}

constexpr bool qtd_transaction_error(u32 token) {
    return (token & kQtdTransactionError) != 0;
}

constexpr bool qtd_missed_micro_frame(u32 token) {
    return (token & kQtdMissedMicroFrame) != 0;
}

constexpr Pid qtd_pid(u32 token) {
    return static_cast<Pid>((token >> kQtdPidShift) & kQtdPidMask);
}

constexpr u32 qtd_cerr(u32 token) {
    return (token >> kQtdCerrShift) & kQtdCerrMask;
}

constexpr u32 qtd_current_page(u32 token) {
    return (token >> kQtdCurrentPageShift) & 0x7u;
}

constexpr bool qtd_ioc(u32 token) {
    return (token & kQtdIoc) != 0;
}

constexpr u32 qtd_total_bytes(u32 token) {
    return (token >> kQtdTotalBytesShift) & kQtdTotalBytesMask;
}

constexpr bool qtd_data_toggle(u32 token) {
    return (token & kQtdDataToggle) != 0;
}

struct QtdPlan {
    u64 phys;
    u32 bytes;
    bool toggle;
};

inline constexpr u32 kQtdPageBytes = 4096;
inline constexpr u32 kQtdMaxBytes = 5 * kQtdPageBytes;

// Splits a transfer at page boundaries and packet boundaries: a qTD holds
// at most five pages minus the offset of its first byte, and every qTD but
// the last ends on a max_packet multiple so no short packet ends the
// transfer early. The toggle of each qTD follows from the packets the
// earlier ones carry. Returns the number of plans written; 0 when the
// arguments are unusable or the array is too small.
inline usize build_qtd_chain(u64 phys, u32 length, Pid pid, bool toggle, u16 max_packet,
                             QtdPlan* plan, usize capacity) {
    if (plan == nullptr || length == 0 || max_packet == 0 ||
        (pid == Pid::Setup && length != 8)) {
        return 0;
    }
    usize count = 0;
    u64 at = phys;
    u32 left = length;
    bool dt = toggle;
    while (left != 0) {
        if (count == capacity) {
            return 0;
        }
        const u32 span = kQtdMaxBytes - static_cast<u32>(at & (kQtdPageBytes - 1));
        u32 bytes = left < span ? left : span;
        if (left > span) {
            bytes -= bytes % max_packet;
            if (bytes == 0) {
                return 0;
            }
        }
        if (at > ~static_cast<u64>(0) - bytes) {
            return 0;
        }
        plan[count] = QtdPlan{at, bytes, dt};
        ++count;
        at += bytes;
        left -= bytes;
        const bool packets_odd = ((bytes / max_packet) & 1u) != 0;
        dt = dt != packets_odd;
    }
    return count;
}

}
