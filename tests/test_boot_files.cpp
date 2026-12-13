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

#include "boot_files.hpp"
#include "check.hpp"

#include <cstring>
#include <string>

using namespace hombre;

namespace {

void spots_disk_images() {
    CHECK(boot_files::has_disk_suffix(u"disk.adf"));
    CHECK(boot_files::has_disk_suffix(u"DISK.ADF"));
    CHECK(boot_files::has_disk_suffix(u"Disk.DmS"));
    CHECK(boot_files::has_disk_suffix(u"disk.adz"));
    CHECK(boot_files::has_disk_suffix(u"DISK.ADZ"));
    CHECK(boot_files::has_disk_suffix(u".adf"));
    CHECK(!boot_files::has_disk_suffix(u"disk.adf.bak"));
    CHECK(!boot_files::has_disk_suffix(u"disk.ad"));
    CHECK(!boot_files::has_disk_suffix(u"disk.adzz"));
    CHECK(!boot_files::has_disk_suffix(u"adf"));
    CHECK(!boot_files::has_disk_suffix(u"disk.txt"));
    CHECK(!boot_files::has_disk_suffix(u""));
}

void writes_names_that_become_ascii() {
    char out[sizeof(BootFile::name)];
    boot_files::name_from_ucs2(out, u"short.dms");
    CHECK(std::string(out) == std::string("short.dms"));

    const char16_t cafe[] = {u'c', u'a', u'f', 0x00E9, u'.', u'a', u'd', u'f', u'\0'};
    boot_files::name_from_ucs2(out, cafe);
    CHECK(std::string(out) == std::string("caf?.adf"));

    boot_files::name_from_ucs2(out, u"a.b.c.dms");
    CHECK(std::string(out) == std::string("a.b.c.dms"));
}

void cuts_long_names_before_the_extension() {
    char16_t long_name[96];
    u32 at = 0;
    for (u32 i = 0; i < 80; ++i) {
        long_name[at++] = u'a';
    }
    for (const char16_t c : u".adf") {
        long_name[at++] = c;
    }
    long_name[at] = u'\0';

    char out[sizeof(BootFile::name)];
    boot_files::name_from_ucs2(out, long_name);
    CHECK(std::string(out) == std::string(boot_files::kMaxNameChars - 4, 'a') + ".adf");

    boot_files::name_from_ucs2(out, long_name, boot_files::kBrowserNameChars);
    CHECK(std::string(out) ==
          std::string(boot_files::kBrowserNameChars - 4, 'a') + ".adf");
    CHECK(std::string(out).size() == boot_files::kBrowserNameChars);
}

void maps_control_characters_to_question_marks() {
    CHECK_EQ(boot_files::ascii_char(0x1F), '?');
    CHECK_EQ(boot_files::ascii_char(0x7F), '?');
    CHECK_EQ(boot_files::ascii_char(0x20), ' ');
    CHECK_EQ(boot_files::ascii_char(0x7E), '~');
    CHECK_EQ(boot_files::ascii_char(0xE9), '?');
}

void makes_names_unique_after_the_cut() {
    char taken[4][sizeof(BootFile::name)]{};

    const std::string stem(27, 'a');
    const std::string base = stem + ".adf";
    char first[sizeof(BootFile::name)]{};
    char second[sizeof(BootFile::name)]{};
    char third[sizeof(BootFile::name)]{};
    std::strcpy(first, base.c_str());
    std::strcpy(second, base.c_str());
    std::strcpy(third, base.c_str());

    CHECK(!boot_files::make_unique_name(first, taken, 0));
    std::strcpy(taken[0], first);
    CHECK(boot_files::make_unique_name(second, taken, 1));
    CHECK(std::string(second) == std::string(25, 'a') + "~1.adf");
    std::strcpy(taken[1], second);
    CHECK(boot_files::make_unique_name(third, taken, 2));
    CHECK(std::string(third) == std::string(25, 'a') + "~2.adf");
    CHECK(std::string(second).size() <= boot_files::kBrowserNameChars);
    CHECK(std::string(third).size() <= boot_files::kBrowserNameChars);

    char plain_taken[2][sizeof(BootFile::name)]{};
    char plain[sizeof(BootFile::name)] = "disk";
    char duplicate[sizeof(BootFile::name)] = "disk";
    CHECK(!boot_files::make_unique_name(plain, plain_taken, 0));
    std::strcpy(plain_taken[0], plain);
    CHECK(boot_files::make_unique_name(duplicate, plain_taken, 1));
    CHECK(std::string(duplicate) == "disk~1");

    char case_taken[1][sizeof(BootFile::name)]{};
    char upper[sizeof(BootFile::name)] = "Disk.ADF";
    std::strcpy(case_taken[0], "disk.adf");
    CHECK(boot_files::make_unique_name(upper, case_taken, 1));
    CHECK(std::string(upper) == "Disk~1.ADF");
}

void checks_loader_ranges() {
    const MemoryRegion regions[3] = {
        {0x1000, 2, MemType::Loader, 0},
        {0x3000, 8, MemType::Usable, 0},
        {0x9000, 1, MemType::Loader, 0},
    };
    CHECK(range_is_loader(regions, 3, 0x1000, 0x2000));
    CHECK(!range_is_loader(regions, 3, 0x2000, 0x2000));
    CHECK(!range_is_loader(regions, 3, 0x3000, 0x1000));
    CHECK(range_is_loader(regions, 3, 0x9000, 0x1000));
    CHECK(!range_is_loader(nullptr, 0, 0x1000, 1));
    CHECK(!range_is_loader(regions, 3, 0x1000, 0));
    CHECK(!range_is_loader(regions, 3, ~0ull, 2));
}

void applies_the_limits() {
    boot_files::Limit used;
    CHECK_EQ(boot_files::check(used, u"x.txt", 10), boot_files::Verdict::NotDiskImage);
    CHECK_EQ(boot_files::check(used, u"x.adf", 0), boot_files::Verdict::Empty);
    CHECK_EQ(boot_files::check(used, u"x.adf", kBootFileMaxBytes + 1),
             boot_files::Verdict::TooLarge);
    CHECK_EQ(boot_files::check(used, u"x.adf", kBootFileMaxBytes),
             boot_files::Verdict::Accepted);

    boot_files::Limit many;
    many.count = kBootFileMaxCount;
    CHECK_EQ(boot_files::check(many, u"x.dms", 1), boot_files::Verdict::TooMany);

    boot_files::Limit total;
    total.bytes = kBootFilesMaxBytes;
    CHECK_EQ(boot_files::check(total, u"x.dms", 1), boot_files::Verdict::TooMuch);
    total.bytes = kBootFilesMaxBytes - 1;
    CHECK_EQ(boot_files::check(total, u"x.dms", 1), boot_files::Verdict::Accepted);

    boot_files::Limit taken;
    boot_files::take(taken, 100);
    boot_files::take(taken, kBootFileMaxBytes);
    CHECK_EQ(taken.count, 2u);
    CHECK_EQ(taken.bytes, u64{100} + kBootFileMaxBytes);
}

}

int main() {
    spots_disk_images();
    writes_names_that_become_ascii();
    cuts_long_names_before_the_extension();
    maps_control_characters_to_question_marks();
    makes_names_unique_after_the_cut();
    checks_loader_ranges();
    applies_the_limits();
    return check::finish("test_boot_files");
}