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

#include "../types.hpp"
#include "cpu.hpp"
#include "decode.hpp"
#include "pace.hpp"
#include "timing.hpp"

// One instruction's clock cycles and chip bus accesses as packed lanes, for the Jit
// to sum over a translated block.

namespace hombre::m68k {

namespace detail {

constexpr u64 add_lane(u64 a, u64 b, u64 field, u32 shift) {
    const u64 limit = field >> shift;
    const u64 sum = ((a & field) >> shift) + ((b & field) >> shift);
    return (sum > limit ? limit : sum) << shift;
}

inline bool absolute_off_bus(const Ea& ea, u32 address_mask) {
    if (ea.mode != Mode::AbsW && ea.mode != Mode::AbsL) {
        return false;
    }
    return !on_chip_bus(ea.value & address_mask);
}

}

// Adds two packed lane values, each lane saturating at its field.
constexpr u64 lanes_add(u64 a, u64 b) {
    return detail::add_lane(a, b, kLanePlain, 0) |
           detail::add_lane(a, b, kLaneStretch, 24) |
           detail::add_lane(a, b, kLaneChip, 48);
}

// The lanes of one instruction: its clock cycles, split into plain (never waits for the
// chip bus), stretch (68000 cycles that stall with the bus accesses of code in chip RAM)
// and the chip bus accesses it makes. code_chip says the instruction's code is on the chip
// bus (on_chip_bus of the block start); address_mask is the model's address mask (24 bits
// on a 68000), applied to absolute addresses before they are classified.
inline u64 insn_lanes(const Insn& in, CpuModel model, bool code_chip, u32 address_mask) {
    const u32 t = timing::cycles(in, model);
    if (!code_chip) {
        return lanes(t, 0, 0);
    }
    const timing::Accesses a = timing::accesses(in, model);
    const u32 off = (detail::absolute_off_bus(in.src, address_mask) ? u32{a.src} : 0u) +
                    (detail::absolute_off_bus(in.dst, address_mask) ? u32{a.dst} : 0u);
    if (model == CpuModel::M68000) {
        const u32 n = a.total() - off;
        const u32 plain = 4 * off < t ? 4 * off : t;
        const u32 stretch = t > plain + 4 * n ? t - plain - 4 * n : 0;
        return lanes(plain, stretch, n);
    }
    const u32 n = u32{a.src} + a.dst + a.stack - off;
    // What the tables give an access that hits the cache, which the bus time replaces.
    const u32 cached = (model == CpuModel::M68040 ? 1 : 3) * n;
    return lanes(t > cached ? t - cached : 0, 0, n);
}

}
