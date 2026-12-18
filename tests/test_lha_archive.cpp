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
#include "archive/lha_header.hpp"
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

std::string path_text(const ArchiveIndex& index, const ArchiveItem& item) {
    return std::string(path_of(index, item), item.path_length);
}

std::string note_text(const ArchiveIndex& index, const ArchiveItem& item) {
    return std::string(note_of(index, item), item.note_length);
}

std::string method_text(const ArchiveIndex& index, const ArchiveItem& item) {
    if (item.stream == kNoStream) {
        return std::string();
    }
    return std::string(index.streams[item.stream].method);
}

ArchiveError parse_bytes(const std::vector<u8>& data, ArchiveIndex& index,
                         const DosStamp& fallback = DosStamp{0u, 0u, 0u}) {
    SpanSource source(data.data(), data.size());
    return lha_parse(source, fallback, index);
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

void h0_metadata_level0() {
    const auto data = load("tests/fixtures/lha/morphos_lha_2717/h0_metadata.lzh");
    ArchiveIndex index;
    CHECK_EQ(parse_bytes(data, index), ArchiveError::None);
    CHECK_EQ(index.format, ArchiveFormat::Lha);
    CHECK(!index.damaged);
    CHECK_EQ(index.items.size(), 1u);
    CHECK_EQ(index.streams.size(), 1u);
    CHECK_EQ(index.too_large, 0u);
    const ArchiveItem& item = index.items[0];
    CHECK(path_text(index, item) == "metadata.txt");
    CHECK(note_text(index, item) == "This is a comment on the file.");
    CHECK_EQ(item.size, 29u);
    CHECK_EQ(item.crc, 0xd1b8u);
    CHECK_EQ(item.protection, 0u);
    CHECK(!item.directory);
    CHECK(method_text(index, item) == "-lh0-");
    CHECK_EQ(index.streams[item.stream].packed_size, 29u);
    CHECK_EQ(index.streams[item.stream].data_offset, 67u);
    CHECK_EQ(item.stream_offset, 0u);
}

void level1_and_level2_dates() {
    const DosStamp expected = dos_stamp_from_civil(CivilTime{1980u, 6u, 12u, 21u, 6u, 54u});
    ArchiveIndex first;
    const auto level1 = load("tests/fixtures/lha/lha_amiga_122/level1.lzh");
    CHECK_EQ(parse_bytes(level1, first), ArchiveError::None);
    ArchiveIndex second;
    const auto level2 = load("tests/fixtures/lha/lha_amiga_212/level2.lzh");
    CHECK_EQ(parse_bytes(level2, second), ArchiveError::None);

    CHECK_EQ(first.items.size(), 1u);
    CHECK_EQ(second.items.size(), 1u);
    const ArchiveIndex* indexes[2] = {&first, &second};
    for (const ArchiveIndex* index : indexes) {
        const ArchiveItem& item = index->items[0];
        CHECK(path_text(*index, item) == "subdir/subdir2/hello.txt");
        CHECK_EQ(item.size, 12u);
        CHECK_EQ(item.protection, 0x02u);
        CHECK_EQ(item.crc, 0x9778u);
        CHECK(!item.directory);
        CHECK(method_text(*index, item) == "-lh0-");
        CHECK_EQ(index->streams[item.stream].packed_size, 12u);
        CHECK_EQ(item.date.days, expected.days);
        CHECK_EQ(item.date.minutes, expected.minutes);
        CHECK_EQ(item.date.ticks, expected.ticks);
    }
    const CivilTime back = dos_civil_from_stamp(first.items[0].date);
    CHECK_EQ(back.year, 1980u);
    CHECK_EQ(back.month, 6u);
    CHECK_EQ(back.day, 12u);
    CHECK_EQ(back.hour, 21u);
    CHECK_EQ(back.minute, 6u);
    CHECK_EQ(back.second, 54u);
}

void h2_metadata_note() {
    const auto data = load("tests/fixtures/lha/morphos_lha_2717/h2_metadata.lzh");
    ArchiveIndex index;
    CHECK_EQ(parse_bytes(data, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    const ArchiveItem& item = index.items[0];
    CHECK(path_text(index, item) == "metadata.txt");
    CHECK(note_text(index, item) == "This is a comment on the file.");
    CHECK_EQ(item.size, 29u);
    CHECK_EQ(item.crc, 0xd1b8u);
    CHECK_EQ(item.protection, 0u);
    CHECK(!item.directory);
    CHECK(method_text(index, item) == "-lh0-");
}

void h3_subdir_directories() {
    const auto data = load("tests/fixtures/lha/lha_os2_208/h3_subdir.lzh");
    ArchiveIndex index;
    CHECK_EQ(parse_bytes(data, index), ArchiveError::None);
    CHECK(!index.damaged);
    CHECK_EQ(index.items.size(), 3u);
    CHECK_EQ(index.streams.size(), 1u);

    CHECK(path_text(index, index.items[0]) == "subdir");
    CHECK(index.items[0].directory);
    CHECK_EQ(index.items[0].stream, kNoStream);
    CHECK_EQ(index.items[0].protection, 0u);

    CHECK(path_text(index, index.items[1]) == "subdir/subdir2");
    CHECK(index.items[1].directory);
    CHECK_EQ(index.items[1].stream, kNoStream);
    CHECK_EQ(index.items[1].protection, 0u);

    const ArchiveItem& file = index.items[2];
    CHECK(path_text(index, file) == "subdir/subdir2/HELLO.TXT");
    CHECK(!file.directory);
    CHECK(file.stream != kNoStream);
    CHECK_EQ(file.size, 14u);
    CHECK_EQ(file.protection, 0u);
    CHECK(method_text(index, file) == "-lh0-");
    CHECK_EQ(index.streams[file.stream].size, 14u);
}

void h3_lh5_entry() {
    const auto data = load("tests/fixtures/lha/lha_os2_208/h3_lh5.lzh");
    ArchiveIndex index;
    CHECK_EQ(parse_bytes(data, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    CHECK_EQ(index.streams.size(), 1u);
    const ArchiveItem& item = index.items[0];
    CHECK(path_text(index, item) == "GPL-2");
    CHECK_EQ(item.size, 18092u);
    CHECK_EQ(item.protection, 0u);
    CHECK(!item.directory);
    CHECK(method_text(index, item) == "-lh5-");
    CHECK_EQ(index.streams[item.stream].size, 18092u);
    CHECK_EQ(index.streams[item.stream].packed_size, 7004u);
    CHECK_EQ(index.streams[item.stream].data_offset, 70u);
}

void other_single_entry_fixtures() {
    const struct {
        const char* path;
        const char* method;
        u32 size;
    } cases[] = {
        {"tests/fixtures/lha/lha_amiga_122/lh0.lzh", "-lh0-", 6829},
        {"tests/fixtures/lha/lha_amiga_212/lh1.lzh", "-lh1-", 18092},
        {"tests/fixtures/lha/lha_amiga_122/lh4.lzh", "-lh4-", 18092},
        {"tests/fixtures/lha/lha_amiga_122/lh5.lzh", "-lh5-", 18092},
        {"tests/fixtures/lha/lha_amiga_212/lh6.lzh", "-lh6-", 18092},
        {"tests/fixtures/lha/explzh_723/h2_lh7.lzh", "-lh7-", 18092},
        {"tests/fixtures/lha/larc333/initial.lzs", "-lz5-", 4234},
        {"tests/fixtures/lha/larc333/lz5.lzs", "-lz5-", 18092},
        {"tests/fixtures/lha/larc333/lz4.lzs", "-lz4-", 6829},
        {"tests/fixtures/lha/unlha32/lh3.lzh", "-lh3-", 2853},
    };
    for (const auto& c : cases) {
        const auto data = load(c.path);
        ArchiveIndex index;
        CHECK_EQ(parse_bytes(data, index), ArchiveError::None);
        CHECK(!index.damaged);
        CHECK_EQ(index.items.size(), 1u);
        CHECK_EQ(index.streams.size(), 1u);
        const ArchiveItem& item = index.items[0];
        CHECK(method_text(index, item) == c.method);
        CHECK_EQ(item.size, c.size);
        CHECK(!item.directory);
        CHECK_EQ(index.streams[item.stream].size, c.size);
    }
}

void subdir_and_amiga_directories() {
    {
        const auto data = load("tests/fixtures/lha/lha_amiga_122/subdir.lzh");
        ArchiveIndex index;
        CHECK_EQ(parse_bytes(data, index), ArchiveError::None);
        CHECK_EQ(index.items.size(), 1u);
        const ArchiveItem& item = index.items[0];
        CHECK(path_text(index, item) == "subdir/subdir2/hello.txt");
        CHECK_EQ(item.size, 12u);
        CHECK_EQ(item.crc, 0x9778u);
        CHECK(!item.directory);
    }
    {
        const auto data = load("tests/fixtures/lha/lha_amiga_122/lh0_dirs_bug.lzh");
        ArchiveIndex index;
        CHECK_EQ(parse_bytes(data, index), ArchiveError::None);
        CHECK(!index.damaged);
        CHECK_EQ(index.items.size(), 5u);
        CHECK_EQ(index.streams.size(), 4u);
        CHECK(path_text(index, index.items[0]) == "MainDir/00_File.txt");
        CHECK_EQ(index.items[0].size, 6u);
        CHECK(!index.items[0].directory);
        CHECK(path_text(index, index.items[1]) == "MainDir/01_Dir/File01.txt");
        CHECK(!index.items[1].directory);
        CHECK(path_text(index, index.items[2]) == "MainDir/02_EmptyDir");
        CHECK(index.items[2].directory);
        CHECK_EQ(index.items[2].stream, kNoStream);
        CHECK(path_text(index, index.items[3]) == "MainDir/03_Dir/File01.txt");
        CHECK(!index.items[3].directory);
        CHECK(path_text(index, index.items[4]) == "MainDir/04_File.txt");
        CHECK(!index.items[4].directory);
    }
}

void huge_entry_left_out() {
    const auto data = load("tests/fixtures/lha/morphos_lha_2717/h2_huge.lzh");
    ArchiveIndex index;
    CHECK_EQ(parse_bytes(data, index), ArchiveError::None);
    CHECK_EQ(index.format, ArchiveFormat::Lha);
    CHECK(!index.damaged);
    CHECK_EQ(index.items.size(), 0u);
    CHECK_EQ(index.too_large, 1u);
}

void damaged_headers_and_partial() {
    {
        auto data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
        data[10] ^= 0x01;
        ArchiveIndex index;
        CHECK_EQ(parse_bytes(data, index), ArchiveError::Damaged);
        CHECK_EQ(index.items.size(), 0u);
    }
    {
        auto data = load("tests/fixtures/lha/lha_os2_208/h3_subdir.lzh");
        data[33] ^= 0x01;
        ArchiveIndex index;
        CHECK_EQ(parse_bytes(data, index), ArchiveError::Damaged);
        CHECK_EQ(index.items.size(), 0u);
    }
    {
        auto data = load("tests/fixtures/lha/lha_os2_208/h3_subdir.lzh");
        data[78] ^= 0x01;
        ArchiveIndex index;
        CHECK_EQ(parse_bytes(data, index), ArchiveError::None);
        CHECK(index.damaged);
        CHECK_EQ(index.damaged_after, 1u);
        CHECK_EQ(index.items.size(), 1u);
    }
}

void two_entry_archive_and_corruption() {
    const auto first = load("tests/fixtures/lha/lha_amiga_122/level1.lzh");
    const auto second = load("tests/fixtures/lha/lha_amiga_212/level2.lzh");
    CHECK(!first.empty() && first.back() == 0);
    CHECK(!second.empty() && second.back() == 0);
    std::vector<u8> combined(first.begin(), first.end() - 1);
    combined.insert(combined.end(), second.begin(), second.end());

    {
        ArchiveIndex index;
        CHECK_EQ(parse_bytes(combined, index), ArchiveError::None);
        CHECK(!index.damaged);
        CHECK_EQ(index.items.size(), 2u);
        CHECK_EQ(index.streams.size(), 2u);
        for (const ArchiveItem& item : index.items) {
            CHECK(path_text(index, item) == "subdir/subdir2/hello.txt");
            CHECK_EQ(item.size, 12u);
            CHECK(method_text(index, item) == "-lh0-");
        }
        CHECK_EQ(index.streams[0].data_offset, 63u);
        CHECK_EQ(index.streams[1].data_offset, 75u + 66u);
    }
    {
        std::vector<u8> broken = combined;
        broken[75u + 62u] ^= 0x01;
        ArchiveIndex index;
        CHECK_EQ(parse_bytes(broken, index), ArchiveError::None);
        CHECK(index.damaged);
        CHECK_EQ(index.damaged_after, 1u);
        CHECK_EQ(index.items.size(), 1u);
        CHECK(path_text(index, index.items[0]) == "subdir/subdir2/hello.txt");
    }
}

void check_truncations(const char* path, u32 first_header_bytes) {
    const auto data = load(path);
    for (usize cut = 0; cut <= data.size(); ++cut) {
        ArchiveIndex index;
        SpanSource source(data.data(), static_cast<u64>(cut));
        const ArchiveError error = lha_parse(source, DosStamp{0u, 0u, 0u}, index);
        CHECK(error == ArchiveError::None || error == ArchiveError::Damaged ||
              error == ArchiveError::NotArchive);
        if (cut < first_header_bytes) {
            CHECK(index.items.empty());
        }
    }
}

void truncation_never_breaks() {
    check_truncations("tests/fixtures/lha/lha_amiga_122/lh5.lzh", 29);
    check_truncations("tests/fixtures/lha/lha_os2_208/h3_subdir.lzh", 77);
}

void invalid_msdos_date_uses_fallback() {
    auto data = load("tests/fixtures/lha/lha_amiga_122/level1.lzh");
    data[17] = 0xac;
    data[18] = 0x01;
    const u32 hsize = data[0];
    u32 sum = 0;
    for (u32 i = 2; i < hsize + 2; ++i) {
        sum += data[i];
    }
    data[1] = static_cast<u8>(sum);
    const DosStamp fallback{1234u, 567u, 890u};
    ArchiveIndex index;
    CHECK_EQ(parse_bytes(data, index, fallback), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    CHECK_EQ(index.items[0].date.days, fallback.days);
    CHECK_EQ(index.items[0].date.minutes, fallback.minutes);
    CHECK_EQ(index.items[0].date.ticks, fallback.ticks);
}

void lh5_reads_are_few() {
    const auto data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    CHECK(source.reads() <= 8u);
}

}  // namespace

int main() {
    sniff_cases();
    span_source_contract();
    h0_metadata_level0();
    level1_and_level2_dates();
    h2_metadata_note();
    h3_subdir_directories();
    h3_lh5_entry();
    other_single_entry_fixtures();
    subdir_and_amiga_directories();
    huge_entry_left_out();
    damaged_headers_and_partial();
    two_entry_archive_and_corruption();
    truncation_never_breaks();
    invalid_msdos_date_uses_fallback();
    lh5_reads_are_few();
    return check::finish("test_lha_archive");
}
