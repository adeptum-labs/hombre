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

#include "boot_info.hpp"
#include "check.hpp"

#include <cstddef>
#include <cstring>

using namespace hombre;

namespace {

void versions_from_seven_on_are_accepted() {
    BootInfo info{};
    info.magic = boot_info_magic;
    info.version = 6;
    CHECK(!boot_info_accepted(info));
    info.version = 7;
    CHECK(boot_info_accepted(info));
    info.version = 8;
    CHECK(boot_info_accepted(info));
    info.magic = boot_info_magic + 1;
    CHECK(!boot_info_accepted(info));
}

void window_follows_the_serial_fields() {
    CHECK_EQ(offsetof(BootInfo, boot_volume_serial), 264u);
    CHECK_EQ(offsetof(BootInfo, boot_volume_flags), 268u);
    CHECK_EQ(offsetof(BootInfo, kernel_window_phys), 272u);
    CHECK_EQ(sizeof(BootInfo), 280u);
}

void serial_reads_high_half_first() {
    char text[10];
    boot_volume_serial_text(text, 0x1A2B3C4D);
    CHECK(std::strcmp(text, "1A2B-3C4D") == 0);
    boot_volume_serial_text(text, 0x0000000F);
    CHECK(std::strcmp(text, "0000-000F") == 0);
}

}

int main() {
    versions_from_seven_on_are_accepted();
    window_follows_the_serial_fields();
    serial_reads_high_half_first();
    return check::finish("test_boot_info");
}
