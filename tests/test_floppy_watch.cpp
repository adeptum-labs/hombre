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

#include "floppy_watch.hpp"
#include "check.hpp"

#include <algorithm>
#include <vector>

using namespace hombre;

namespace {

constexpr u64 kSectors = 1760;

struct Drive {
    std::vector<u8> disk = std::vector<u8>(kSectors * 512, 1);
    u32 looks = 0;
    FloppyWatch watch;

    Drive() {
        watch.active = read(watch.signature);
        looks = 0;
    }

    bool read(MediumSignature& out) {
        ++looks;
        return read_medium_signature(
            kSectors, [this](u64 sector) { return disk.data() + sector * 512; }, out);
    }

    bool write(u64 sector, u8 value) {
        if (!watch.may_write([this](MediumSignature& now) { return read(now); })) {
            return false;
        }
        std::fill_n(disk.begin() + static_cast<long>(sector * 512), 512, value);
        watch.wrote(sector, disk.data() + sector * 512);
        return true;
    }
};

void its_own_writes_are_no_new_disk() {
    Drive drive;
    for (u32 slot = 0; slot < kMediumSlots; ++slot) {
        CHECK(drive.write(medium_sector(slot, kSectors), 2));
        drive.watch.recheck();
    }
    CHECK(drive.write(5, 3));
    MediumSignature now{};
    CHECK(drive.read(now));
    CHECK(now == drive.watch.signature);
}

void the_medium_is_looked_at_before_the_first_write_only() {
    Drive drive;
    CHECK(drive.write(5, 2));
    CHECK(drive.write(6, 2));
    CHECK_EQ(drive.looks, 1u);
    drive.watch.recheck();
    CHECK(drive.write(7, 2));
    CHECK_EQ(drive.looks, 2u);
}

void a_new_disk_takes_no_write() {
    Drive drive;
    std::fill(drive.disk.begin(), drive.disk.end(), 9);
    CHECK(!drive.write(5, 2));
    CHECK(!drive.write(0, 2));
    CHECK_EQ(drive.disk[5 * 512], 9);
    CHECK_EQ(drive.disk[0], 9);
}

void a_short_medium_has_the_sectors_it_has() {
    CHECK_EQ(medium_sector(3, 100), 100u);
    CHECK_EQ(medium_sector(5, 100), 99u);
    CHECK_EQ(medium_sector(6, 1), 1u);
}

}

int main() {
    its_own_writes_are_no_new_disk();
    the_medium_is_looked_at_before_the_first_write_only();
    a_new_disk_takes_no_write();
    a_short_medium_has_the_sectors_it_has();
    return check::finish("test_floppy_watch");
}
