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

// Finds regions and fields by name in the byte code of a DSDT, without
// running it: enough to know where a laptop's firmware keeps its own.
namespace hombre {

struct AmlRegion {
    bool found = false;
    u8 space = 0;  // 0 memory, 1 I/O ports, 3 embedded controller
    u64 address = 0;
};

inline constexpr u8 kAmlMemory = 0;
inline constexpr u8 kAmlPorts = 1;
inline constexpr u8 kAmlController = 3;

class AmlScan {
public:
    AmlScan(const u8* code, u32 bytes) : code_(code), bytes_(code != nullptr ? bytes : 0) {}

    // The operation region of that name, its address a plain number.
    AmlRegion region(const char* name) const {
        AmlRegion out{};
        for (u32 at = 0; at + 8 <= bytes_; ++at) {
            if (code_[at] != 0x5B || code_[at + 1] != 0x80 || !named(at + 2, name)) {
                continue;
            }
            u32 next = at + 7;
            u64 address = 0;
            if (number(next, address)) {
                return AmlRegion{true, code_[at + 6], address};
            }
        }
        return out;
    }

    // The byte offset in the region of a field of one whole byte; -1 for
    // none.
    i32 byte_field(const char* region, const char* name) const {
        for (u32 at = 0; at + 3 <= bytes_; ++at) {
            if (code_[at] != 0x5B || code_[at + 1] != 0x81) {
                continue;
            }
            u32 next = at + 2;
            u32 length = 0;
            if (!package_length(next, length) || length > bytes_ - (at + 2) ||
                !named(next, region)) {
                continue;
            }
            const i32 found = in_list(next + 5, at + 2 + length, name);
            if (found >= 0) {
                return found;
            }
        }
        return -1;
    }

    bool holds(const u8* wanted, u32 length) const {
        for (u32 at = 0; length <= bytes_ && at <= bytes_ - length; ++at) {
            if (__builtin_memcmp(code_ + at, wanted, length) == 0) {
                return true;
            }
        }
        return false;
    }

private:
    bool named(u32 at, const char* name) const {
        return at <= bytes_ && bytes_ - at >= 4 && __builtin_memcmp(code_ + at, name, 4) == 0;
    }

    bool number(u32 at, u64& out) const {
        if (at >= bytes_) {
            return false;
        }
        const u8 kind = code_[at];
        if (kind == 0x00 || kind == 0x01) {
            out = kind;
            return true;
        }
        const u32 size = kind == 0x0A ? 1 : kind == 0x0B ? 2 : kind == 0x0C ? 4 : 0;
        if (size == 0 || bytes_ - at <= size) {
            return false;
        }
        out = 0;
        for (u32 i = 0; i < size; ++i) {
            out |= u64{code_[at + 1 + i]} << (8 * i);
        }
        return true;
    }

    // Reads the length at `at`, which it moves past it.
    bool package_length(u32& at, u32& out) const {
        if (at >= bytes_) {
            return false;
        }
        const u8 lead = code_[at];
        const u32 more = lead >> 6;
        if (bytes_ - at <= more) {
            return false;
        }
        out = more == 0 ? lead & 0x3Fu : lead & 0x0Fu;
        for (u32 i = 0; i < more; ++i) {
            out |= u32{code_[at + 1 + i]} << (4 + 8 * i);
        }
        at += 1 + more;
        return true;
    }

    i32 in_list(u32 at, u32 end, const char* name) const {
        u64 bit = 0;
        while (at < end) {
            const u8 kind = code_[at];
            if (kind == 0x01) {
                at += 3;
                continue;
            }
            const bool gap = kind == 0x00;
            if (!gap && kind < 'A') {
                return -1;
            }
            const u32 name_at = at;
            at += gap ? 1 : 4;
            u32 bits = 0;
            if (!package_length(at, bits)) {
                return -1;
            }
            if (!gap && named(name_at, name)) {
                return bits == 8 && bit % 8 == 0 ? static_cast<i32>(bit / 8) : -1;
            }
            bit += bits;
        }
        return -1;
    }

    const u8* code_;
    u32 bytes_;
};

}
