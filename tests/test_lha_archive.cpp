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

#include "archive/archive_item.hpp"
#include "archive/archive_sniff.hpp"
#include "archive/archive_source.hpp"
#include "check.hpp"

#include <string>
#include <vector>

using namespace hombre;

namespace {

std::vector<u8> load(const char* path) {
    std::FILE* f = std::fopen(path, "rb");
    CHECK(f != nullptr);
    if (f == nullptr) {
        return {};
    }
    CHECK(std::fseek(f, 0, SEEK_END) == 0);
    const long end = std::ftell(f);
    CHECK(end >= 0);
    std::rewind(f);
    const usize size = end > 0 ? static_cast<usize>(end) : 0;
    std::vector<u8> data(size);
    if (size > 0) {
        CHECK(std::fread(data.data(), 1, size, f) == size);
    }
    std::fclose(f);
    return data;
}

const char* const kFixturePaths[] = {
    "tests/fixtures/lha/explzh_723/h2_lh7.lzh",
    "tests/fixtures/lha/larc333/initial.lzs",
    "tests/fixtures/lha/larc333/lz4.lzs",
    "tests/fixtures/lha/larc333/lz5.lzs",
    "tests/fixtures/lha/lha_amiga_122/level1.lzh",
    "tests/fixtures/lha/lha_amiga_122/lh0_dirs_bug.lzh",
    "tests/fixtures/lha/lha_amiga_122/lh0.lzh",
    "tests/fixtures/lha/lha_amiga_122/lh4.lzh",
    "tests/fixtures/lha/lha_amiga_122/lh5.lzh",
    "tests/fixtures/lha/lha_amiga_122/subdir.lzh",
    "tests/fixtures/lha/lha_amiga_212/level2.lzh",
    "tests/fixtures/lha/lha_amiga_212/lh1.lzh",
    "tests/fixtures/lha/lha_amiga_212/lh6.lzh",
    "tests/fixtures/lha/lha_os2_208/h3_lh5.lzh",
    "tests/fixtures/lha/lha_os2_208/h3_subdir.lzh",
    "tests/fixtures/lha/morphos_lha_2717/h0_metadata.lzh",
    "tests/fixtures/lha/morphos_lha_2717/h2_huge.lzh",
    "tests/fixtures/lha/morphos_lha_2717/h2_metadata.lzh",
    "tests/fixtures/lha/unlha32/lh3.lzh",
};

void sniff_cases() {
    for (const char* path : kFixturePaths) {
        const auto data = load(path);
        CHECK_EQ(archive_sniff(data.data(), static_cast<u32>(data.size())),
                 ArchiveFormat::Lha);
    }

    u8 lzx[16]{'L', 'Z', 'X', 0};
    CHECK_EQ(archive_sniff(lzx, 16), ArchiveFormat::Lzx);
    CHECK_EQ(archive_sniff(lzx, 10), ArchiveFormat::Lzx);
    CHECK_EQ(archive_sniff(lzx, 9), ArchiveFormat::None);
    lzx[3] = 1;
    CHECK_EQ(archive_sniff(lzx, 16), ArchiveFormat::None);

    const u8 few[3] = {1, 2, 3};
    CHECK_EQ(archive_sniff(few, 3), ArchiveFormat::None);
    u8 zeros[64]{};
    CHECK_EQ(archive_sniff(zeros, 64), ArchiveFormat::None);
    u8 noise[64]{};
    for (u32 i = 0; i < 64; ++i) {
        noise[i] = static_cast<u8>(i * 37 + 11);
    }
    CHECK_EQ(archive_sniff(noise, 64), ArchiveFormat::None);

    const auto level1 = load("tests/fixtures/lha/lha_amiga_122/level1.lzh");
    CHECK_EQ(archive_sniff(level1.data(), 21), ArchiveFormat::None);

    auto bad_sum = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    bad_sum[1] ^= 0x01;
    CHECK_EQ(archive_sniff(bad_sum.data(), static_cast<u32>(bad_sum.size())),
             ArchiveFormat::None);
    auto bad_level1_sum = load("tests/fixtures/lha/lha_amiga_122/level1.lzh");
    bad_level1_sum[1] ^= 0x01;
    CHECK_EQ(archive_sniff(bad_level1_sum.data(), static_cast<u32>(bad_level1_sum.size())),
             ArchiveFormat::None);
}

void span_source_contract() {
    const u8 bytes[4] = {1, 2, 3, 4};
    SpanSource source(bytes, 4);
    CHECK_EQ(source.size(), 4u);
    CHECK(source.present());
    u8 buf[4]{};
    CHECK_EQ(source.read(1, buf, 2), ArchiveSource::Status::Ok);
    CHECK_EQ(buf[0], 2u);
    CHECK_EQ(buf[1], 3u);
    CHECK_EQ(source.reads(), 1u);
    CHECK_EQ(source.read(3, buf, 2), ArchiveSource::Status::Error);
    CHECK_EQ(source.reads(), 2u);
    CHECK_EQ(source.read(4, buf, 0), ArchiveSource::Status::Ok);
    CHECK_EQ(source.reads(), 3u);

    char text[8]{};
    source.describe(text, 8);
    CHECK(std::string(text) == "memory");
    source.describe(text, 4);
    CHECK(std::string(text) == "mem");

    DosStamp stamp{};
    CHECK(!source.date(stamp));
    const DosStamp set{5u, 6u, 7u};
    source.set_date(set);
    CHECK(source.date(stamp));
    CHECK_EQ(stamp.days, set.days);
    CHECK_EQ(stamp.minutes, set.minutes);
    CHECK_EQ(stamp.ticks, set.ticks);

    source.set_present(false);
    CHECK(!source.present());
    CHECK_EQ(source.read(0, buf, 1), ArchiveSource::Status::Gone);
}

}  // namespace

int main() {
    sniff_cases();
    span_source_contract();
    return check::finish("test_lha_archive");
}
