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

// The exception frames the 68000 and the 68020 stack.

#include "check.hpp"
#include "m68k_frame.hpp"

#include <initializer_list>

using namespace hombre;
using namespace hombre::m68k;

namespace {

bool holds(const ExceptionFrame& frame, std::initializer_list<u8> bytes) {
    if (frame.bytes != bytes.size()) {
        return false;
    }
    usize i = 0;
    for (u8 byte : bytes) {
        if (frame.data[i++] != byte) {
            return false;
        }
    }
    return true;
}

u32 format_word(u32 vector) {
    const ExceptionFrame frame = exception_frame(CpuModel::M68020, 0, 0x1000, vector, 0);
    return static_cast<u32>(frame.data[6]) << 8 | frame.data[7];
}

void a_68000_frame_holds_sr_and_pc() {
    const ExceptionFrame frame = exception_frame(CpuModel::M68000, 0x2004, 0x1234, 32, 0);
    CHECK_EQ(frame.bytes, 6u);
    CHECK(holds(frame, {0x20, 0x04, 0x00, 0x00, 0x12, 0x34}));
}

void a_68020_frame_names_the_format_and_vector() {
    const ExceptionFrame frame = exception_frame(CpuModel::M68020, 0x2004, 0x1234, 32, 0);
    CHECK_EQ(frame.bytes, 8u);
    CHECK(holds(frame, {0x20, 0x04, 0x00, 0x00, 0x12, 0x34, 0x00, 0x80}));
}

void a_format_2_frame_names_the_instruction() {
    const ExceptionFrame frame = exception_frame(CpuModel::M68020, 0x2004, 0x1006, 6, 0x1000);
    CHECK_EQ(frame.bytes, 12u);
    CHECK(holds(frame, {0x20, 0x04, 0x00, 0x00, 0x10, 0x06,
                        0x20, 0x18, 0x00, 0x00, 0x10, 0x00}));
}

void the_format_word_names_the_vector() {
    CHECK_EQ(format_word(5), 0x2014u);
    CHECK_EQ(format_word(7), 0x201Cu);
    CHECK_EQ(format_word(27), 0x006Cu);
    CHECK_EQ(format_word(11), 0x002Cu);
}

void rte_takes_eight_or_twelve_bytes() {
    CHECK_EQ(frame_bytes_for_format(0x0080), 8u);
    CHECK_EQ(frame_bytes_for_format(0x2018), 12u);
    CHECK_EQ(frame_bytes_for_format(0x1000), 0u);
    CHECK_EQ(frame_bytes_for_format(0x9000), 0u);
}

}

int main() {
    a_68000_frame_holds_sr_and_pc();
    a_68020_frame_names_the_format_and_vector();
    a_format_2_frame_names_the_instruction();
    the_format_word_names_the_vector();
    rte_takes_eight_or_twelve_bytes();
    return check::finish("test_m68k_frame");
}
