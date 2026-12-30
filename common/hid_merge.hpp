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

namespace hombre::hid {

inline constexpr u32 kMergeSources = 40;
inline constexpr u32 kPs2Source = 0;
// The dev link's source, past the 32 sources xHCI controllers use.
inline constexpr u32 kLinkSource = 33;
static_assert(kLinkSource < kMergeSources);

// What several boot keyboards hold together, each source's latest report
// kept apart so that one keyboard letting go does not lift another's keys.
class KeyboardMerge {
public:
    constexpr KeyboardMerge() = default;

    // Keeps `report` as what `source` holds now; writes what all sources hold together.
    constexpr void update(u32 source, const u8 report[8], u8 out[8]) {
        if (source >= kMergeSources || is_rollover(report)) {
            write(out);
            return;
        }
        for (u32 i = 0; i < 8; ++i) {
            reports_[source][i] = report[i];
        }
        reports_[source][1] = 0;
        write(out);
    }

    // The source left: its keys come up.
    constexpr void forget(u32 source, u8 out[8]) {
        if (source < kMergeSources) {
            for (u32 i = 0; i < 8; ++i) {
                reports_[source][i] = 0;
            }
        }
        write(out);
    }

    // Whether the source holds a modifier or a key.
    constexpr bool holds(u32 source) const {
        if (source >= kMergeSources) {
            return false;
        }
        for (u32 i = 0; i < 8; ++i) {
            if (reports_[source][i] != 0) {
                return true;
            }
        }
        return false;
    }

    // What all the sources hold together now.
    constexpr void held(u8 out[8]) const { write(out); }

    constexpr void clear() {
        for (u32 source = 0; source < kMergeSources; ++source) {
            for (u32 i = 0; i < 8; ++i) {
                reports_[source][i] = 0;
            }
        }
    }

private:
    static constexpr bool is_rollover(const u8 report[8]) {
        for (u32 i = 2; i < 8; ++i) {
            if (report[i] != 0x01) {
                return false;
            }
        }
        return true;
    }

    static constexpr bool contains(const u8 keys[6], u32 count, u8 key) {
        for (u32 i = 0; i < count; ++i) {
            if (keys[i] == key) {
                return true;
            }
        }
        return false;
    }

    constexpr void write(u8 out[8]) const {
        u8 keys[6] = {};
        u32 key_count = 0;
        bool overflow = false;
        u8 modifiers = 0;
        for (u32 source = 0; source < kMergeSources; ++source) {
            modifiers = static_cast<u8>(modifiers | reports_[source][0]);
            for (u32 i = 2; i < 8; ++i) {
                const u8 key = reports_[source][i];
                if (key < 4 || contains(keys, key_count, key)) {
                    continue;
                }
                if (key_count == 6) {
                    overflow = true;
                } else {
                    keys[key_count++] = key;
                }
            }
        }
        out[0] = modifiers;
        out[1] = 0;
        for (u32 i = 0; i < 6; ++i) {
            out[2 + i] = overflow ? 0x01 : keys[i];
        }
    }

    u8 reports_[kMergeSources][8] = {};
};

// What several mice hold together: buttons are ORed and the motion of the
// report that just arrived passes through.
class MouseMerge {
public:
    constexpr MouseMerge() = default;

    constexpr void update(u32 source, const u8 report[4], u8 out[4]) {
        if (source >= kMergeSources) {
            buttons(out);
            return;
        }
        const u8 motion[3] = {report[1], report[2], report[3]};
        for (u32 i = 0; i < 4; ++i) {
            reports_[source][i] = report[i];
        }
        buttons(out);
        out[1] = motion[0];
        out[2] = motion[1];
        out[3] = motion[2];
    }

    // Returns whether the source held a button.
    constexpr bool forget(u32 source, u8 out[4]) {
        bool held = false;
        if (source < kMergeSources) {
            held = reports_[source][0] != 0;
            for (u32 i = 0; i < 4; ++i) {
                reports_[source][i] = 0;
            }
        }
        buttons(out);
        return held;
    }

    // Whether the source holds a button.
    constexpr bool holds(u32 source) const {
        return source < kMergeSources && reports_[source][0] != 0;
    }

    constexpr void clear() {
        for (u32 source = 0; source < kMergeSources; ++source) {
            for (u32 i = 0; i < 4; ++i) {
                reports_[source][i] = 0;
            }
        }
    }

private:
    constexpr void buttons(u8 out[4]) const {
        u8 merged = 0;
        for (u32 source = 0; source < kMergeSources; ++source) {
            merged = static_cast<u8>(merged | reports_[source][0]);
        }
        out[0] = merged;
        out[1] = 0;
        out[2] = 0;
        out[3] = 0;
    }

    u8 reports_[kMergeSources][4] = {};
};

}
