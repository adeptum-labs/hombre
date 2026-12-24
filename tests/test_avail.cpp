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

#include "check.hpp"
#include "libs/dos/avail_command.hpp"

#include <string>

using namespace hombre;

namespace {

std::string format(const AvailSwitches& s, const AvailFigures& f, u32& code) {
    char out[kAvailTextBytes];
    code = format_avail(s, f, out, sizeof out);
    return out;
}

AvailFigures e1_figures() {
    AvailFigures f;
    f.chip_total = 67043296;
    f.chip_free = 66012200;
    f.chip_largest = 66012200;
    f.fast_total = 2006974464;
    f.fast_free = 1985740800;
    f.fast_largest = 1985740800;
    f.high.pool = 6174015488;
    f.high.free = 5261754368;
    f.high.ram_disk = 104865792;
    f.high.ram_spare = 2088960;
    f.high.caches = 536870912;
    f.high.private_memory = 268435456;
    f.has_private = true;
    f.priv.window_units = 896;
    f.priv.free_window_units = 896;
    f.priv.largest_free_run = 896;
    f.priv.pool_units = 2509;
    f.priv.program_units = 0;
    f.priv.program_limit = 2944;
    return f;
}

constexpr const char* kE1Text =
    "Type  Available    In-Use   Maximum   Largest\n"
    "chip   66012200   1031096  67043296  66012200\n"
    "fast 1985740800  21233664 2006974464 1985740800\n"
    "total 2051753000  22264760 2074017760 1985740800\n"
    "high 5263843328 910172160 6174015488 1879048192\n"
    "all  7315596328 932436920 8248033248 1985740800\n"
    "\n"
    "High memory in use:\n"
    "  Ram Disk           104865792\n"
    "  disk caches        536870912\n"
    "  private memory     268435456\n"
    "\n"
    "Private memory, for AllocPrivate and CreatePrivateStore:\n"
    "  available         5261754368\n"
    "  largest block     1879048192\n"
    "  largest store     4294967296\n"
    "  window free       1879048192\n"
    "  this program               0\n";

void the_31_table_byte_for_byte() {
    AvailFigures f;
    f.chip_total = 67043296;
    f.chip_free = 66012200;
    f.chip_largest = 66012200;
    u32 code = 1;
    const std::string out = format(AvailSwitches{}, f, code);
    CHECK_EQ(code, 0u);
    CHECK(out ==
          "Type  Available    In-Use   Maximum   Largest\n"
          "chip   66012200   1031096  67043296  66012200\n"
          "fast          0         0         0         0\n"
          "total  66012200   1031096  67043296  66012200\n");
}

void e1_full_output() {
    u32 code = 1;
    const std::string out = format(AvailSwitches{}, e1_figures(), code);
    CHECK_EQ(code, 0u);
    CHECK(out == kE1Text);
}

void pool_without_private() {
    AvailFigures f = e1_figures();
    f.has_private = false;
    u32 code = 1;
    const std::string out = format(AvailSwitches{}, f, code);
    CHECK_EQ(code, 0u);
    CHECK(out.find("high 5263843328 910172160 6174015488         0\n") != std::string::npos);
    CHECK(out.find("all  7315596328 932436920 8248033248 1985740800\n") != std::string::npos);
    CHECK(out.find("Private memory") == std::string::npos);
}

void a_ten_digit_total_keeps_its_blank() {
    u32 code = 1;
    const std::string out = format(AvailSwitches{}, e1_figures(), code);
    CHECK(out.find("\ntotal 2051753000") != std::string::npos);
    CHECK(out.find("fast 1985740800  21233664 2006974464 1985740800\n") != std::string::npos);
}

void switches() {
    AvailSwitches s;
    u32 code = 1;
    s.chip = true;
    CHECK(format(s, e1_figures(), code) == "66012200\n");
    CHECK_EQ(code, 0u);
    s = AvailSwitches{};
    s.fast = true;
    CHECK(format(s, e1_figures(), code) == "1985740800\n");
    CHECK_EQ(code, 0u);
    s = AvailSwitches{};
    s.total = true;
    CHECK(format(s, e1_figures(), code) == "2051753000\n");
    CHECK_EQ(code, 0u);
    s = AvailSwitches{};
    s.flush = true;
    CHECK(format(s, e1_figures(), code) == kE1Text);
    CHECK_EQ(code, 0u);
}

void conflicts() {
    const bool cases[][3] = {{true, true, false}, {true, false, true},
                             {false, true, true}, {true, true, true}};
    for (const auto& c : cases) {
        AvailSwitches s;
        s.chip = c[0];
        s.fast = c[1];
        s.total = c[2];
        u32 code = 0;
        const std::string out = format(s, e1_figures(), code);
        CHECK_EQ(code, 5u);
        CHECK(out == "only one of CHIP, FAST, or TOTAL allowed\n");
    }
}

void classic_sums_wrap_as_31() {
    AvailFigures f;
    f.chip_free = 0xF0000000u;
    f.fast_free = 0x20000000u;
    AvailSwitches s;
    s.total = true;
    u32 code = 1;
    const std::string out = format(s, f, code);
    CHECK_EQ(code, 0u);
    CHECK(out == "268435456\n");
}

}

int main() {
    the_31_table_byte_for_byte();
    e1_full_output();
    pool_without_private();
    a_ten_digit_total_keeps_its_blank();
    switches();
    conflicts();
    classic_sums_wrap_as_31();
    return check::finish("test_avail");
}
