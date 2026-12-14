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

namespace hombre {

// The host can put another disk in a floppy drive under a running system. A
// drive's medium is told by a few of its sectors: the start, where a DMS
// archive has its header, an ADZ its gzip header and an ADF its boot block,
// the root block of an ADF, where its name and dates are, and the last
// sectors, where an ADZ's gzip trailer tells one archive from another. An
// ADZ has nothing at sectors 880 and 881 when its stream ends before them.
// Its gzip trailer, whose checksum tells two archives apart, lies within the
// last two sectors: the padding before a sector boundary is at most 511
// bytes.
inline constexpr u32 kMediumSlots = 7;

struct MediumSignature {
    u64 sectors = 0;
    u64 hash[kMediumSlots]{};

    bool operator==(const MediumSignature&) const = default;
};

// The sector a slot of the signature is made of, `sectors` for none.
constexpr u64 medium_sector(u32 slot, u64 sectors) {
    constexpr u64 kFromStart[] = {0, 1, 2, 880, 881};
    constexpr u32 kStarts = sizeof kFromStart / sizeof kFromStart[0];
    if (slot < kStarts) {
        return kFromStart[slot] < sectors ? kFromStart[slot] : sectors;
    }
    const u64 back = slot - kStarts + 1;
    return back <= sectors ? sectors - back : sectors;
}

inline u64 medium_hash(const u8* sector) {
    u64 hash = 0xCBF29CE484222325ull;
    for (u32 i = 0; i < 512; ++i) {
        hash = (hash ^ sector[i]) * 0x100000001B3ull;
    }
    return hash;
}

// `read` gives the bytes of a sector, or null when it cannot.
template <typename Read>
bool read_medium_signature(u64 sectors, Read read, MediumSignature& out) {
    MediumSignature found{sectors, {}};
    for (u32 slot = 0; slot < kMediumSlots; ++slot) {
        const u64 sector = medium_sector(slot, sectors);
        if (sector == sectors) {
            continue;
        }
        const u8* data = read(sector);
        if (data == nullptr) {
            return false;
        }
        found.hash[slot] = medium_hash(data);
    }
    out = found;
    return true;
}

// What a drive's medium was last seen to hold, kept up with the sectors
// written to it.
struct FloppyWatch {
    bool active = false;
    bool checked = false;  // the medium was looked at since the last recheck
    MediumSignature signature{};

    // Whether a write may go to the drive: not to another disk, which the
    // host may have put in since the drive was last looked at. `current`
    // reads the signature of what is in the drive now.
    template <typename Current>
    bool may_write(Current current) {
        if (!active || checked) {
            return true;
        }
        MediumSignature now{};
        checked = current(now) && now == signature;
        return checked;
    }

    void wrote(u64 sector, const u8* data) {
        for (u32 slot = 0; slot < kMediumSlots; ++slot) {
            if (sector < signature.sectors && medium_sector(slot, signature.sectors) == sector) {
                signature.hash[slot] = medium_hash(data);
            }
        }
    }

    // The next write looks at the medium again.
    void recheck() { checked = false; }
};

}
