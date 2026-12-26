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

#include <initializer_list>
#include <vector>

#include "m68k/decode.hpp"
#include "m68k/lanes.hpp"
#include "m68k/pace.hpp"
#include "m68k/timing.hpp"
#include "check.hpp"

using namespace hombre;
using namespace hombre::m68k;

namespace {

constexpr u32 kAt = 0x100;
constexpr u32 kMask68000 = 0xFFFFFF;
constexpr u32 kMask68020 = 0xFFFFFFFF;

Insn decoded(std::initializer_list<u16> words, CpuModel model) {
    std::vector<u8> bytes(kAt + 32, 0);
    u32 at = kAt;
    for (u16 word : words) {
        bytes[at++] = static_cast<u8>(word >> 8);
        bytes[at++] = static_cast<u8>(word);
    }
    const GuestMemory memory{bytes.data(), static_cast<u32>(bytes.size())};
    Insn in{};
    CHECK(decode(memory, kAt, in, model));
    return in;
}

void check_68000(std::initializer_list<u16> words, bool code_chip, u64 expected) {
    const Insn in = decoded(words, CpuModel::M68000);
    CHECK_EQ(insn_lanes(in, CpuModel::M68000, code_chip, kMask68000), expected);
}

void lanes_of_68000_instructions() {
    const Insn dbf = decoded({0x51CF, 0xFFFE}, CpuModel::M68000);  // dbf d7,*
    const u64 dbf_lanes = insn_lanes(dbf, CpuModel::M68000, true, kMask68000);
    CHECK_EQ(dbf_lanes, lanes(0, 2, 2));
    CHECK_EQ(fold_cycles(dbf_lanes, CpuModel::M68000, kBusFreeOne), u64{10});
    CHECK_EQ(fold_cycles(dbf_lanes, CpuModel::M68000, 436), u64{24});

    check_68000({0x3200}, true, lanes(0, 0, 1));     // move.w d0,d1
    check_68000({0x22D8}, true, lanes(0, 0, 5));     // move.l (a0)+,(a1)+
    // move.b $bfe001,d0, source off the chip bus
    check_68000({0x1039, 0x00BF, 0xE001}, true, lanes(4, 0, 3));
    // move.w #$1234,$dff180, custom registers on the chip bus
    check_68000({0x33FC, 0x1234, 0x00DF, 0xF180}, true, lanes(0, 0, 5));
    // move.w $f80000,d0, ROM off the chip bus
    check_68000({0x3039, 0x00F8, 0x0000}, true, lanes(4, 0, 3));
    check_68000({0xC0C1}, true, lanes(0, 66, 1));    // mulu.w d1,d0
    check_68000({0x51CF, 0xFFFE}, false, lanes(10, 0, 0));
    check_68000({0xA000}, true, lanes(0, 0, 0));     // a-line native
}

void lanes_of_68020_instructions() {
    const Insn dbf = decoded({0x51CF, 0xFFFE}, CpuModel::M68020);
    CHECK_EQ(insn_lanes(dbf, CpuModel::M68020, true, kMask68020), lanes(6, 0, 0));

    const Insn move_l = decoded({0x2010}, CpuModel::M68020);  // move.l (a0),d0
    const u64 raw = insn_lanes(move_l, CpuModel::M68020, true, kMask68020);
    CHECK_EQ(raw & kLaneChip, u64{0x0001'0000'0000'0000});
    CHECK_EQ(raw & kLanePlain, u64{timing::cycles(move_l, CpuModel::M68020) - 3});
}

void lanes_of_68040_instructions() {
    const Insn move_l = decoded({0x2290}, CpuModel::M68040);  // move.l (a0),(a1)
    CHECK_EQ(insn_lanes(move_l, CpuModel::M68040, true, kMask68020), lanes(0, 0, 2));
    CHECK_EQ(insn_lanes(move_l, CpuModel::M68040, false, kMask68020), lanes(2, 0, 0));
    CHECK_EQ(fold_cycles(lanes(0, 0, 2), CpuModel::M68040, kBusFreeOne), u64{28});
    CHECK_EQ(own_clock(CpuModel::M68040), 25000000u);
    CHECK_EQ(own_clock(CpuModel::M68020), 0u);
}

void lanes_add_saturates_each_lane() {
    CHECK_EQ(lanes_add(lanes(0xFFFFFF, 0, 0), lanes(1, 0, 0)), u64{0xFFFFFF});
    CHECK_EQ(lanes_add(lanes(0, 0, 0xFFFF), lanes(0, 0, 1)),
             u64{0xFFFF'0000'0000'0000});
}

}

int main() {
    lanes_of_68000_instructions();
    lanes_of_68020_instructions();
    lanes_of_68040_instructions();
    lanes_add_saturates_each_lane();
    return check::finish("test_m68k_lanes");
}
