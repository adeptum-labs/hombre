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

#include "archive/archive_arena.hpp"
#include "archive/archive_item.hpp"
#include "archive/archive_sniff.hpp"
#include "archive/archive_source.hpp"
#include "archive/lha_header.hpp"
#include "archive/lha_stream.hpp"
#include "archive/lhasa_api.hpp"
#include "check.hpp"
#include "crypto/sha256.hpp"

#include <cstdlib>
#include <string>
#include <utility>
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
    "tests/fixtures/lha/long_name/level1_long_name.lzh",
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

    // The longest level 0/1 header (255 bytes) must fit in the sniff head.
    {
        static_assert(kArchiveSniffBytes >= 257, "sniff head too small");
        u8 big[kArchiveSniffBytes]{};
        big[0] = 255;
        big[2] = '-';
        big[3] = 'l';
        big[4] = 'h';
        big[5] = '0';
        big[6] = '-';
        big[20] = 1;
        u32 sum = 0;
        for (u32 i = 2; i < 257; ++i) {
            sum += big[i];
        }
        big[1] = static_cast<u8>(sum);
        CHECK_EQ(archive_sniff(big, kArchiveSniffBytes), ArchiveFormat::Lha);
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

// A level 2 header whose CRC extension is longer than the CRC itself still
// has its CRC checked.
std::vector<u8> level2_with_long_crc_ext(bool corrupt) {
    std::vector<u8> header(32, 0);
    header[0] = 32;
    header[2] = '-';
    header[3] = 'l';
    header[4] = 'h';
    header[5] = '0';
    header[6] = '-';
    header[20] = 2;
    header[24] = 6;  // the CRC extension: type, three bytes, next
    header[26] = 0x00;
    u16 crc = 0;
    lha_crc16_buf(&crc, header.data(), header.size());
    header[27] = static_cast<u8>(crc & 0xFF);
    header[28] = static_cast<u8>(crc >> 8);
    if (corrupt) {
        header[28] ^= 0x01;
    }
    header.push_back(0);
    return header;
}

void level2_crc_extension_of_any_length() {
    {
        const auto data = level2_with_long_crc_ext(false);
        ArchiveIndex index;
        CHECK_EQ(parse_bytes(data, index), ArchiveError::None);
        CHECK(!index.damaged);
        CHECK_EQ(index.items.size(), 1u);
    }
    {
        const auto data = level2_with_long_crc_ext(true);
        ArchiveIndex index;
        const ArchiveError error = parse_bytes(data, index);
        CHECK(error == ArchiveError::Damaged || index.damaged);
        CHECK_EQ(index.items.size(), 0u);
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

struct HeapBlocks {
    bool allow = true;
    u32 out = 0;

    static u64 take(void* ctx) {
        HeapBlocks& blocks = *static_cast<HeapBlocks*>(ctx);
        if (!blocks.allow) {
            return 0;
        }
        void* block = std::aligned_alloc(static_cast<usize>(ArchiveArena::kRunBytes),
                                         static_cast<usize>(ArchiveArena::kBlockBytes));
        if (block == nullptr) {
            return 0;
        }
        ++blocks.out;
        return static_cast<u64>(reinterpret_cast<usize>(block));
    }
    static void give(void* ctx, u64 phys) {
        HeapBlocks& blocks = *static_cast<HeapBlocks*>(ctx);
        CHECK(phys != 0);
        std::free(reinterpret_cast<void*>(static_cast<usize>(phys)));
        --blocks.out;
    }
    static u8* at(void*, u64 phys) {
        return reinterpret_cast<u8*>(static_cast<usize>(phys));
    }
    HighBlockSource source() {
        return HighBlockSource{this, &take, &give, &at, nullptr};
    }
};

std::string digest_text(const std::vector<u8>& bytes) {
    u8 digest[crypto::kSha256Bytes]{};
    crypto::sha256(bytes.data(), bytes.size(), digest);
    static const char hex[] = "0123456789abcdef";
    std::string text;
    text.reserve(2 * crypto::kSha256Bytes);
    for (const u8 byte : digest) {
        text.push_back(hex[byte >> 4]);
        text.push_back(hex[byte & 0x0fu]);
    }
    return text;
}

void check_single_entry(const char* path, const char* method, u32 size, const char* sha) {
    const auto data = load(path);
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    CHECK_EQ(index.streams.size(), 1u);
    const ArchiveItem& item = index.items[0];
    CHECK(method_text(index, item) == method);
    CHECK_EQ(item.size, size);
    HeapBlocks blocks;
    {
        ArchiveArena arena(blocks.source());
        LhaStream stream(arena);
        CHECK_EQ(stream.open(index.streams[item.stream]), LhaStatus::Ok);
        std::vector<u8> out(item.size);
        CHECK_EQ(stream.read(out.data(), item.size), item.size);
        CHECK(stream.finished());
        CHECK_EQ(stream.status(), LhaStatus::Ok);
        CHECK_EQ(stream.crc(), static_cast<u16>(item.crc));
        CHECK(digest_text(out) == sha);
    }
    CHECK_EQ(blocks.out, 0u);
}

void decode_dirs_bug_files() {
    const auto data = load("tests/fixtures/lha/lha_amiga_122/lh0_dirs_bug.lzh");
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 5u);
    CHECK_EQ(index.streams.size(), 4u);
    HeapBlocks blocks;
    {
        ArchiveArena arena(blocks.source());
        LhaStream stream(arena);
        u32 files = 0;
        for (const ArchiveItem& item : index.items) {
            if (item.directory) {
                CHECK_EQ(item.stream, kNoStream);
                continue;
            }
            ++files;
            CHECK_EQ(item.size, 6u);
            CHECK_EQ(stream.open(index.streams[item.stream]), LhaStatus::Ok);
            std::vector<u8> out(item.size);
            CHECK_EQ(stream.read(out.data(), item.size), item.size);
            CHECK(stream.finished());
            CHECK_EQ(stream.status(), LhaStatus::Ok);
            CHECK_EQ(stream.crc(), static_cast<u16>(item.crc));
            CHECK(digest_text(out) ==
                  "b81c5fd8c33901fa9d65e88d01fac74be043c7055eb5247d5d1663c3c46d4985");
        }
        CHECK_EQ(files, 4u);
    }
    CHECK_EQ(blocks.out, 0u);
}

void every_method_decodes() {
    const char* const gpl_sha =
        "8177f97513213526df2cf6184d8ff986c675afb514d4e68a404010521b880643";
    const struct {
        const char* path;
        const char* method;
    } gpl[] = {
        {"tests/fixtures/lha/lha_amiga_122/lh4.lzh", "-lh4-"},
        {"tests/fixtures/lha/lha_amiga_122/lh5.lzh", "-lh5-"},
        {"tests/fixtures/lha/lha_amiga_212/lh1.lzh", "-lh1-"},
        {"tests/fixtures/lha/lha_amiga_212/lh6.lzh", "-lh6-"},
        {"tests/fixtures/lha/explzh_723/h2_lh7.lzh", "-lh7-"},
        {"tests/fixtures/lha/larc333/lz5.lzs", "-lz5-"},
        {"tests/fixtures/lha/lha_os2_208/h3_lh5.lzh", "-lh5-"},
    };
    for (const auto& c : gpl) {
        check_single_entry(c.path, c.method, 18092u, gpl_sha);
    }
    check_single_entry("tests/fixtures/lha/lha_amiga_122/lh0.lzh", "-lh0-", 6829u,
                       "5c423e9bdf915d23972369959f5a71bfbcc1d32d09fb8d7198755861d289966e");
    check_single_entry("tests/fixtures/lha/larc333/lz4.lzs", "-lz4-", 6829u,
                       "5c423e9bdf915d23972369959f5a71bfbcc1d32d09fb8d7198755861d289966e");
    check_single_entry("tests/fixtures/lha/larc333/initial.lzs", "-lz5-", 4234u,
                       "9ca4f11d7f7f42b51c3052936eef90587feb718358813b21298c2cc5e30ff095");
    const char* const hello_sha =
        "a948904f2f0f479b8f8197694b30184b0d2ed1c1cd2a1ec0fb85d299a192a447";
    check_single_entry("tests/fixtures/lha/lha_amiga_122/level1.lzh", "-lh0-", 12u, hello_sha);
    check_single_entry("tests/fixtures/lha/lha_amiga_212/level2.lzh", "-lh0-", 12u, hello_sha);
    check_single_entry("tests/fixtures/lha/lha_amiga_122/subdir.lzh", "-lh0-", 12u, hello_sha);
    const char* const meta_sha =
        "23b17d47b897a5d8add97146af48bb67e988960960efe93a145616b8597882a9";
    check_single_entry("tests/fixtures/lha/morphos_lha_2717/h0_metadata.lzh", "-lh0-", 29u,
                       meta_sha);
    check_single_entry("tests/fixtures/lha/morphos_lha_2717/h2_metadata.lzh", "-lh0-", 29u,
                       meta_sha);
    decode_dirs_bug_files();
}

void unsupported_methods() {
    CHECK(!LhaStream::supported("-lh3-"));
    CHECK(!LhaStream::supported("-lh2-"));
    CHECK(LhaStream::supported("-lh5-"));
    CHECK(LhaStream::supported("-lh0-"));
    CHECK(LhaStream::supported("-lzs-"));
    CHECK(!LhaStream::supported("-pm1-"));
    CHECK(!LhaStream::supported("-pm2-"));
    CHECK(LhaStream::supported("-pm0-"));

    const auto data = load("tests/fixtures/lha/unlha32/lh3.lzh");
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    HeapBlocks blocks;
    {
        ArchiveArena arena(blocks.source());
        LhaStream stream(arena);
        CHECK_EQ(stream.open(index.streams[index.items[0].stream]), LhaStatus::Unsupported);
    }
    CHECK_EQ(blocks.out, 0u);
}

void damaged_truncated_and_gone() {
    {
        auto data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
        SpanSource probe(data.data(), data.size());
        ArchiveIndex original;
        CHECK_EQ(lha_parse(probe, DosStamp{0u, 0u, 0u}, original), ArchiveError::None);
        const ArchiveStream& record = original.streams[original.items[0].stream];
        data[static_cast<usize>(record.data_offset + record.packed_size / 2)] ^= 0x5a;
        SpanSource source(data.data(), data.size());
        ArchiveIndex index;
        CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        const ArchiveItem& item = index.items[0];
        HeapBlocks blocks;
        {
            ArchiveArena arena(blocks.source());
            LhaStream stream(arena);
            CHECK_EQ(stream.open(index.streams[item.stream]), LhaStatus::Ok);
            std::vector<u8> out(item.size);
            const u32 got = stream.read(out.data(), item.size);
            CHECK(got <= item.size);
            CHECK(stream.status() == LhaStatus::Damaged ||
                  (got == item.size && stream.crc() != static_cast<u16>(item.crc)));
        }
        CHECK_EQ(blocks.out, 0u);
    }
    {
        const auto data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
        SpanSource full(data.data(), data.size());
        ArchiveIndex index;
        CHECK_EQ(lha_parse(full, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        const ArchiveItem& item = index.items[0];
        ArchiveStream& record = index.streams[item.stream];
        const u64 cut = record.data_offset + record.packed_size / 2;
        std::vector<u8> truncated(
            data.begin(),
            data.begin() + static_cast<std::vector<u8>::difference_type>(cut));
        SpanSource cut_source(truncated.data(), truncated.size());
        record.source = &cut_source;
        HeapBlocks blocks;
        {
            ArchiveArena arena(blocks.source());
            LhaStream stream(arena);
            CHECK_EQ(stream.open(record), LhaStatus::Ok);
            std::vector<u8> out(item.size);
            const u32 got = stream.read(out.data(), item.size);
            CHECK(got < item.size);
            CHECK(stream.status() == LhaStatus::Damaged ||
                  stream.status() == LhaStatus::Gone ||
                  stream.status() == LhaStatus::SourceError);
        }
        CHECK_EQ(blocks.out, 0u);
    }
    {
        const auto data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
        SpanSource source(data.data(), data.size());
        ArchiveIndex index;
        CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
        const ArchiveItem& item = index.items[0];
        HeapBlocks blocks;
        {
            ArchiveArena arena(blocks.source());
            LhaStream stream(arena);
            CHECK_EQ(stream.open(index.streams[item.stream]), LhaStatus::Ok);
            source.set_present(false);
            std::vector<u8> out(item.size);
            CHECK(stream.read(out.data(), item.size) < item.size);
            CHECK_EQ(stream.status(), LhaStatus::Gone);
        }
        CHECK_EQ(blocks.out, 0u);
    }
}

struct SavedImage {
    LhaCheckpoint checkpoint;
    std::vector<u8> image;
};

void check_slices(const char* path) {
    const auto data = load(path);
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    const ArchiveItem& item = index.items[0];
    ArchiveStream& record = index.streams[item.stream];
    std::vector<u8> full(item.size);
    std::vector<SavedImage> saved;
    HeapBlocks blocks;
    {
        ArchiveArena arena(blocks.source());
        {
            LhaStream sequential(arena);
            CHECK_EQ(sequential.open(record), LhaStatus::Ok);
            auto save = [&]() {
                SavedImage state;
                state.checkpoint = sequential.checkpoint();
                state.image.resize(sequential.checkpoint_bytes());
                CHECK(!state.image.empty());
                sequential.save_image(state.image.data());
                saved.push_back(std::move(state));
            };
            save();
            u32 pos = 0;
            while (pos < item.size) {
                const u32 step = item.size - pos < 1024u ? item.size - pos : 1024u;
                CHECK_EQ(sequential.read(full.data() + pos, step), step);
                pos += step;
                save();
            }
            CHECK(sequential.finished());
            CHECK_EQ(sequential.crc(), static_cast<u16>(item.crc));
        }
        u32 rng = 0x9e3779b9u ^ item.size;
        auto next_random = [&rng]() {
            rng = rng * 1664525u + 1013904223u;
            return rng;
        };
        std::vector<u8> part(4096);
        for (u32 trial = 0; trial < 24; ++trial) {
            const u32 target = next_random() % item.size;
            std::vector<u32> candidates;
            for (usize i = 0; i < saved.size(); ++i) {
                if (saved[i].checkpoint.position <= target) {
                    candidates.push_back(static_cast<u32>(i));
                }
            }
            CHECK(!candidates.empty());
            const SavedImage& from = saved[candidates[next_random() % candidates.size()]];
            const u32 extra = 1u + next_random() % 4096u;
            const u32 target_end = target + extra > item.size ? item.size : target + extra;
            LhaStream stream(arena);
            CHECK_EQ(stream.open_at(record, from.checkpoint, from.image.data()), LhaStatus::Ok);
            CHECK_EQ(stream.checkpoint().consumed, from.checkpoint.consumed);
            CHECK_EQ(stream.position(), from.checkpoint.position);
            CHECK_EQ(stream.crc(), from.checkpoint.crc);
            u32 at = from.checkpoint.position;
            bool same = true;
            while (at < target_end) {
                const u32 remaining = target_end - at;
                const u32 cap = static_cast<u32>(part.size());
                const u32 step = 1u + next_random() % (remaining < cap ? remaining : cap);
                CHECK_EQ(stream.read(part.data(), step), step);
                for (u32 i = 0; i < step; ++i) {
                    if (part[i] != full[at + i]) {
                        same = false;
                    }
                }
                at += step;
            }
            CHECK(same);
            if (target_end == item.size) {
                CHECK(stream.finished());
                CHECK_EQ(stream.status(), LhaStatus::Ok);
            }
            const u64 used = arena.used_bytes();
            const SavedImage& reopened = saved[candidates[next_random() % candidates.size()]];
            CHECK_EQ(stream.open_at(record, reopened.checkpoint, reopened.image.data()),
                     LhaStatus::Ok);
            CHECK_EQ(stream.checkpoint().consumed, reopened.checkpoint.consumed);
            CHECK_EQ(arena.used_bytes(), used);
        }
    }
    CHECK_EQ(blocks.out, 0u);
}

// Two streams open on one stream record read their own input.
void two_streams_open_at_once() {
    const auto data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    const ArchiveItem& item = index.items[0];
    ArchiveStream& record = index.streams[item.stream];
    HeapBlocks blocks;
    {
        ArchiveArena arena(blocks.source());
        LhaStream whole(arena);
        CHECK_EQ(whole.open(record), LhaStatus::Ok);
        std::vector<u8> expected(item.size);
        CHECK_EQ(whole.read(expected.data(), item.size), item.size);
        whole.close();

        LhaStream first(arena);
        LhaStream second(arena);
        CHECK_EQ(first.open(record), LhaStatus::Ok);
        CHECK_EQ(second.open(record), LhaStatus::Ok);
        std::vector<u8> a(item.size);
        std::vector<u8> b(item.size);
        u32 got_a = 0;
        u32 got_b = 0;
        while (got_a < item.size || got_b < item.size) {
            const u32 step_a = item.size - got_a < 97u ? item.size - got_a : 97u;
            const u32 step_b = item.size - got_b < 61u ? item.size - got_b : 61u;
            if (step_a != 0) {
                CHECK_EQ(first.read(a.data() + got_a, step_a), step_a);
                got_a += step_a;
            }
            if (step_b != 0) {
                CHECK_EQ(second.read(b.data() + got_b, step_b), step_b);
                got_b += step_b;
            }
        }
        CHECK(a == expected);
        CHECK(b == expected);
        // Closing one leaves the other readable.
        first.close();
        CHECK_EQ(second.open(record), LhaStatus::Ok);
        CHECK_EQ(second.read(b.data(), item.size), item.size);
        CHECK(b == expected);
    }
    CHECK_EQ(blocks.out, 0u);
}

void slices_restore_matches_sequential() {
    check_slices("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    check_slices("tests/fixtures/lha/explzh_723/h2_lh7.lzh");
}

void input_cursor_reads_in_chunks() {
    const auto data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    const ArchiveItem& item = index.items[0];
    const u32 before = source.reads();
    HeapBlocks blocks;
    {
        ArchiveArena arena(blocks.source());
        LhaStream stream(arena);
        CHECK_EQ(stream.open(index.streams[item.stream]), LhaStatus::Ok);
        std::vector<u8> out(item.size);
        CHECK_EQ(stream.read(out.data(), item.size), item.size);
        CHECK(stream.finished());
        CHECK_EQ(stream.crc(), static_cast<u16>(item.crc));
        CHECK(source.reads() > before);
        CHECK(source.reads() - before <= 3u);
    }
    CHECK_EQ(blocks.out, 0u);
}

void refused_arena_reports_no_memory() {
    const auto data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    const ArchiveItem& item = index.items[0];
    HeapBlocks blocks;
    blocks.allow = false;
    ArchiveArena arena(blocks.source());
    LhaStream stream(arena);
    CHECK_EQ(stream.open(index.streams[item.stream]), LhaStatus::NoMemory);
    CHECK_EQ(arena.used_bytes(), 0u);
    CHECK_EQ(blocks.out, 0u);
}

void stored_entry_slices() {
    const auto data = load("tests/fixtures/lha/lha_amiga_122/lh0.lzh");
    SpanSource source(data.data(), data.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    const ArchiveItem& item = index.items[0];
    std::vector<u8> out(item.size);
    HeapBlocks blocks;
    {
        ArchiveArena arena(blocks.source());
        LhaStream stream(arena);
        CHECK_EQ(stream.open(index.streams[item.stream]), LhaStatus::Ok);
        CHECK_EQ(stream.checkpoint_bytes(), 0u);
        u32 pos = 0;
        for (u32 i = 0; i < 7u; ++i) {
            const u32 remaining = item.size - pos;
            const u32 step = i == 6u ? remaining : remaining / (7u - i);
            CHECK_EQ(stream.read(out.data() + pos, step), step);
            pos += step;
        }
        CHECK_EQ(pos, item.size);
        CHECK(stream.finished());
        CHECK_EQ(stream.status(), LhaStatus::Ok);
        CHECK_EQ(stream.crc(), static_cast<u16>(item.crc));
    }
    CHECK_EQ(blocks.out, 0u);
    CHECK(digest_text(out) ==
          "5c423e9bdf915d23972369959f5a71bfbcc1d32d09fb8d7198755861d289966e");
}

void empty_entry_needs_no_decoder() {
    std::vector<u8> lzh(24, 0);
    lzh[0] = 22;
    const char method[] = "-lh0-";
    for (u32 i = 0; i < 5u; ++i) {
        lzh[2 + i] = static_cast<u8>(method[i]);
    }
    lzh[20] = 0;
    lzh[21] = 0;
    u32 sum = 0;
    for (usize i = 2; i < lzh.size(); ++i) {
        sum += lzh[i];
    }
    lzh[1] = static_cast<u8>(sum);
    SpanSource source(lzh.data(), lzh.size());
    ArchiveIndex index;
    CHECK_EQ(lha_parse(source, DosStamp{0u, 0u, 0u}, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    const ArchiveItem& item = index.items[0];
    CHECK_EQ(item.size, 0u);
    HeapBlocks blocks;
    {
        ArchiveArena arena(blocks.source());
        LhaStream stream(arena);
        CHECK_EQ(stream.open(index.streams[item.stream]), LhaStatus::Ok);
        u8 byte = 0xaa;
        CHECK_EQ(stream.read(&byte, 1), 0u);
        CHECK(stream.finished());
        CHECK_EQ(stream.status(), LhaStatus::Ok);
    }
    CHECK_EQ(blocks.out, 0u);
}

// Amiga LhA writes an empty directory as an empty -lh0- entry whose name ends in a backslash.
void empty_file_named_like_a_directory() {
    const char name[] = "Dir\\";
    std::vector<u8> data = {0, 0, '-', 'l', 'h', '0', '-', 0, 0, 0, 0, 0, 0, 0, 0,
                            0, 0, 0x21, 0x00, 0x10, 0, 0};
    data[0] = static_cast<u8>(22 + sizeof(name) - 1);
    data[21] = static_cast<u8>(sizeof(name) - 1);
    data.insert(data.end(), name, name + sizeof(name) - 1);
    data.push_back(0);
    data.push_back(0);
    u8 sum = 0;
    for (u32 i = 2; i < data.size(); ++i) {
        sum = static_cast<u8>(sum + data[i]);
    }
    data[1] = sum;
    ArchiveIndex index;
    CHECK_EQ(parse_bytes(data, index), ArchiveError::None);
    CHECK_EQ(index.items.size(), 1u);
    CHECK(index.items[0].directory);
    CHECK_EQ(index.items[0].stream, kNoStream);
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
    level2_crc_extension_of_any_length();
    two_entry_archive_and_corruption();
    truncation_never_breaks();
    invalid_msdos_date_uses_fallback();
    lh5_reads_are_few();
    every_method_decodes();
    unsupported_methods();
    damaged_truncated_and_gone();
    two_streams_open_at_once();
    slices_restore_matches_sequential();
    input_cursor_reads_in_chunks();
    refused_arena_reports_no_memory();
    stored_entry_slices();
    empty_entry_needs_no_decoder();
    empty_file_named_like_a_directory();
    return check::finish("test_lha_archive");
}
