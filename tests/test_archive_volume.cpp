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

#include "archive/archive_cache.hpp"
#include "archive/archive_item.hpp"
#include "archive/archive_names.hpp"
#include "archive/archive_source.hpp"
#include "archive/archive_volume.hpp"
#include "archive/lhasa_api.hpp"
#include "archive/lzx_header.hpp"
#include "check.hpp"
#include "dos_date.hpp"
#include "dos_errors.hpp"
#include "lzx_writer.hpp"
#include "ram_fs.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace hombre;
using namespace lzx_test;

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

struct HeapBlocks {
    bool allow = true;
    u32 out = 0;
    u64 free_answer = 0;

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
    static u64 free_bytes(void* ctx) {
        return static_cast<HeapBlocks*>(ctx)->free_answer;
    }
    HighBlockSource source() {
        return HighBlockSource{this, &take, &give, &at, &free_bytes};
    }
};

struct FakeStore {
    std::vector<u8> mem = std::vector<u8>(1u << 20);
    u32 bump = 16;
    u32 live = 0;
    u32 days = 100;
    u32 minute = 200;
    u32 tick = 300;
};

u32 fake_alloc(void* ctx, u32 bytes) {
    FakeStore& store = *static_cast<FakeStore*>(ctx);
    if (static_cast<usize>(store.bump) + bytes > store.mem.size()) {
        return 0;
    }
    const u32 addr = store.bump;
    store.bump += bytes;
    store.live += bytes;
    return addr;
}

void fake_free(void* ctx, u32, u32 bytes) {
    FakeStore& store = *static_cast<FakeStore*>(ctx);
    CHECK(store.live >= bytes);
    store.live -= bytes;
}

void fake_read(void* ctx, u32 data, u32 pos, u8* dst, u32 n) {
    const FakeStore& store = *static_cast<FakeStore*>(ctx);
    CHECK(static_cast<usize>(data) + pos + n <= store.mem.size());
    std::memcpy(dst, store.mem.data() + data + pos, n);
}

void fake_write(void* ctx, u32 data, u32 pos, const u8* src, u32 n) {
    FakeStore& store = *static_cast<FakeStore*>(ctx);
    CHECK(static_cast<usize>(data) + pos + n <= store.mem.size());
    std::memcpy(store.mem.data() + data + pos, src, n);
}

void fake_now(void* ctx, u32& days, u32& minute, u32& tick) {
    const FakeStore& store = *static_cast<FakeStore*>(ctx);
    days = store.days;
    minute = store.minute;
    tick = store.tick;
}

RamFs::Store wire(FakeStore& store) {
    RamFs::Store wired;
    wired.ctx = &store;
    wired.alloc = fake_alloc;
    wired.free = fake_free;
    wired.read = fake_read;
    wired.write = fake_write;
    wired.now = fake_now;
    return wired;
}

struct LogCapture {
    std::vector<std::string> lines;

    static void put(void* ctx, const char* line) {
        static_cast<LogCapture*>(ctx)->lines.push_back(std::string(line));
    }
};

struct LhaEntry {
    std::string name;
    std::string note;
    std::vector<u8> data;
    u8 attribute = 0;
    u16 time = 0;
    u16 date = 0;
};

u16 lha_time(u32 hour, u32 minute, u32 second) {
    return static_cast<u16>((hour << 11) | (minute << 5) | (second / 2u));
}

u16 lha_date(u32 year, u32 month, u32 day) {
    return static_cast<u16>(((year - 1980u) << 9) | (month << 5) | day);
}

void append_lha_stored(std::vector<u8>& archive, const LhaEntry& entry) {
    std::vector<u8> field(entry.name.begin(), entry.name.end());
    if (!entry.note.empty()) {
        field.push_back(0);
        field.insert(field.end(), entry.note.begin(), entry.note.end());
    }
    CHECK(field.size() <= 233u);
    const u32 field_len = static_cast<u32>(field.size());
    const u32 hsize = 22u + field_len;
    const u32 base_size = hsize + 2u;
    std::vector<u8> header(base_size, 0);
    header[0] = static_cast<u8>(hsize);
    header[2] = '-';
    header[3] = 'l';
    header[4] = 'h';
    header[5] = '0';
    header[6] = '-';
    const u32 packed = static_cast<u32>(entry.data.size());
    for (u32 i = 0; i < 4u; ++i) {
        header[7 + i] = static_cast<u8>(packed >> (i * 8u));
        header[11 + i] = static_cast<u8>(packed >> (i * 8u));
    }
    header[15] = static_cast<u8>(entry.time & 0xFFu);
    header[16] = static_cast<u8>(entry.time >> 8);
    header[17] = static_cast<u8>(entry.date & 0xFFu);
    header[18] = static_cast<u8>(entry.date >> 8);
    header[19] = entry.attribute;
    header[20] = 0;
    header[21] = static_cast<u8>(field_len);
    for (u32 i = 0; i < field_len; ++i) {
        header[22 + i] = field[i];
    }
    u16 crc = 0;
    u8 dummy = 0;
    lha_crc16_buf(&crc, entry.data.empty() ? &dummy : const_cast<u8*>(entry.data.data()),
                  entry.data.size());
    header[22 + field_len] = static_cast<u8>(crc & 0xFFu);
    header[23 + field_len] = static_cast<u8>(crc >> 8);
    u32 sum = 0;
    for (u32 i = 2; i < base_size; ++i) {
        sum += header[i];
    }
    header[1] = static_cast<u8>(sum);
    archive.insert(archive.end(), header.begin(), header.end());
    archive.insert(archive.end(), entry.data.begin(), entry.data.end());
}

std::vector<u8> bytes_of(const std::string& text) {
    return std::vector<u8>(text.begin(), text.end());
}

Entry lzx_entry(const std::string& name, const std::vector<u8>& data, u8 attribute = 0x0Fu,
                u32 packed_date = 0, const std::string& comment = std::string()) {
    Entry entry;
    entry.name = name;
    entry.data = data;
    entry.attribute = attribute;
    entry.packed_date = packed_date;
    entry.comment = comment;
    return entry;
}

std::vector<u8> pattern_bytes(u32 count, u8 start) {
    std::vector<u8> out(count);
    for (u32 i = 0; i < count; ++i) {
        out[i] = static_cast<u8>(start + static_cast<u8>(i % 7u));
    }
    return out;
}

DosStamp stamp_of(u32 year, u32 month, u32 day, u32 hour, u32 minute, u32 second) {
    return dos_stamp_from_civil(CivilTime{year, month, day, hour, minute, second});
}

void check_date(const RamFs::Date& date, const DosStamp& stamp) {
    CHECK_EQ(date.days, stamp.days);
    CHECK_EQ(date.minute, stamp.minutes);
    CHECK_EQ(date.tick, stamp.ticks);
}

struct Mount {
    HeapBlocks blocks;
    ArchiveCache cache;
    FakeStore fake;
    SpanSource* source;
    ArchiveVolume volume;
    ArchiveBuildResult result;
    LogCapture logs;

    Mount(const std::vector<u8>& data, u32 id, const char* file_name,
          const char* device = "LH0", const DosStamp& volume_date = DosStamp{0u, 0u, 0u})
        : cache(blocks.source()),
          source(new SpanSource(data.data(), data.size())),
          volume(cache, id, source) {
        result = volume.build(wire(fake), file_name, device, volume_date, &LogCapture::put, &logs);
    }
};

u32 node_at(const RamFs& fs, const char* path) {
    u32 node = RamFs::kNone;
    CHECK_EQ(fs.find_path(path, node), 0u);
    return node;
}

std::vector<u8> read_node(const RamFs& fs, u32 node) {
    const u32 size = fs.node(node).size;
    std::vector<u8> out(size);
    u32 got = 0;
    CHECK_EQ(fs.read(node, 0, out.data(), size, got), 0u);
    CHECK_EQ(got, size);
    return out;
}

std::string clean_text(const char* path) {
    const u32 length = static_cast<u32>(std::strlen(path));
    std::vector<char> out(length + 2, '\x7f');
    const u32 written = archive_clean_path(path, length, out.data());
    CHECK_EQ(std::strlen(out.data()), written);
    return std::string(out.data());
}

std::string volume_text(const char* file_name, const char* device = "LH0") {
    char out[RamFs::kMaxName + 1]{};
    const u32 length = archive_volume_name(file_name, device, out);
    CHECK_EQ(std::strlen(out), length);
    return std::string(out);
}

std::string shortened_text(const std::string& full, u32 number) {
    char out[31]{};
    archive_short_name(full.c_str(), static_cast<u32>(full.size()), number, out);
    return std::string(out);
}

void names_and_paths() {
    CHECK(clean_text("a/b/c") == "a/b/c");
    CHECK(clean_text("/a//b/./c/") == "a/b/c");
    CHECK(clean_text("../x") == "x");
    CHECK(clean_text("dev:foo/bar") == "foo/bar");
    CHECK(clean_text("dev:") == "");
    CHECK(clean_text("a/b:c") == "a/b_c");
    std::string control = "a";
    control.push_back('\x01');
    control += "b";
    CHECK(clean_text(control.c_str()) == "a_b");
    CHECK(clean_text("Shapes/../../x") == "Shapes/x");
    CHECK(clean_text("") == "");
    CHECK(clean_text("/") == "");
    CHECK(clean_text(".") == "");
    CHECK(clean_text("..") == "");
    CHECK(clean_text("dir/") == "dir");
    CHECK(clean_text("/dev:foo/bar") == "foo/bar");

    const char high[] = {'a', static_cast<char>(0xE9), 'b'};
    char high_out[4]{};
    CHECK_EQ(archive_clean_path(high, 3, high_out), 3u);
    CHECK_EQ(static_cast<u8>(high_out[0]), static_cast<u8>('a'));
    CHECK_EQ(static_cast<u8>(high_out[1]), static_cast<u8>(0xE9));
    CHECK_EQ(static_cast<u8>(high_out[2]), static_cast<u8>('b'));

    char slice_out[8]{};
    CHECK_EQ(archive_clean_path("abc/def", 3, slice_out), 3u);
    CHECK(std::string(slice_out) == "abc");

    CHECK(volume_text("Nexus 7 (The Party 1994).lha") == "Nexus 7 (The Party 1994)");
    CHECK(volume_text("Nexus7.lha") == "Nexus7");
    CHECK(volume_text("RP-XAD90.LZX") == "RP-XAD90");
    CHECK(volume_text("dir/sub/Foo.LZH") == "Foo");
    CHECK(volume_text(".lha") == "LH0");
    CHECK(volume_text("a:b/c.lha") == "c");
    CHECK(volume_text("  x  .lzx") == "x");
    CHECK(volume_text("A\tB.lha") == "AB");
    CHECK(volume_text("") == "LH0");
    CHECK(volume_text("   ") == "LH0");
    CHECK(volume_text("dev:foo.lha") == "foo");
    CHECK(volume_text("x.lha.lha") == "x.lha");
    CHECK(volume_text(".lha", "DEV") == "DEV");
    const std::string forty(40, 'a');
    CHECK(volume_text(forty.c_str()) == std::string(30, 'a'));

    std::string long_name;
    for (u32 i = 0; i < 40u; ++i) {
        long_name.push_back(static_cast<char>('a' + (i % 26u)));
    }
    CHECK(shortened_text(long_name, 0) == long_name.substr(0, 30));
    CHECK(shortened_text(long_name, 1) == long_name.substr(0, 28) + "~1");
    CHECK(shortened_text(long_name, 9) == long_name.substr(0, 28) + "~9");
    CHECK(shortened_text(long_name, 10) == long_name.substr(0, 27) + "~10");
    CHECK(shortened_text(long_name, 100) == long_name.substr(0, 26) + "~100");
    CHECK_EQ(shortened_text(long_name, 10).size(), 30u);
}

void lzx_tree_shape() {
    const u32 packed_one = pack_date(2021, 3, 14, 15, 9, 26);
    const u32 packed_two = pack_date(2022, 4, 15, 16, 10, 28);
    const u32 packed_dir = pack_date(2019, 11, 2, 8, 0, 4);
    const std::vector<u8> data1 = bytes_of("alpha");
    const std::vector<u8> data2 = bytes_of("beta beta");
    const std::vector<u8> data3 = bytes_of("gamma");
    const std::vector<u8> data4 = bytes_of("delta");
    const std::string long_comment(90, 'n');

    std::vector<u8> archive = info_header();
    append_stored(archive, lzx_entry("dir/sub/file1.bin", data1, 0x05, packed_one, "note one"));
    append_stored(archive, lzx_entry("dir/sub/file2.bin", data2, 0x0F, packed_two, ""));
    append_directory(archive, lzx_entry("explicit/", std::vector<u8>(), 0x07, packed_dir,
                                        "dir note"));
    append_stored(archive, lzx_entry("explicit/inner.txt", data3, 0x05, packed_one, ""));
    append_stored(archive,
                  lzx_entry("explicit/longnote.txt", data4, 0x0F, packed_two, long_comment));

    const DosStamp volume_date{7u, 8u, 9u};
    Mount m(archive, 10u, "My Archive.LZX", "LH0", volume_date);
    CHECK(m.result.error == ArchiveError::None);
    CHECK(m.result.format == ArchiveFormat::Lzx);
    CHECK(!m.result.damaged);
    CHECK_EQ(m.result.damaged_after, 0u);
    CHECK_EQ(m.result.files, 4u);
    CHECK_EQ(m.result.directories, 3u);
    CHECK_EQ(m.volume.files(), 4u);
    CHECK(m.volume.format() == ArchiveFormat::Lzx);
    CHECK_EQ(m.volume.cache_volume(), 10u);
    CHECK(&m.volume.source() == m.source);
    CHECK(m.logs.lines.empty());

    RamFs& fs = m.volume.fs();
    CHECK(fs.valid(0));
    CHECK(std::strcmp(fs.node(0).name, "My Archive") == 0);
    check_date(fs.node(0).date, volume_date);

    const u32 dir = node_at(fs, "dir");
    CHECK_EQ(fs.node(dir).protection, 0u);
    CHECK_EQ(fs.node(dir).comment[0], '\0');
    check_date(fs.node(dir).date, stamp_of(2021, 3, 14, 15, 9, 26));
    const u32 sub = node_at(fs, "dir/sub");
    CHECK_EQ(fs.node(sub).protection, 0u);
    CHECK_EQ(fs.node(sub).comment[0], '\0');
    check_date(fs.node(sub).date, stamp_of(2021, 3, 14, 15, 9, 26));

    const u32 explicit_dir = node_at(fs, "explicit");
    CHECK_EQ(fs.node(explicit_dir).protection, lzx_protection(0x07));
    CHECK(std::strcmp(fs.node(explicit_dir).comment, "dir note") == 0);
    check_date(fs.node(explicit_dir).date, stamp_of(2019, 11, 2, 8, 0, 4));

    const u32 file1 = node_at(fs, "dir/sub/file1.bin");
    const u32 file2 = node_at(fs, "dir/sub/file2.bin");
    const u32 inner = node_at(fs, "explicit/inner.txt");
    const u32 longnote = node_at(fs, "explicit/longnote.txt");
    CHECK_EQ(fs.node(file1).source, 0u);
    CHECK_EQ(fs.node(file2).source, 1u);
    CHECK_EQ(fs.node(inner).source, 3u);
    CHECK_EQ(fs.node(longnote).source, 4u);
    CHECK_EQ(fs.node(file1).size, static_cast<u32>(data1.size()));
    CHECK_EQ(fs.node(file1).protection, lzx_protection(0x05));
    CHECK(std::strcmp(fs.node(file1).comment, "note one") == 0);
    check_date(fs.node(file1).date, stamp_of(2021, 3, 14, 15, 9, 26));
    CHECK_EQ(fs.node(file2).protection, lzx_protection(0x0F));
    CHECK_EQ(fs.node(file2).comment[0], '\0');
    check_date(fs.node(file2).date, stamp_of(2022, 4, 15, 16, 10, 28));
    CHECK_EQ(std::strlen(fs.node(longnote).comment), 79u);
    CHECK(std::string(fs.node(longnote).comment) == std::string(79, 'n'));

    CHECK(read_node(fs, file1) == data1);
    CHECK(read_node(fs, file2) == data2);
    CHECK(read_node(fs, inner) == data3);
    CHECK(read_node(fs, longnote) == data4);
    const u64 backed = static_cast<u64>(data1.size()) + data2.size() + data3.size() +
                       data4.size();
    CHECK_EQ(fs.backed_bytes(), backed);
    CHECK_EQ(fs.bytes_used(), 0ull);

    char path[64]{};
    CHECK_EQ(m.volume.item_path(0u, path, sizeof path), 17u);
    CHECK(std::string(path) == "dir/sub/file1.bin");
    CHECK_EQ(m.volume.item_path(1u, path, sizeof path), 17u);
    CHECK(std::string(path) == "dir/sub/file2.bin");
    CHECK_EQ(m.volume.item_path(2u, path, sizeof path), 0u);
    CHECK(std::string(path) == "");
    CHECK_EQ(m.volume.item_path(3u, path, sizeof path), 18u);
    CHECK(std::string(path) == "explicit/inner.txt");
    CHECK_EQ(m.volume.item_path(4u, path, sizeof path), 21u);
    CHECK(std::string(path) == "explicit/longnote.txt");
}

void lha_fixture_mounts() {
    {
        const std::vector<u8> data = load("tests/fixtures/lha/lha_amiga_122/subdir.lzh");
        Mount m(data, 11u, "subdir.lzh");
        CHECK(m.result.error == ArchiveError::None);
        CHECK(m.result.format == ArchiveFormat::Lha);
        CHECK(!m.result.damaged);
        CHECK_EQ(m.result.files, 1u);
        CHECK_EQ(m.result.directories, 2u);
        CHECK(std::strcmp(m.volume.fs().node(0).name, "subdir") == 0);
        const u32 node = node_at(m.volume.fs(), "subdir/subdir2/hello.txt");
        const RamFs::Node& n = m.volume.fs().node(node);
        CHECK_EQ(n.size, 12u);
        CHECK_EQ(n.protection, 0x02u);
        CHECK_EQ(n.source, 0u);
        const DosStamp expected = stamp_of(1980, 6, 12, 21, 6, 54);
        check_date(n.date, expected);
        CHECK(read_node(m.volume.fs(), node) == bytes_of("hello world\n"));
        CHECK_EQ(m.volume.fs().backed_bytes(), 12ull);
        char path[64]{};
        CHECK_EQ(m.volume.item_path(0u, path, sizeof path), 24u);
        CHECK(std::string(path) == "subdir/subdir2/hello.txt");
        const u32 dir = node_at(m.volume.fs(), "subdir");
        CHECK_EQ(m.volume.fs().node(dir).protection, 0u);
        CHECK_EQ(m.volume.fs().node(dir).comment[0], '\0');
        check_date(m.volume.fs().node(dir).date, expected);
    }
    {
        const std::vector<u8> data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
        Mount m(data, 12u, "lh5.lzh");
        CHECK(m.result.error == ArchiveError::None);
        CHECK(m.result.format == ArchiveFormat::Lha);
        CHECK_EQ(m.result.files, 1u);
        CHECK_EQ(m.result.directories, 0u);
        CHECK(std::strcmp(m.volume.fs().node(0).name, "lh5") == 0);
        const u32 node = node_at(m.volume.fs(), "gpl-2");
        CHECK_EQ(m.volume.fs().node(node).size, 18092u);
        CHECK_EQ(m.volume.fs().node(node).protection, 0x02u);
        CHECK_EQ(m.volume.fs().node(node).source, 0u);
        char path[32]{};
        CHECK_EQ(m.volume.item_path(0u, path, sizeof path), 5u);
        CHECK(std::string(path) == "gpl-2");
    }
    {
        // The header is longer than 64 bytes: the sniff head must hold it.
        const std::vector<u8> data = load("tests/fixtures/lha/long_name/level1_long_name.lzh");
        Mount m(data, 13u, "longname.lzh");
        CHECK(m.result.error == ArchiveError::None);
        CHECK(m.result.format == ArchiveFormat::Lha);
        CHECK_EQ(m.result.files, 1u);
    }
}

void lha_writer_volume() {
    LhaEntry note_entry;
    note_entry.name = "Docs/note.txt";
    note_entry.note = "lha note";
    note_entry.data = bytes_of("lha data");
    note_entry.attribute = 0x06;
    note_entry.time = lha_time(6, 7, 8);
    note_entry.date = lha_date(1995, 4, 5);

    LhaEntry dir_entry;
    dir_entry.name = "Docs/Empty\\";
    dir_entry.note = "dir note";
    dir_entry.attribute = 0x05;
    dir_entry.time = lha_time(9, 10, 12);
    dir_entry.date = lha_date(1996, 7, 8);

    LhaEntry colon_entry;
    colon_entry.name = "dev:foo/bar.txt";
    colon_entry.data = bytes_of("colon");
    colon_entry.attribute = 0x00;
    colon_entry.time = 0;
    colon_entry.date = 0;

    std::vector<u8> archive;
    append_lha_stored(archive, note_entry);
    append_lha_stored(archive, dir_entry);
    append_lha_stored(archive, colon_entry);

    const DosStamp volume_date{4000u, 500u, 600u};
    Mount m(archive, 13u, "MyLha.lzh", "LH0", volume_date);
    CHECK(m.result.error == ArchiveError::None);
    CHECK(m.result.format == ArchiveFormat::Lha);
    CHECK_EQ(m.result.files, 2u);
    CHECK_EQ(m.result.directories, 3u);
    CHECK(m.logs.lines.empty());
    CHECK(std::strcmp(m.volume.fs().node(0).name, "MyLha") == 0);
    check_date(m.volume.fs().node(0).date, volume_date);

    RamFs& fs = m.volume.fs();
    const u32 note = node_at(fs, "Docs/note.txt");
    CHECK_EQ(fs.node(note).protection, 0x06u);
    CHECK_EQ(fs.node(note).source, 0u);
    CHECK(std::strcmp(fs.node(note).comment, "lha note") == 0);
    check_date(fs.node(note).date, stamp_of(1995, 4, 5, 6, 7, 8));
    CHECK(read_node(fs, note) == note_entry.data);

    const u32 empty_dir = node_at(fs, "Docs/Empty");
    CHECK(fs.node(empty_dir).is_dir);
    CHECK_EQ(fs.node(empty_dir).protection, 0x05u);
    CHECK(std::strcmp(fs.node(empty_dir).comment, "dir note") == 0);
    check_date(fs.node(empty_dir).date, stamp_of(1996, 7, 8, 9, 10, 12));

    const u32 docs = node_at(fs, "Docs");
    CHECK_EQ(fs.node(docs).protection, 0u);
    CHECK_EQ(fs.node(docs).comment[0], '\0');
    check_date(fs.node(docs).date, stamp_of(1995, 4, 5, 6, 7, 8));

    const u32 foo = node_at(fs, "foo");
    CHECK_EQ(fs.node(foo).protection, 0u);
    check_date(fs.node(foo).date, volume_date);
    const u32 bar = node_at(fs, "foo/bar.txt");
    CHECK_EQ(fs.node(bar).protection, 0u);
    CHECK_EQ(fs.node(bar).source, 2u);
    CHECK_EQ(fs.node(bar).comment[0], '\0');
    check_date(fs.node(bar).date, volume_date);
    CHECK(read_node(fs, bar) == colon_entry.data);
    CHECK_EQ(fs.backed_bytes(), static_cast<u64>(note_entry.data.size() + colon_entry.data.size()));

    char path[64]{};
    CHECK_EQ(m.volume.item_path(0u, path, sizeof path), 13u);
    CHECK(std::string(path) == "Docs/note.txt");
    CHECK_EQ(m.volume.item_path(1u, path, sizeof path), 0u);
    CHECK_EQ(m.volume.item_path(2u, path, sizeof path), 11u);
    CHECK(std::string(path) == "foo/bar.txt");
}

void directory_item_updates_implicit() {
    const u32 packed_file = pack_date(2018, 2, 3, 4, 5, 6);
    const u32 packed_dir = pack_date(2020, 7, 8, 9, 10, 12);
    std::vector<u8> archive = info_header();
    append_stored(archive, lzx_entry("top/file.txt", bytes_of("data"), 0x05, packed_file, ""));
    append_directory(archive,
                     lzx_entry("top/", std::vector<u8>(), 0x0B, packed_dir, "top note"));
    Mount m(archive, 24u, "update.lzx");
    CHECK(m.result.error == ArchiveError::None);
    CHECK_EQ(m.result.files, 1u);
    CHECK_EQ(m.result.directories, 1u);
    RamFs& fs = m.volume.fs();
    const u32 top = node_at(fs, "top");
    CHECK_EQ(fs.node(top).protection, lzx_protection(0x0B));
    CHECK(std::strcmp(fs.node(top).comment, "top note") == 0);
    check_date(fs.node(top).date, stamp_of(2020, 7, 8, 9, 10, 12));
    const u32 file = node_at(fs, "top/file.txt");
    CHECK_EQ(fs.node(file).protection, lzx_protection(0x05));
    check_date(fs.node(file).date, stamp_of(2018, 2, 3, 4, 5, 6));
}

void duplicate_and_clashes() {
    std::vector<u8> archive = info_header();
    append_stored(archive, lzx_entry("dup.txt", bytes_of("first")));
    append_stored(archive, lzx_entry("dup.txt", bytes_of("second!")));
    append_stored(archive, lzx_entry("thing", bytes_of("x")));
    append_directory(archive, lzx_entry("thing/", std::vector<u8>()));
    append_directory(archive, lzx_entry("folder/", std::vector<u8>()));
    append_stored(archive, lzx_entry("folder", bytes_of("no")));
    append_stored(archive, lzx_entry("file", bytes_of("root")));
    append_stored(archive, lzx_entry("file/child.txt", bytes_of("no")));
    append_stored(archive, lzx_entry("wrapped/data.txt", bytes_of("ok")));
    append_stored(archive, lzx_entry("wrapped", bytes_of("no")));

    Mount m(archive, 14u, "clash.lzx");
    CHECK(m.result.error == ArchiveError::None);
    CHECK_EQ(m.result.files, 4u);
    CHECK_EQ(m.result.directories, 2u);

    const std::vector<std::string> expected = {
        "archive: LH0: thing: clashes with a file",
        "archive: LH0: folder: clashes with a directory",
        "archive: LH0: file/child.txt: clashes with a file",
        "archive: LH0: wrapped: clashes with a directory",
    };
    CHECK_EQ(m.logs.lines.size(), expected.size());
    for (usize i = 0; i < expected.size() && i < m.logs.lines.size(); ++i) {
        CHECK(m.logs.lines[i] == expected[i]);
    }

    RamFs& fs = m.volume.fs();
    const u32 dup = node_at(fs, "dup.txt");
    CHECK_EQ(fs.node(dup).size, 7u);
    CHECK_EQ(fs.node(dup).source, 1u);
    CHECK(read_node(fs, dup) == bytes_of("second!"));
    char path[64]{};
    CHECK_EQ(m.volume.item_path(0u, path, sizeof path), 0u);
    CHECK(std::string(path) == "");
    CHECK_EQ(m.volume.item_path(1u, path, sizeof path), 7u);
    CHECK(std::string(path) == "dup.txt");
    CHECK_EQ(m.volume.item_path(3u, path, sizeof path), 0u);
    CHECK_EQ(m.volume.item_path(7u, path, sizeof path), 0u);
    CHECK_EQ(m.volume.item_path(8u, path, sizeof path), 16u);
    CHECK(std::string(path) == "wrapped/data.txt");
    CHECK_EQ(m.volume.item_path(9u, path, sizeof path), 0u);

    CHECK(fs.node(node_at(fs, "thing")).is_dir == false);
    CHECK(fs.node(node_at(fs, "folder")).is_dir);
    CHECK(fs.node(node_at(fs, "file")).is_dir == false);
    CHECK(fs.node(node_at(fs, "wrapped")).is_dir);
    u32 missing = RamFs::kNone;
    CHECK(fs.find_path("file/child.txt", missing) != 0);
    CHECK(read_node(fs, node_at(fs, "wrapped/data.txt")) == bytes_of("ok"));
    CHECK_EQ(fs.backed_bytes(), 14ull);
}

void shortening() {
    const std::string base(30, 'q');
    const std::string long_one = base + "EXTRA1";
    const std::string long_two = base + "EXTRA2";
    const std::string long_one_upper = std::string(30, 'Q') + "EXTRA1";
    const std::string long_dir(40, 'Z');
    const std::string case_a = std::string(30, 'm') + "one";
    const std::string case_b = std::string(30, 'M') + "two";
    const std::string collision_base(30, 'k');

    const std::string base_short = shortened_text(long_one, 0);
    const std::string long_two_short = shortened_text(long_two, 1);
    const std::string long_dir_short = shortened_text(long_dir, 0);
    const std::string case_a_short = shortened_text(case_a, 0);
    const std::string case_b_short = shortened_text(case_b, 1);

    std::vector<u8> archive = info_header();
    std::vector<std::string> expected_logs;
    auto log_shortened = [&](const std::string& full, const std::string& short_name) {
        expected_logs.push_back("archive: LH0: name shortened: " + full + " as " + short_name);
    };

    append_stored(archive, lzx_entry("dir/" + long_one, bytes_of("l1a")));
    log_shortened(long_one, base_short);
    append_stored(archive, lzx_entry("dir/" + long_two, bytes_of("l2")));
    log_shortened(long_two, long_two_short);
    append_stored(archive, lzx_entry("dir/" + long_one, bytes_of("l1b")));
    append_stored(archive, lzx_entry("dir/" + long_one_upper, bytes_of("l1c")));
    append_stored(archive, lzx_entry(long_dir + "/a.txt", bytes_of("a")));
    log_shortened(long_dir, long_dir_short);
    append_stored(archive, lzx_entry(long_dir + "/b.txt", bytes_of("b")));
    append_stored(archive, lzx_entry("case/" + case_a, bytes_of("ca")));
    log_shortened(case_a, case_a_short);
    append_stored(archive, lzx_entry("case/" + case_b, bytes_of("cb")));
    log_shortened(case_b, case_b_short);

    std::vector<std::string> collision_short;
    for (u32 i = 0; i < 12u; ++i) {
        const std::string full = collision_base + "x" + std::to_string(i);
        const std::string short_name = shortened_text(full, i == 0 ? 0u : i);
        collision_short.push_back(short_name);
        append_stored(archive,
                      lzx_entry("collisions/" + full, bytes_of("c" + std::to_string(i))));
        log_shortened(full, short_name);
    }

    Mount m(archive, 15u, "short.lzx");
    CHECK(m.result.error == ArchiveError::None);
    CHECK_EQ(m.result.files, 18u);
    CHECK_EQ(m.result.directories, 4u);
    CHECK_EQ(m.logs.lines.size(), expected_logs.size());
    for (usize i = 0; i < expected_logs.size() && i < m.logs.lines.size(); ++i) {
        CHECK(m.logs.lines[i] == expected_logs[i]);
    }

    RamFs& fs = m.volume.fs();
    const u32 one = node_at(fs, ("dir/" + base_short).c_str());
    CHECK(fs.node(one).source == 3u);
    CHECK(read_node(fs, one) == bytes_of("l1c"));
    const u32 two = node_at(fs, ("dir/" + long_two_short).c_str());
    CHECK(read_node(fs, two) == bytes_of("l2"));
    u32 children = 0;
    fs.list(node_at(fs, "dir"), [&](u32) { ++children; });
    CHECK_EQ(children, 2u);

    char path[128]{};
    CHECK_EQ(m.volume.item_path(0u, path, sizeof path), 0u);
    CHECK_EQ(m.volume.item_path(2u, path, sizeof path), 0u);
    CHECK_EQ(m.volume.item_path(3u, path, sizeof path), static_cast<u32>(4 + base_short.size()));
    CHECK(std::string(path) == "dir/" + base_short);
    CHECK_EQ(m.volume.item_path(1u, path, sizeof path),
             static_cast<u32>(4 + long_two_short.size()));
    CHECK(std::string(path) == "dir/" + long_two_short);

    const u32 long_dir_node = node_at(fs, long_dir_short.c_str());
    CHECK(fs.node(long_dir_node).is_dir);
    CHECK(read_node(fs, node_at(fs, (long_dir_short + "/a.txt").c_str())) == bytes_of("a"));
    CHECK(read_node(fs, node_at(fs, (long_dir_short + "/b.txt").c_str())) == bytes_of("b"));
    CHECK_EQ(m.volume.item_path(4u, path, sizeof path),
             static_cast<u32>(long_dir_short.size() + 6));
    CHECK(std::string(path) == long_dir_short + "/a.txt");

    CHECK(read_node(fs, node_at(fs, ("case/" + case_a_short).c_str())) == bytes_of("ca"));
    CHECK(read_node(fs, node_at(fs, ("case/" + case_b_short).c_str())) == bytes_of("cb"));
    CHECK(case_b_short != case_a_short);
    CHECK(case_b_short == std::string(28, 'M') + "~1");

    CHECK(collision_short[9] == collision_base.substr(0, 28) + "~9");
    CHECK(collision_short[10] == collision_base.substr(0, 27) + "~10");
    CHECK(collision_short[11] == collision_base.substr(0, 27) + "~11");
    for (u32 i = 0; i < 12u; ++i) {
        const std::string expected_data = "c" + std::to_string(i);
        const u32 node = node_at(fs, ("collisions/" + collision_short[i]).c_str());
        CHECK(read_node(fs, node) == bytes_of(expected_data));
        CHECK_EQ(m.volume.item_path(8u + i, path, sizeof path),
                 static_cast<u32>(11 + collision_short[i].size()));
        CHECK(std::string(path) == "collisions/" + collision_short[i]);
    }
}

// Many names that share their first 30 characters get distinct short names
// without a search from the start for each.
void shortening_many_with_one_prefix() {
    const std::string prefix(30, 'p');
    std::vector<u8> archive = info_header();
    constexpr u32 kNames = 1000;
    for (u32 i = 0; i < kNames; ++i) {
        append_stored(archive, lzx_entry(prefix + "-" + std::to_string(i), bytes_of("x")));
    }
    Mount m(archive, 21u, "many.lzx");
    CHECK(m.result.error == ArchiveError::None);
    CHECK_EQ(m.result.files, kNames);
    const RamFs& fs = m.volume.fs();
    for (u32 i = 0; i < kNames; i += 333) {
        const std::string full = prefix + "-" + std::to_string(i);
        u32 node = RamFs::kNone;
        CHECK_EQ(fs.find_path(shortened_text(full, i).c_str(), node), 0u);
    }
    CHECK_EQ(fs.used_nodes(), kNames + 1u);
}

// Names that differ in the case of Latin-1 letters within the first 19
// characters fold to one name in the file system, so they share one set of
// numbered forms; the build must not rescan them per name.
void shortening_many_latin1_case_variants() {
    static const char kUpper[] = {'\xC9', '\xC5', '\xD6', '\xDC'};
    constexpr u32 kNames = 1500;
    auto full_name = [&](u32 i) {
        std::string name;
        for (u32 k = 0; k < 8; ++k) {
            const char upper = kUpper[k % 4];
            name += ((i >> k) & 1u) != 0 ? upper : static_cast<char>(upper + 0x20);
        }
        name += std::string(11, 'q') + std::string(8, 'r') + "-" + std::to_string(i);
        return name;
    };
    std::vector<u8> archive = info_header();
    for (u32 i = 0; i < kNames; ++i) {
        append_stored(archive, lzx_entry(full_name(i), bytes_of(std::to_string(i))));
    }
    const auto started = std::chrono::steady_clock::now();
    Mount m(archive, 26u, "latin1_case.lzx");
    const auto elapsed = std::chrono::steady_clock::now() - started;
    CHECK(m.result.error == ArchiveError::None);
    CHECK_EQ(m.result.files, kNames);
    CHECK(elapsed < std::chrono::seconds(10));
    const RamFs& fs = m.volume.fs();
    std::vector<std::string> short_names;
    for (u32 i = 0; i < kNames; ++i) {
        char path[RamFs::kMaxName + 1]{};
        const u32 length = m.volume.item_path(i, path, sizeof path);
        const std::string short_name(path);
        CHECK_EQ(length, static_cast<u32>(short_name.size()));
        CHECK(!short_name.empty() && short_name.size() <= RamFs::kMaxName);
        u32 node = RamFs::kNone;
        CHECK_EQ(fs.find_path(short_name.c_str(), node), 0u);
        CHECK(read_node(fs, node) == bytes_of(std::to_string(i)));
        short_names.push_back(short_name);
    }
    std::sort(short_names.begin(), short_names.end());
    CHECK(std::adjacent_find(short_names.begin(), short_names.end()) == short_names.end());
}

// Names that share their first 27 characters but differ in the next three
// share almost all numbered forms; the build must not rescan them per name.
// Directories are scanned linearly, so the count stays moderate; with a hint
// per 30 character prefix this needed minutes.
void shortening_many_names_sharing_27_characters() {
    const std::string prefix(27, 'r');
    constexpr u32 kCombos = 500;
    constexpr u32 kVariants = 3;
    constexpr u32 kNames = kCombos * kVariants;
    auto full_name = [&](u32 combo, u32 variant) {
        char digits[4] = {
            static_cast<char>('0' + (combo / 100u) % 10u),
            static_cast<char>('0' + (combo / 10u) % 10u),
            static_cast<char>('0' + combo % 10u),
            '\0',
        };
        return prefix + digits + "-" + std::to_string(variant);
    };
    std::vector<u8> archive = info_header();
    for (u32 i = 0; i < kNames; ++i) {
        append_stored(
            archive,
            lzx_entry(full_name(i / kVariants, i % kVariants), bytes_of(std::to_string(i))));
    }
    const auto started = std::chrono::steady_clock::now();
    Mount m(archive, 25u, "shared_27.lzx");
    const auto elapsed = std::chrono::steady_clock::now() - started;
    CHECK(m.result.error == ArchiveError::None);
    CHECK_EQ(m.result.files, kNames);
    CHECK(elapsed < std::chrono::seconds(10));
    const RamFs& fs = m.volume.fs();
    std::vector<std::string> short_names;
    for (u32 i = 0; i < kNames; ++i) {
        char path[RamFs::kMaxName + 1]{};
        const u32 length = m.volume.item_path(i, path, sizeof path);
        const std::string short_name(path);
        CHECK_EQ(length, static_cast<u32>(short_name.size()));
        CHECK(!short_name.empty() && short_name.size() <= RamFs::kMaxName);
        u32 node = RamFs::kNone;
        CHECK_EQ(fs.find_path(short_name.c_str(), node), 0u);
        CHECK(read_node(fs, node) == bytes_of(std::to_string(i)));
        if (i % kVariants == 0) {
            CHECK(short_name == full_name(i / kVariants, 0).substr(0, RamFs::kMaxName));
        }
        short_names.push_back(short_name);
    }
    std::sort(short_names.begin(), short_names.end());
    CHECK(std::adjacent_find(short_names.begin(), short_names.end()) == short_names.end());
}

void overlong_path_skipped() {
    const std::string too_long(252, 'a');
    std::vector<u8> archive = info_header();
    append_stored(archive, lzx_entry(too_long, bytes_of("no")));
    append_stored(archive, lzx_entry("ok.txt", bytes_of("ok")));
    Mount m(archive, 16u, "long.lzx");
    CHECK(m.result.error == ArchiveError::None);
    CHECK_EQ(m.result.files, 1u);
    CHECK_EQ(m.result.directories, 0u);
    CHECK_EQ(m.logs.lines.size(), 1u);
    if (!m.logs.lines.empty()) {
        CHECK(m.logs.lines[0] == "archive: LH0: path too long: " + too_long);
    }
    u32 missing = RamFs::kNone;
    CHECK(m.volume.fs().find_path(too_long.c_str(), missing) != 0);
    CHECK(read_node(m.volume.fs(), node_at(m.volume.fs(), "ok.txt")) == bytes_of("ok"));
    char path[32]{};
    CHECK_EQ(m.volume.item_path(0u, path, sizeof path), 0u);
    CHECK_EQ(m.volume.item_path(1u, path, sizeof path), 6u);
    CHECK(std::string(path) == "ok.txt");
}

void stats_after_write_and_delete() {
    const std::vector<u8> big(100, 0x41);
    const std::vector<u8> small(50, 0x42);
    std::vector<u8> archive = info_header();
    append_stored(archive, lzx_entry("one.bin", big));
    append_stored(archive, lzx_entry("two.bin", small));
    Mount m(archive, 17u, "stats.lzx");
    CHECK(m.result.error == ArchiveError::None);
    RamFs& fs = m.volume.fs();
    const u32 one = node_at(fs, "one.bin");
    const u32 two = node_at(fs, "two.bin");
    CHECK_EQ(fs.backed_bytes(), 150ull);
    CHECK_EQ(fs.bytes_used(), 0ull);
    const std::vector<u8> patch = {'x', 'y', 'z', 'w'};
    CHECK_EQ(fs.write(one, 0, patch.data(), static_cast<u32>(patch.size())), 0u);
    CHECK_EQ(fs.node(one).source, RamFs::kNone);
    CHECK_EQ(fs.backed_bytes(), 50ull);
    CHECK(fs.bytes_used() >= 100ull);
    const std::vector<u8> modified = read_node(fs, one);
    CHECK_EQ(modified.size(), 100u);
    CHECK(std::equal(patch.begin(), patch.end(), modified.begin()));
    for (usize i = 4; i < modified.size(); ++i) {
        CHECK_EQ(modified[i], 0x41u);
    }
    CHECK_EQ(fs.remove(two), 0u);
    CHECK_EQ(fs.backed_bytes(), 0ull);
}

void source_behaviour() {
    {
        LhaEntry entry;
        entry.name = "docs/note.txt";
        entry.data = bytes_of("hello");
        std::vector<u8> archive;
        append_lha_stored(archive, entry);
        Mount m(archive, 18u, "gone.lzh");
        CHECK(m.result.error == ArchiveError::None);
        RamFs& fs = m.volume.fs();
        const u32 node = node_at(fs, "docs/note.txt");
        std::vector<u8> buf(5);
        u32 got = 0;
        CHECK_EQ(fs.read(node, 0, buf.data(), 5, got), 0u);
        CHECK_EQ(got, 5u);
        m.source->set_present(false);
        got = 9;
        CHECK_EQ(fs.read(node, 0, buf.data(), 5, got), ERROR_NO_DISK);
        CHECK_EQ(got, 0u);
        CHECK(m.volume.reader().gone());
        ArchiveEvent kind = ArchiveEvent::Gone;
        char path[64]{};
        CHECK(m.volume.take_event(kind, path, sizeof path));
        CHECK(kind == ArchiveEvent::Gone);
        CHECK(std::string(path) == "docs/note.txt");
        CHECK(!m.volume.take_event(kind, path, sizeof path));
        m.source->set_present(true);
        got = 0;
        CHECK_EQ(fs.read(node, 0, buf.data(), 5, got), 0u);
        CHECK_EQ(got, 5u);
        CHECK(buf == bytes_of("hello"));
    }
    {
        LhaEntry entry;
        entry.name = "docs/note.txt";
        entry.data = bytes_of("hello world");
        std::vector<u8> archive;
        append_lha_stored(archive, entry);
        const u32 data_offset = 24u + static_cast<u32>(entry.name.size());
        archive[data_offset + 2u] ^= 0x01;
        Mount m(archive, 19u, "crc.lzh");
        CHECK(m.result.error == ArchiveError::None);
        RamFs& fs = m.volume.fs();
        const u32 node = node_at(fs, "docs/note.txt");
        std::vector<u8> buf(11);
        u32 got = 7;
        CHECK_EQ(fs.read(node, 0, buf.data(), 11, got), ERROR_NOT_A_DOS_DISK);
        CHECK_EQ(got, 0u);
        ArchiveEvent kind = ArchiveEvent::Gone;
        char path[64]{};
        CHECK(m.volume.has_event());
        char method[8]{};
        CHECK(m.volume.take_event(kind, path, sizeof path, method, sizeof method));
        CHECK(kind == ArchiveEvent::CrcError);
        CHECK(std::string(path) == "docs/note.txt");
        CHECK(std::string(method) == "-lh0-");
        CHECK(!m.volume.has_event());
        CHECK(!m.volume.take_event(kind, path, sizeof path));
    }
}

void build_errors() {
    {
        std::vector<u8> garbage(64);
        for (u32 i = 0; i < 64u; ++i) {
            garbage[i] = static_cast<u8>(i * 37u + 11u);
        }
        Mount m(garbage, 20u, "garbage.bin");
        CHECK(m.result.error == ArchiveError::NotArchive);
        CHECK(m.result.format == ArchiveFormat::None);
        CHECK_EQ(m.result.files, 0u);
        CHECK_EQ(m.result.directories, 0u);
        CHECK(!m.result.damaged);
        CHECK(m.logs.lines.empty());
    }
    {
        std::vector<u8> archive = info_header();
        append_stored(archive, lzx_entry("first.txt", bytes_of("one")));
        archive[10u + 26u] ^= 0x01;
        Mount m(archive, 21u, "broken.lzx");
        CHECK(m.result.error == ArchiveError::Damaged);
        CHECK(m.result.format == ArchiveFormat::Lzx);
        CHECK_EQ(m.result.files, 0u);
        CHECK_EQ(m.result.directories, 0u);
        CHECK(!m.result.damaged);
    }
    {
        std::vector<u8> archive = info_header();
        const Entry first = lzx_entry("first.txt", bytes_of("one"));
        const Entry second = lzx_entry("second.txt", bytes_of("two"));
        append_stored(archive, first);
        const usize second_offset = archive.size();
        append_stored(archive, second);
        archive[second_offset + 26u] ^= 0x01;
        Mount m(archive, 22u, "partial.lzx");
        CHECK(m.result.error == ArchiveError::None);
        CHECK(m.result.format == ArchiveFormat::Lzx);
        CHECK(m.result.damaged);
        CHECK_EQ(m.result.damaged_after, 1u);
        CHECK_EQ(m.result.files, 1u);
        CHECK_EQ(m.result.directories, 0u);
        RamFs& fs = m.volume.fs();
        CHECK(read_node(fs, node_at(fs, "first.txt")) == bytes_of("one"));
        u32 missing = RamFs::kNone;
        CHECK(fs.find_path("second.txt", missing) != 0);
        char path[32]{};
        CHECK_EQ(m.volume.item_path(0u, path, sizeof path), 9u);
        CHECK(std::string(path) == "first.txt");
    }
    {
        std::vector<u8> archive;
        LhaEntry first;
        first.name = "a.txt";
        first.data = bytes_of("A");
        append_lha_stored(archive, first);
        const usize second_offset = archive.size();
        LhaEntry second;
        second.name = "b.txt";
        second.data = bytes_of("B");
        append_lha_stored(archive, second);
        archive[second_offset + 1u] ^= 0x01;
        Mount m(archive, 23u, "partial.lzh");
        CHECK(m.result.error == ArchiveError::None);
        CHECK(m.result.format == ArchiveFormat::Lha);
        CHECK(m.result.damaged);
        CHECK_EQ(m.result.damaged_after, 1u);
        CHECK_EQ(m.result.files, 1u);
        CHECK_EQ(m.result.directories, 0u);
        RamFs& fs = m.volume.fs();
        CHECK(read_node(fs, node_at(fs, "a.txt")) == bytes_of("A"));
        u32 missing = RamFs::kNone;
        CHECK(fs.find_path("b.txt", missing) != 0);
    }
}

void copy_up_compressed() {
    const std::vector<u8> data_a = pattern_bytes(5000, 0x11);
    const std::vector<u8> data_b = pattern_bytes(3000, 0x51);
    std::vector<u8> archive = info_header();
    const std::vector<Entry> entries = {lzx_entry("packed/a.bin", data_a),
                                        lzx_entry("packed/b.bin", data_b)};
    append_merged_group(archive, entries, compress(group_data(entries)));

    HeapBlocks blocks;
    {
        ArchiveCache cache(blocks.source());
        {
            FakeStore fake;
            ArchiveVolume volume(cache, 31u, new SpanSource(archive.data(), archive.size()));
            const ArchiveBuildResult res =
                volume.build(wire(fake), "packed.lzx", "LH0", DosStamp{1u, 2u, 3u}, nullptr,
                             nullptr);
            CHECK(res.error == ArchiveError::None);
            CHECK_EQ(res.files, 2u);
            CHECK_EQ(res.directories, 1u);
            RamFs& fs = volume.fs();
            const u32 node_a = node_at(fs, "packed/a.bin");
            const u32 node_b = node_at(fs, "packed/b.bin");
            CHECK(read_node(fs, node_a) == data_a);
            CHECK(read_node(fs, node_b) == data_b);
            CHECK(cache.count() > 0u);
            CHECK_EQ(cache.pinned_count(), 0u);
            const std::vector<u8> patch = {'P', 'A', 'T', 'C', 'H'};
            CHECK_EQ(fs.write(node_a, 0, patch.data(), static_cast<u32>(patch.size())), 0u);
            CHECK_EQ(fs.node(node_a).source, RamFs::kNone);
            CHECK_EQ(fs.backed_bytes(), static_cast<u64>(data_b.size()));
            CHECK(fs.bytes_used() >= data_a.size());
            std::vector<u8> expected_a = data_a;
            std::copy(patch.begin(), patch.end(), expected_a.begin());
            CHECK(read_node(fs, node_a) == expected_a);
            CHECK(read_node(fs, node_b) == data_b);
        }
        CHECK_EQ(blocks.out, 0u);
    }
    CHECK_EQ(blocks.out, 0u);
}

void lha_compressed_fixture() {
    const std::vector<u8> data = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    HeapBlocks blocks;
    {
        ArchiveCache cache(blocks.source());
        {
            FakeStore fake;
            ArchiveVolume volume(cache, 32u, new SpanSource(data.data(), data.size()));
            const ArchiveBuildResult res =
                volume.build(wire(fake), "lh5.lzh", "LH0", DosStamp{0u, 0u, 0u}, nullptr, nullptr);
            CHECK(res.error == ArchiveError::None);
            RamFs& fs = volume.fs();
            const u32 node = node_at(fs, "gpl-2");
            const std::vector<u8> original = read_node(fs, node);
            CHECK_EQ(original.size(), 18092u);
            CHECK(cache.count() > 0u);
            const u8 patch = 0x58;
            CHECK_EQ(fs.write(node, 0, &patch, 1u), 0u);
            CHECK_EQ(fs.node(node).source, RamFs::kNone);
            CHECK_EQ(fs.backed_bytes(), 0ull);
            CHECK(fs.bytes_used() >= 18092ull);
            const std::vector<u8> updated = read_node(fs, node);
            CHECK_EQ(updated.size(), 18092u);
            CHECK_EQ(updated[0], 0x58u);
            CHECK(std::equal(original.begin() + 1, original.end(), updated.begin() + 1));
        }
        CHECK_EQ(blocks.out, 0u);
    }
    CHECK_EQ(blocks.out, 0u);
}

void two_volumes_share_cache() {
    const std::vector<u8> lh5 = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    const std::vector<u8> second_data = pattern_bytes(4000, 0x21);
    std::vector<u8> second_archive = info_header();
    append_stream(second_archive, lzx_entry("second.bin", second_data), compress(second_data));
    HeapBlocks blocks;
    FakeStore fake_second;
    FakeStore fake_first;
    {
        ArchiveCache cache(blocks.source());
        ArchiveVolume second(cache, 8u,
                             new SpanSource(second_archive.data(), second_archive.size()));
        CHECK_EQ(second.cache_volume(), 8u);
        const ArchiveBuildResult res2 = second.build(wire(fake_second), "second.lzx", "LH0",
                                                     DosStamp{0u, 0u, 0u}, nullptr, nullptr);
        CHECK(res2.error == ArchiveError::None);
        const u32 node2 = node_at(second.fs(), "second.bin");
        CHECK(read_node(second.fs(), node2) == second_data);
        CHECK(cache.count() > 0u);
        {
            ArchiveVolume first(cache, 7u, new SpanSource(lh5.data(), lh5.size()));
            CHECK_EQ(first.cache_volume(), 7u);
            const ArchiveBuildResult res1 = first.build(wire(fake_first), "lh5.lzh", "LH0",
                                                        DosStamp{0u, 0u, 0u}, nullptr, nullptr);
            CHECK(res1.error == ArchiveError::None);
            const u32 node1 = node_at(first.fs(), "gpl-2");
            std::vector<u8> bytes(18092);
            u32 got = 0;
            CHECK_EQ(first.fs().read(node1, 0, bytes.data(), 18092, got), 0u);
            CHECK_EQ(got, 18092u);
            CHECK(cache.count() > 0u);
        }
        CHECK(cache.count() > 0u);
        CHECK(read_node(second.fs(), node2) == second_data);
        CHECK(cache.count() > 0u);
    }
    CHECK_EQ(blocks.out, 0u);
}

}

int main() {
    names_and_paths();
    lzx_tree_shape();
    lha_fixture_mounts();
    lha_writer_volume();
    directory_item_updates_implicit();
    duplicate_and_clashes();
    shortening();
    shortening_many_with_one_prefix();
    shortening_many_names_sharing_27_characters();
    shortening_many_latin1_case_variants();
    overlong_path_skipped();
    stats_after_write_and_delete();
    source_behaviour();
    build_errors();
    copy_up_compressed();
    lha_compressed_fixture();
    two_volumes_share_cache();
    return check::finish("test_archive_volume");
}
