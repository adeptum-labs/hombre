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
#include "failing_memory.hpp"
#include "ram_fs.hpp"

#include <cstddef>
#include <cstring>
#include <string>
#include <type_traits>
#include <vector>

using namespace hombre;

namespace {

constinit RamFs constinit_probe;

constexpr u32 kClockDays = 100;
constexpr u32 kClockMinute = 200;
constexpr u32 kClockTick = 300;

struct FakeStore {
    std::vector<u8> mem = std::vector<u8>(1u << 20);
    u32 bump = 16;
    u32 allocs = 0;
    u32 frees = 0;
    u32 live = 0;
    bool fail_alloc = false;
    u32 slot_bytes = 0;
    u32 grows = 0;
    bool fail_grow = false;
    u32 days = kClockDays;
    u32 minute = kClockMinute;
    u32 tick = kClockTick;
    // Writes this many bytes to the file from inside the next alloc.
    RamFs* fs = nullptr;
    u32 nested_node = 0;
    u32 nested_bytes = 0;
};

u32 fake_alloc(void* ctx, u32 bytes) {
    FakeStore& store = *static_cast<FakeStore*>(ctx);
    if (store.nested_bytes != 0) {
        const std::vector<u8> bytes(store.nested_bytes, 'b');
        store.nested_bytes = 0;
        CHECK_EQ(store.fs->write(store.nested_node, 0, bytes.data(),
                                 static_cast<u32>(bytes.size())), 0u);
    }
    if (store.fail_alloc) {
        return 0;
    }
    if (store.slot_bytes != 0 && bytes > store.slot_bytes) {
        return 0;
    }
    const u32 taken = store.slot_bytes != 0 ? store.slot_bytes : bytes;
    if (static_cast<std::size_t>(store.bump) + taken > store.mem.size()) {
        return 0;
    }
    const u32 addr = store.bump;
    store.bump += taken;
    ++store.allocs;
    store.live += taken;
    return addr;
}

void fake_free(void* ctx, u32, u32 bytes) {
    FakeStore& store = *static_cast<FakeStore*>(ctx);
    if (store.slot_bytes != 0) {
        bytes = store.slot_bytes;
    }
    CHECK(store.live >= bytes);
    store.live -= bytes;
    ++store.frees;
}

void fake_read(void* ctx, u32 data, u32 pos, u8* dst, u32 n) {
    const FakeStore& store = *static_cast<FakeStore*>(ctx);
    CHECK(static_cast<std::size_t>(data) + pos + n <= store.mem.size());
    std::memcpy(dst, store.mem.data() + data + pos, n);
}

void fake_write(void* ctx, u32 data, u32 pos, const u8* src, u32 n) {
    FakeStore& store = *static_cast<FakeStore*>(ctx);
    CHECK(static_cast<std::size_t>(data) + pos + n <= store.mem.size());
    std::memcpy(store.mem.data() + data + pos, src, n);
}

void fake_now(void* ctx, u32& days, u32& minute, u32& tick) {
    const FakeStore& store = *static_cast<FakeStore*>(ctx);
    days = store.days;
    minute = store.minute;
    tick = store.tick;
}

bool fake_grow(void* ctx, u32, u32 bytes) {
    FakeStore& store = *static_cast<FakeStore*>(ctx);
    if (store.fail_grow || bytes > store.slot_bytes) {
        return false;
    }
    ++store.grows;
    return true;
}

static_assert(std::is_same_v<decltype(RamFs{}.bytes_used()), u64>);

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

struct Fixture {
    FakeStore fake;
    RamFs fs;

    Fixture() { fs.init(wire(fake)); }
};

u32 make_file(RamFs& fs, u32 dir, const char* name) {
    u32 node = RamFs::kNone;
    CHECK_EQ(fs.create_file(dir, name, node), 0u);
    return node;
}

u32 make_dir(RamFs& fs, u32 dir, const char* name) {
    u32 node = RamFs::kNone;
    CHECK_EQ(fs.create_dir(dir, name, node), 0u);
    return node;
}

u32 find_node(const RamFs& fs, u32 dir, const char* name) {
    u32 node = RamFs::kNone;
    CHECK_EQ(fs.find(dir, name, node), 0u);
    return node;
}

u32 path_node(const RamFs& fs, const char* path) {
    u32 node = RamFs::kNone;
    CHECK_EQ(fs.find_path(path, node), 0u);
    return node;
}

void write_bytes(RamFs& fs, u32 node, u32 pos, const std::vector<u8>& bytes) {
    CHECK_EQ(fs.write(node, pos, bytes.data(), static_cast<u32>(bytes.size())), 0u);
}

void write_text(RamFs& fs, u32 node, u32 pos, const char* text) {
    CHECK_EQ(fs.write(node, pos, reinterpret_cast<const u8*>(text),
                      static_cast<u32>(std::strlen(text))), 0u);
}

std::vector<u8> read_all(const RamFs& fs, u32 node) {
    std::vector<u8> out(fs.node(node).size);
    u32 got = 0;
    CHECK_EQ(fs.read(node, 0, out.data(), static_cast<u32>(out.size()), got), 0u);
    CHECK_EQ(got, static_cast<u32>(out.size()));
    return out;
}

void expect_bytes(const std::vector<u8>& actual, const std::vector<u8>& expected) {
    CHECK_EQ(actual.size(), expected.size());
    CHECK(actual == expected);
}

void root_is_ram_disk() {
    Fixture f;
    CHECK(f.fs.valid(0));
    CHECK(f.fs.node(0).used);
    CHECK(f.fs.node(0).is_dir);
    CHECK_EQ(f.fs.node(0).parent, RamFs::kNone);
    CHECK_EQ(f.fs.parent(0), RamFs::kNone);
    CHECK(std::strcmp(f.fs.node(0).name, "Ram Disk") == 0);
    CHECK_EQ(f.fs.used_nodes(), 1u);
    CHECK_EQ(f.fs.bytes_used(), 0u);
}

void find_path_nested_case_insensitive() {
    Fixture f;
    const u32 a = make_dir(f.fs, 0, "A");
    const u32 b = make_dir(f.fs, a, "b");
    const u32 c = make_file(f.fs, b, "C");
    const u32 d = make_file(f.fs, a, "D");

    CHECK_EQ(find_node(f.fs, 0, "a"), a);
    CHECK_EQ(find_node(f.fs, 0, "A"), a);
    CHECK_EQ(path_node(f.fs, "A/b/C"), c);
    CHECK_EQ(path_node(f.fs, "a/B/c"), c);
    CHECK_EQ(path_node(f.fs, "A/D"), d);

    u32 out = RamFs::kNone;
    CHECK_EQ(f.fs.find_path("A/D/X", out), ERROR_DIR_NOT_FOUND);
    CHECK_EQ(f.fs.find_path("A/nope", out), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(f.fs.find_path("", out), 0u);
    CHECK_EQ(out, 0u);
}

// Latin-1 letters fold as the pattern matcher folds them, and the multiply
// and divide signs, which are not letters, do not.
void find_path_folds_latin1() {
    Fixture f;
    const u32 dir = make_dir(f.fs, 0, "fran\xE7" "ais");
    const u32 file = make_file(f.fs, dir, "\xC4rende");
    const u32 sign = make_file(f.fs, dir, "a\xD7" "b");

    CHECK_EQ(path_node(f.fs, "fran\xE7" "ais"), dir);
    CHECK_EQ(path_node(f.fs, "FRAN\xC7" "AIS"), dir);
    CHECK_EQ(path_node(f.fs, "FRAN\xC7" "AIS/\xE4RENDE"), file);
    CHECK_EQ(path_node(f.fs, "fran\xE7" "ais/a\xD7" "B"), sign);

    u32 out = RamFs::kNone;
    CHECK_EQ(f.fs.find_path("fran\xE7" "ais/a\xF7" "b", out), ERROR_OBJECT_NOT_FOUND);
}

void invalid_names_rejected() {
    Fixture f;
    u32 out = RamFs::kNone;
    const std::string long31(31, 'n');
    CHECK_EQ(f.fs.create_file(0, "", out), ERROR_INVALID_COMPONENT_NAME);
    CHECK_EQ(f.fs.create_dir(0, "", out), ERROR_INVALID_COMPONENT_NAME);
    CHECK_EQ(f.fs.create_file(0, long31.c_str(), out), ERROR_INVALID_COMPONENT_NAME);
    CHECK_EQ(f.fs.create_file(0, "a:b", out), ERROR_INVALID_COMPONENT_NAME);
    CHECK_EQ(f.fs.create_file(0, "a/b", out), ERROR_INVALID_COMPONENT_NAME);
    CHECK_EQ(f.fs.find(0, long31.c_str(), out), ERROR_INVALID_COMPONENT_NAME);

    const std::string name30(30, 'n');
    const u32 file = make_file(f.fs, 0, name30.c_str());
    CHECK_EQ(find_node(f.fs, 0, name30.c_str()), file);
}

void write_in_pieces_reads_back() {
    Fixture f;
    const u32 file = make_file(f.fs, 0, "data");
    std::vector<u8> expected;
    for (u32 piece = 0; piece < 100; ++piece) {
        std::vector<u8> chunk(100);
        for (u32 i = 0; i < 100; ++i) {
            chunk[i] = static_cast<u8>(piece * 100u + i);
        }
        write_bytes(f.fs, file, piece * 100u, chunk);
        expected.insert(expected.end(), chunk.begin(), chunk.end());
    }
    CHECK_EQ(f.fs.node(file).size, 10000u);
    CHECK(f.fs.bytes_used() >= 10000u);
    expect_bytes(read_all(f.fs, file), expected);
}

void write_past_end_zero_fills() {
    Fixture f;
    const u32 file = make_file(f.fs, 0, "gap");
    write_text(f.fs, file, 0, "AB");
    write_text(f.fs, file, 6, "CD");
    CHECK_EQ(f.fs.node(file).size, 8u);
    const std::vector<u8> expected = {'A', 'B', 0, 0, 0, 0, 'C', 'D'};
    expect_bytes(read_all(f.fs, file), expected);
}

void set_size_shrink_then_grow() {
    Fixture f;
    const u32 file = make_file(f.fs, 0, "resize");
    write_bytes(f.fs, file, 0, std::vector<u8>(8, 0x5A));
    CHECK_EQ(f.fs.set_size(file, 4), 0u);
    CHECK_EQ(f.fs.node(file).size, 4u);
    CHECK_EQ(f.fs.set_size(file, 8), 0u);
    CHECK_EQ(f.fs.node(file).size, 8u);
    const std::vector<u8> expected = {0x5A, 0x5A, 0x5A, 0x5A, 0, 0, 0, 0};
    expect_bytes(read_all(f.fs, file), expected);
}

void create_file_truncates() {
    Fixture f;
    const u32 file = make_file(f.fs, 0, "t");
    write_bytes(f.fs, file, 0, std::vector<u8>(300, 1));
    CHECK(f.fs.node(file).capacity > 0);
    const u32 frees_before = f.fake.frees;
    u32 again = RamFs::kNone;
    CHECK_EQ(f.fs.create_file(0, "t", again), 0u);
    CHECK_EQ(again, file);
    CHECK_EQ(f.fs.node(file).size, 0u);
    CHECK_EQ(f.fs.node(file).capacity, 0u);
    CHECK_EQ(f.fs.node(file).data, 0u);
    CHECK(f.fake.frees > frees_before);
    CHECK_EQ(f.fs.bytes_used(), 0u);
}

void create_file_over_dir() {
    Fixture f;
    const u32 dir = make_dir(f.fs, 0, "dir");
    u32 out = RamFs::kNone;
    CHECK_EQ(f.fs.create_file(0, "dir", out), ERROR_OBJECT_EXISTS);
    CHECK(f.fs.node(dir).is_dir);
}

void create_dir_duplicate() {
    Fixture f;
    const u32 dir = make_dir(f.fs, 0, "same");
    u32 out = RamFs::kNone;
    CHECK_EQ(f.fs.create_dir(0, "same", out), ERROR_OBJECT_EXISTS);
    CHECK_EQ(f.fs.create_dir(0, "SAME", out), ERROR_OBJECT_EXISTS);
    CHECK_EQ(find_node(f.fs, 0, "same"), dir);
}

void create_file_in_use() {
    Fixture f;
    const u32 file = make_file(f.fs, 0, "busy");
    write_text(f.fs, file, 0, "payload");
    f.fs.retain(file);
    u32 out = RamFs::kNone;
    CHECK_EQ(f.fs.create_file(0, "busy", out), ERROR_OBJECT_IN_USE);
    CHECK_EQ(f.fs.node(file).size, 7u);
    f.fs.release(file);
    CHECK_EQ(f.fs.create_file(0, "busy", out), 0u);
    CHECK_EQ(f.fs.node(file).size, 0u);
}

void remove_rules() {
    Fixture f;
    const u32 dir = make_dir(f.fs, 0, "d");
    const u32 child = make_file(f.fs, dir, "f");
    CHECK_EQ(f.fs.remove(dir), ERROR_DIRECTORY_NOT_EMPTY);
    CHECK_EQ(f.fs.remove(child), 0u);
    CHECK_EQ(f.fs.remove(dir), 0u);

    const u32 open = make_file(f.fs, 0, "open");
    f.fs.retain(open);
    CHECK_EQ(f.fs.remove(open), ERROR_OBJECT_IN_USE);
    f.fs.release(open);
    CHECK_EQ(f.fs.remove(open), 0u);

    const u32 prot = make_file(f.fs, 0, "prot");
    CHECK_EQ(f.fs.set_protection(prot, 1), 0u);
    CHECK_EQ(f.fs.remove(prot), ERROR_DELETE_PROTECTED);
    CHECK_EQ(f.fs.set_protection(prot, 0), 0u);
    CHECK_EQ(f.fs.remove(prot), 0u);

    CHECK_EQ(f.fs.remove(0), ERROR_OBJECT_IN_USE);
    CHECK_EQ(f.fs.remove(RamFs::kNone), ERROR_OBJECT_NOT_FOUND);
}

void removing_files_releases_bytes() {
    Fixture f;
    const u32 a = make_file(f.fs, 0, "a");
    const u32 b = make_file(f.fs, 0, "b");
    write_bytes(f.fs, a, 0, std::vector<u8>(700, 7));
    write_bytes(f.fs, b, 0, std::vector<u8>(2000, 9));
    CHECK(f.fs.bytes_used() > 0);
    CHECK(f.fake.live > 0);
    CHECK_EQ(f.fs.remove(a), 0u);
    CHECK_EQ(f.fs.remove(b), 0u);
    CHECK_EQ(f.fs.bytes_used(), 0u);
    CHECK_EQ(f.fake.live, 0u);
    CHECK_EQ(f.fake.allocs, f.fake.frees);
}

void rename_rules() {
    Fixture f;
    const u32 dir1 = make_dir(f.fs, 0, "one");
    const u32 dir2 = make_dir(f.fs, 0, "two");
    const u32 file = make_file(f.fs, dir1, "old");
    const u32 moved = make_file(f.fs, dir1, "moved");
    const u32 clash = make_file(f.fs, dir2, "taken");

    CHECK_EQ(f.fs.rename(file, dir1, "new"), 0u);
    CHECK_EQ(f.fs.node(file).parent, dir1);
    CHECK(std::strcmp(f.fs.node(file).name, "new") == 0);
    u32 out = RamFs::kNone;
    CHECK_EQ(f.fs.find(dir1, "old", out), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(find_node(f.fs, dir1, "new"), file);

    CHECK_EQ(f.fs.rename(moved, dir2, "moved"), 0u);
    CHECK_EQ(f.fs.node(moved).parent, dir2);
    CHECK_EQ(find_node(f.fs, dir2, "moved"), moved);

    CHECK_EQ(f.fs.rename(moved, dir2, "TAKEN"), ERROR_OBJECT_EXISTS);
    CHECK_EQ(f.fs.rename(clash, dir2, "taken"), 0u);

    const u32 child = make_dir(f.fs, dir1, "child");
    CHECK_EQ(f.fs.rename(dir1, child, "x"), ERROR_OBJECT_IN_USE);
}

void rename_case_only_keeps_node() {
    Fixture f;
    const u32 file = make_file(f.fs, 0, "Mixed");
    CHECK_EQ(f.fs.rename(file, 0, "mIXED"), 0u);
    CHECK_EQ(find_node(f.fs, 0, "mixed"), file);
    CHECK(std::strcmp(f.fs.node(file).name, "mIXED") == 0);
    CHECK_EQ(f.fs.used_nodes(), 2u);
}

void alloc_failure_keeps_file() {
    Fixture f;
    const u32 file = make_file(f.fs, 0, "keep");
    write_text(f.fs, file, 0, "abc");
    f.fake.fail_alloc = true;
    const std::vector<u8> more(10, 0xAA);
    CHECK_EQ(f.fs.write(file, 1000, more.data(), static_cast<u32>(more.size())),
             ERROR_DISK_FULL);
    CHECK_EQ(f.fs.node(file).size, 3u);
    const std::vector<u8> kept = read_all(f.fs, file);
    expect_bytes(kept, {'a', 'b', 'c'});
    const u32 empty = make_file(f.fs, 0, "empty");
    CHECK_EQ(f.fs.write(empty, 0, more.data(), static_cast<u32>(more.size())),
             ERROR_DISK_FULL);
    CHECK_EQ(f.fs.node(empty).size, 0u);
    CHECK_EQ(f.fs.node(empty).data, 0u);
}

// An alloc may run code that writes to the very file that is growing.
void a_write_made_during_an_alloc_keeps_its_data() {
    Fixture f;
    const u32 file = make_file(f.fs, 0, "log");
    f.fake.fs = &f.fs;
    f.fake.nested_node = file;
    f.fake.nested_bytes = 300;
    write_text(f.fs, file, 0, "aaaaaaaaaa");
    std::vector<u8> expected(300, 'b');
    std::fill(expected.begin(), expected.begin() + 10, u8{'a'});
    expect_bytes(read_all(f.fs, file), expected);
    CHECK_EQ(f.fake.live, f.fs.node(file).capacity);
}

void thousands_of_nodes() {
    Fixture f;
    const u32 drawer = make_dir(f.fs, 0, "drawer");
    for (u32 i = 0; i < 300; ++i) {
        const std::string name = "d" + std::to_string(i);
        u32 out = RamFs::kNone;
        CHECK_EQ(f.fs.create_file(drawer, name.c_str(), out), 0u);
    }
    for (u32 i = 0; i < 5000; ++i) {
        const std::string name = "f" + std::to_string(i);
        u32 out = RamFs::kNone;
        CHECK_EQ(f.fs.create_file(0, name.c_str(), out), 0u);
    }
    CHECK_EQ(f.fs.used_nodes(), 5302u);
    u32 last = 0;
    u32 count = 0;
    for (u32 child = f.fs.next_child(0, RamFs::kNone); child != RamFs::kNone;
         child = f.fs.next_child(0, child)) {
        CHECK(child > last);
        last = child;
        ++count;
    }
    CHECK_EQ(count, 5001u);
}

void lowest_free_index_first() {
    Fixture f;
    const u32 a = make_file(f.fs, 0, "a");
    const u32 b = make_file(f.fs, 0, "b");
    const u32 c = make_file(f.fs, 0, "c");
    const u32 d = make_file(f.fs, 0, "d");
    CHECK_EQ(f.fs.remove(b), 0u);
    CHECK_EQ(f.fs.remove(d), 0u);
    const u32 again_b = make_file(f.fs, 0, "e");
    const u32 again_d = make_file(f.fs, 0, "g");
    CHECK_EQ(again_b, b);
    CHECK_EQ(again_d, d);
    const u32 expected[4] = {a, b, c, d};
    u32 node = f.fs.next_child(0, RamFs::kNone);
    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(node, expected[i]);
        node = f.fs.next_child(0, node);
    }
    CHECK_EQ(node, RamFs::kNone);
}

void a_stale_cursor_still_lists() {
    Fixture f;
    const u32 a = make_file(f.fs, 0, "a");
    const u32 b = make_file(f.fs, 0, "b");
    const u32 c = make_file(f.fs, 0, "c");
    const u32 child = f.fs.next_child(0, a);
    CHECK_EQ(child, b);
    CHECK_EQ(f.fs.remove(child), 0u);
    CHECK_EQ(f.fs.next_child(0, child), c);
}

void rename_keeps_index_order() {
    Fixture f;
    const u32 low = make_file(f.fs, 0, "low");
    const u32 drawer = make_dir(f.fs, 0, "drawer");
    const u32 high1 = make_file(f.fs, drawer, "one");
    const u32 high2 = make_file(f.fs, drawer, "two");
    CHECK_EQ(f.fs.rename(low, drawer, "moved"), 0u);
    const u32 expected[3] = {low, high1, high2};
    u32 node = f.fs.next_child(drawer, RamFs::kNone);
    for (u32 i = 0; i < 3; ++i) {
        CHECK_EQ(node, expected[i]);
        node = f.fs.next_child(drawer, node);
    }
    CHECK_EQ(node, RamFs::kNone);
}

void no_table_memory_fails_cleanly() {
    Fixture f;
    for (u32 i = 1; i < RamFs::kNodesPerPage; ++i) {
        const std::string name = "f" + std::to_string(i);
        u32 out = RamFs::kNone;
        CHECK_EQ(f.fs.create_file(0, name.c_str(), out), 0u);
    }
    CHECK_EQ(f.fs.table_pages(), 1u);
    CHECK_EQ(f.fs.used_nodes(), RamFs::kNodesPerPage);
    std::vector<u32> before;
    for (u32 child = f.fs.next_child(0, RamFs::kNone); child != RamFs::kNone;
         child = f.fs.next_child(0, child)) {
        before.push_back(child);
    }
    {
        FailingMemory none(0);
        u32 out = RamFs::kNone;
        CHECK_EQ(f.fs.create_file(0, "overflow", out), ERROR_DISK_FULL);
    }
    CHECK_EQ(f.fs.table_pages(), 1u);
    CHECK_EQ(f.fs.used_nodes(), RamFs::kNodesPerPage);
    std::vector<u32> after;
    for (u32 child = f.fs.next_child(0, RamFs::kNone); child != RamFs::kNone;
         child = f.fs.next_child(0, child)) {
        after.push_back(child);
    }
    CHECK(after == before);
}

struct FakeTable {
    RamFs::Node* pages[4]{};
    bool live[4]{};
    u32 live_count = 0;
    u32 takes = 0;
    u32 gives = 0;

    ~FakeTable() {
        for (RamFs::Node* page : pages) {
            delete[] page;
        }
    }

    static bool take(void* ctx, void*& at, u64& id) {
        FakeTable& t = *static_cast<FakeTable*>(ctx);
        for (u32 i = 0; i < 4; ++i) {
            if (!t.live[i]) {
                if (t.pages[i] == nullptr) {
                    t.pages[i] = new RamFs::Node[RamFs::kNodesPerPage]();
                }
                t.live[i] = true;
                at = t.pages[i];
                id = i + 1;
                ++t.live_count;
                ++t.takes;
                return true;
            }
        }
        return false;
    }

    static void give(void* ctx, u64 id) {
        FakeTable& t = *static_cast<FakeTable*>(ctx);
        CHECK(id >= 1u && id <= 4u);
        const u32 slot = static_cast<u32>(id - 1);
        CHECK(t.live[slot]);
        t.live[slot] = false;
        --t.live_count;
        ++t.gives;
    }
};

void store_pages_hold_the_table() {
    FakeTable table;
    RamFs::Store store{};
    store.ctx = &table;
    store.take_table = FakeTable::take;
    store.give_table = FakeTable::give;
    RamFs fs;
    CHECK(fs.init(store));
    CHECK_EQ(fs.table_pages(), 1u);
    CHECK_EQ(table.live_count, 1u);
    CHECK_EQ(table.takes, 1u);
    for (u32 i = 0; i < RamFs::kNodesPerPage; ++i) {
        const std::string name = "f" + std::to_string(i);
        u32 out = RamFs::kNone;
        CHECK_EQ(fs.create_file(0, name.c_str(), out), 0u);
    }
    CHECK_EQ(fs.table_pages(), 2u);
    CHECK_EQ(table.live_count, 2u);
    CHECK_EQ(table.takes, 2u);
    CHECK(fs.init(RamFs::Store{}));
    CHECK_EQ(table.live_count, 0u);
    CHECK_EQ(table.gives, 2u);
    CHECK_EQ(fs.table_pages(), 1u);
    CHECK_EQ(fs.used_nodes(), 1u);
}

void comment_limit() {
    Fixture f;
    const u32 file = make_file(f.fs, 0, "c");
    const std::string ok(79, 'x');
    CHECK_EQ(f.fs.set_comment(file, ok.c_str()), 0u);
    CHECK(std::strcmp(f.fs.node(file).comment, ok.c_str()) == 0);
    const std::string big(80, 'y');
    CHECK_EQ(f.fs.set_comment(file, big.c_str()), ERROR_COMMENT_TOO_BIG);
    CHECK(std::strcmp(f.fs.node(file).comment, ok.c_str()) == 0);
    CHECK_EQ(f.fs.set_comment(RamFs::kNone, ok.c_str()), ERROR_OBJECT_NOT_FOUND);
}

void protection_and_date_stored() {
    Fixture f;
    const u32 file = make_file(f.fs, 0, "attrs");
    CHECK_EQ(f.fs.set_protection(file, 0x15), 0u);
    CHECK_EQ(f.fs.node(file).protection, 0x15u);
    CHECK_EQ(f.fs.set_date(file, 11, 22, 33), 0u);
    CHECK_EQ(f.fs.node(file).date.days, 11u);
    CHECK_EQ(f.fs.node(file).date.minute, 22u);
    CHECK_EQ(f.fs.node(file).date.tick, 33u);
    CHECK_EQ(f.fs.set_protection(RamFs::kNone, 1), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(f.fs.set_date(RamFs::kNone, 1, 2, 3), ERROR_OBJECT_NOT_FOUND);
}

void new_nodes_stamped() {
    Fixture f;
    CHECK_EQ(f.fs.node(0).date.days, kClockDays);
    CHECK_EQ(f.fs.node(0).date.minute, kClockMinute);
    CHECK_EQ(f.fs.node(0).date.tick, kClockTick);
    f.fake.days = 400;
    f.fake.minute = 500;
    f.fake.tick = 600;
    const u32 file = make_file(f.fs, 0, "stamped");
    CHECK_EQ(f.fs.node(file).date.days, 400u);
    CHECK_EQ(f.fs.node(file).date.minute, 500u);
    CHECK_EQ(f.fs.node(file).date.tick, 600u);
    const u32 dir = make_dir(f.fs, 0, "dir");
    CHECK_EQ(f.fs.node(dir).date.days, 400u);
    CHECK_EQ(f.fs.node(dir).date.minute, 500u);
    CHECK_EQ(f.fs.node(dir).date.tick, 600u);
}

void next_child_in_index_order() {
    Fixture f;
    const u32 a = make_file(f.fs, 0, "a");
    const u32 b = make_dir(f.fs, 0, "b");
    const u32 c = make_file(f.fs, 0, "c");
    const u32 expected[3] = {a, b, c};
    u32 node = f.fs.next_child(0, RamFs::kNone);
    for (u32 i = 0; i < 3; ++i) {
        CHECK_EQ(node, expected[i]);
        node = f.fs.next_child(0, node);
    }
    CHECK_EQ(node, RamFs::kNone);
    CHECK_EQ(f.fs.next_child(a, RamFs::kNone), RamFs::kNone);
    CHECK_EQ(f.fs.next_child(b, RamFs::kNone), RamFs::kNone);
}

void read_dir_wrong_type() {
    Fixture f;
    const u32 dir = make_dir(f.fs, 0, "dir");
    u8 buf[8]{};
    u32 got = 123;
    CHECK_EQ(f.fs.read(dir, 0, buf, 8, got), ERROR_OBJECT_WRONG_TYPE);
    CHECK_EQ(got, 0u);
    CHECK_EQ(f.fs.read(RamFs::kNone, 0, buf, 8, got), ERROR_OBJECT_NOT_FOUND);
}

void init_twice_frees_data() {
    Fixture f;
    const u32 a = make_file(f.fs, 0, "a");
    const u32 b = make_file(f.fs, 0, "b");
    write_bytes(f.fs, a, 0, std::vector<u8>(500, 1));
    write_bytes(f.fs, b, 0, std::vector<u8>(900, 2));
    const u32 frees_before = f.fake.frees;
    CHECK(f.fake.live > 0);
    f.fs.init(wire(f.fake));
    CHECK(f.fake.frees > frees_before);
    CHECK_EQ(f.fake.live, 0u);
    CHECK_EQ(f.fs.used_nodes(), 1u);
    CHECK_EQ(f.fs.bytes_used(), 0u);
    CHECK(f.fs.node(0).is_dir);
    CHECK(std::strcmp(f.fs.node(0).name, "Ram Disk") == 0);
}

void a_store_that_grows_in_place_keeps_one_block() {
    FakeStore fake;
    fake.slot_bytes = 65536;
    RamFs::Store store = wire(fake);
    store.grow = fake_grow;
    RamFs fs;
    fs.init(store);
    const u32 file = make_file(fs, 0, "grow");
    const std::vector<u8> piece(100, 'g');
    for (u32 i = 0; i < 100; ++i) {
        CHECK_EQ(fs.write(file, i * 100, piece.data(), 100), 0u);
    }
    // One block of 4096 bytes, grown to 8192 and 12288 where it is.
    CHECK_EQ(fake.allocs, 1u);
    CHECK_EQ(fake.frees, 0u);
    CHECK_EQ(fake.grows, 2u);
    CHECK_EQ(fs.bytes_used(), 12288u);
    u8 back[100]{};
    u32 got = 0;
    CHECK_EQ(fs.read(file, 9900, back, 100, got), 0u);
    CHECK_EQ(got, 100u);
    CHECK_EQ(back[0], 'g');
    CHECK_EQ(back[99], 'g');
}

void a_grow_that_fails_keeps_the_file() {
    FakeStore fake;
    fake.slot_bytes = 65536;
    RamFs::Store store = wire(fake);
    store.grow = fake_grow;
    RamFs fs;
    fs.init(store);
    const u32 file = make_file(fs, 0, "keep");
    CHECK_EQ(fs.write(file, 0, reinterpret_cast<const u8*>("abcd"), 4), 0u);
    fake.fail_grow = true;
    const std::vector<u8> big(5000, 'x');
    CHECK_EQ(fs.write(file, 4, big.data(), 5000), ERROR_DISK_FULL);
    u8 back[4]{};
    u32 got = 0;
    CHECK_EQ(fs.read(file, 0, back, 4, got), 0u);
    CHECK_EQ(got, 4u);
    CHECK(std::memcmp(back, "abcd", 4) == 0);
    CHECK_EQ(fs.bytes_used(), 4096u);
}

}

// Files of bytes a backed node can name, and what the hook was asked.
struct FakeSources {
    std::vector<std::vector<u8>> files;
    u32 error = 0;
    u32 reads = 0;
    u32 bytes_read = 0;
    u32 furthest = 0;
    void* seen_ctx = nullptr;
};

u32 fake_read_source(void* ctx, u32 source, u32 pos, u8* dst, u32 n) {
    FakeSources& sources = *static_cast<FakeSources*>(ctx);
    sources.seen_ctx = ctx;
    ++sources.reads;
    if (sources.error != 0) {
        return sources.error;
    }
    CHECK(source < sources.files.size());
    const std::vector<u8>& file = sources.files[source];
    CHECK(static_cast<std::size_t>(pos) + n <= file.size());
    std::memcpy(dst, file.data() + pos, n);
    sources.bytes_read += n;
    if (pos + n > sources.furthest) {
        sources.furthest = pos + n;
    }
    return 0;
}

std::vector<u8> pattern(u32 n, u8 seed) {
    std::vector<u8> out(n);
    for (u32 i = 0; i < n; ++i) {
        out[i] = static_cast<u8>(seed + i * 7);
    }
    return out;
}

struct BackedFixture {
    FakeStore fake;
    FakeSources sources;
    RamFs fs;

    BackedFixture() {
        RamFs::Store wired = wire(fake);
        wired.source_ctx = &sources;
        wired.read_source = fake_read_source;
        fs.init(wired);
        sources.files.push_back(pattern(3000, 1));
        sources.files.push_back(pattern(10, 50));
    }

    u32 backed(const char* name, u32 source) {
        u32 node = RamFs::kNone;
        CHECK_EQ(fs.create_backed(0, name, static_cast<u32>(sources.files[source].size()), source,
                                  node), 0u);
        return node;
    }
};

void a_backed_node_reads_through_the_hook() {
    BackedFixture f;
    const u32 node = f.backed("a", 0);
    CHECK_EQ(f.fs.node(node).size, 3000u);
    CHECK_EQ(f.fs.node(node).source, 0u);
    CHECK_EQ(f.fs.node(node).data, 0u);
    CHECK_EQ(f.fs.node(node).capacity, 0u);
    CHECK_EQ(f.fs.bytes_used(), 0u);
    CHECK_EQ(f.fs.backed_bytes(), 3000u);
    u8 buf[100];
    u32 got = 0;
    CHECK_EQ(f.fs.read(node, 1234, buf, 100, got), 0u);
    CHECK_EQ(got, 100u);
    CHECK(std::memcmp(buf, f.sources.files[0].data() + 1234, 100) == 0);
    // The hook gets its own context, not the store's.
    CHECK(f.sources.seen_ctx == &f.sources);
    CHECK(f.sources.seen_ctx != static_cast<void*>(&f.fake));
    CHECK_EQ(f.fs.read(node, 2950, buf, 100, got), 0u);
    CHECK_EQ(got, 50u);
    CHECK_EQ(f.fs.read(node, 3000, buf, 100, got), 0u);
    CHECK_EQ(got, 0u);
    CHECK_EQ(f.fake.allocs, 0u);
    f.sources.error = ERROR_NO_DISK;
    CHECK_EQ(f.fs.read(node, 0, buf, 10, got), ERROR_NO_DISK);
    CHECK_EQ(got, 0u);
}

void a_node_without_a_hook_cannot_read() {
    Fixture f;
    u32 node = RamFs::kNone;
    CHECK_EQ(f.fs.create_backed(0, "a", 10, 0, node), 0u);
    u8 buf[10];
    u32 got = 7;
    CHECK_EQ(f.fs.read(node, 0, buf, 10, got), ERROR_NOT_A_DOS_DISK);
    CHECK_EQ(got, 0u);
    CHECK_EQ(f.fs.write(node, 0, buf, 10), ERROR_NOT_A_DOS_DISK);
    CHECK_EQ(f.fs.node(node).source, 0u);
}

void a_write_copies_the_file_up() {
    BackedFixture f;
    const u32 node = f.backed("a", 0);
    write_text(f.fs, node, 1000, "HELLO");
    CHECK_EQ(f.fs.node(node).source, RamFs::kNone);
    CHECK_EQ(f.fs.node(node).size, 3000u);
    CHECK_EQ(f.fs.backed_bytes(), 0u);
    CHECK(f.fs.bytes_used() >= 3000u);
    std::vector<u8> expected = f.sources.files[0];
    std::memcpy(expected.data() + 1000, "HELLO", 5);
    expect_bytes(read_all(f.fs, node), expected);
}

void a_write_past_the_end_extends_after_the_copy() {
    BackedFixture f;
    const u32 node = f.backed("b", 1);
    write_text(f.fs, node, 12, "xy");
    std::vector<u8> expected = f.sources.files[1];
    expected.resize(12, 0);
    expected.push_back('x');
    expected.push_back('y');
    expect_bytes(read_all(f.fs, node), expected);
    CHECK_EQ(f.fs.backed_bytes(), 0u);
}

void growing_copies_up_and_zero_fills() {
    BackedFixture f;
    const u32 node = f.backed("a", 0);
    CHECK_EQ(f.fs.set_size(node, 3100), 0u);
    CHECK_EQ(f.fs.node(node).source, RamFs::kNone);
    std::vector<u8> expected = f.sources.files[0];
    expected.resize(3100, 0);
    expect_bytes(read_all(f.fs, node), expected);
    CHECK_EQ(f.fs.backed_bytes(), 0u);
}

void shrinking_copies_only_the_prefix() {
    BackedFixture f;
    const u32 node = f.backed("a", 0);
    CHECK_EQ(f.fs.set_size(node, 500), 0u);
    CHECK_EQ(f.fs.node(node).source, RamFs::kNone);
    CHECK_EQ(f.fs.node(node).size, 500u);
    CHECK_EQ(f.sources.bytes_read, 500u);
    CHECK_EQ(f.sources.furthest, 500u);
    CHECK_EQ(f.fs.backed_bytes(), 0u);
    std::vector<u8> expected(f.sources.files[0].begin(), f.sources.files[0].begin() + 500);
    expect_bytes(read_all(f.fs, node), expected);
}

void the_same_size_keeps_the_source() {
    BackedFixture f;
    const u32 node = f.backed("a", 0);
    CHECK_EQ(f.fs.set_size(node, 3000), 0u);
    CHECK_EQ(f.fs.node(node).source, 0u);
    CHECK_EQ(f.sources.reads, 0u);
}

void truncating_drops_the_source_without_reading() {
    BackedFixture f;
    const u32 node = f.backed("a", 0);
    CHECK_EQ(f.fs.set_size(node, 0), 0u);
    CHECK_EQ(f.fs.node(node).source, RamFs::kNone);
    CHECK_EQ(f.fs.node(node).size, 0u);
    CHECK_EQ(f.fs.backed_bytes(), 0u);
    const u32 other = f.backed("b", 1);
    u32 again = RamFs::kNone;
    CHECK_EQ(f.fs.create_file(0, "b", again), 0u);
    CHECK_EQ(again, other);
    CHECK_EQ(f.fs.node(other).source, RamFs::kNone);
    CHECK_EQ(f.fs.node(other).size, 0u);
    CHECK_EQ(f.fs.backed_bytes(), 0u);
    CHECK_EQ(f.sources.reads, 0u);
    CHECK_EQ(f.fake.allocs, 0u);
}

void a_failed_copy_leaves_the_node_backed() {
    BackedFixture f;
    const u32 node = f.backed("a", 0);
    const u8 byte = 1;
    f.sources.error = ERROR_NOT_A_DOS_DISK;
    CHECK_EQ(f.fs.write(node, 5, &byte, 1), ERROR_NOT_A_DOS_DISK);
    CHECK_EQ(f.fs.set_size(node, 4000), ERROR_NOT_A_DOS_DISK);
    CHECK_EQ(f.fs.set_size(node, 100), ERROR_NOT_A_DOS_DISK);
    CHECK_EQ(f.fs.node(node).source, 0u);
    CHECK_EQ(f.fs.node(node).size, 3000u);
    CHECK_EQ(f.fs.node(node).capacity, 0u);
    CHECK_EQ(f.fs.bytes_used(), 0u);
    CHECK_EQ(f.fs.backed_bytes(), 3000u);
    CHECK_EQ(f.fake.live, 0u);
    f.sources.error = ERROR_NO_DISK;
    CHECK_EQ(f.fs.write(node, 5, &byte, 1), ERROR_NO_DISK);
    f.sources.error = 0;
    f.fake.fail_alloc = true;
    CHECK_EQ(f.fs.write(node, 5, &byte, 1), ERROR_DISK_FULL);
    CHECK_EQ(f.fs.set_size(node, 4000), ERROR_DISK_FULL);
    CHECK_EQ(f.fs.node(node).source, 0u);
    CHECK_EQ(f.fs.node(node).size, 3000u);
    CHECK_EQ(f.fs.backed_bytes(), 3000u);
    CHECK_EQ(f.fake.live, 0u);
    f.fake.fail_alloc = false;
    std::vector<u8> expected = f.sources.files[0];
    expect_bytes(read_all(f.fs, node), expected);
}

void remove_and_rename_act_on_the_node_alone() {
    BackedFixture f;
    const u32 a = f.backed("a", 0);
    const u32 b = f.backed("b", 1);
    CHECK_EQ(f.fs.backed_bytes(), 3010u);
    CHECK_EQ(f.fs.rename(a, 0, "renamed"), 0u);
    CHECK_EQ(f.fs.node(a).source, 0u);
    expect_bytes(read_all(f.fs, a), f.sources.files[0]);
    CHECK_EQ(f.fs.remove(b), 0u);
    CHECK_EQ(f.fs.backed_bytes(), 3000u);
    u32 gone = RamFs::kNone;
    CHECK_EQ(f.fs.find(0, "b", gone), ERROR_OBJECT_NOT_FOUND);
    CHECK_EQ(f.fs.set_protection(a, 2), 0u);
    CHECK_EQ(f.fs.set_comment(a, "note"), 0u);
    CHECK_EQ(f.fs.set_date(a, 1, 2, 3), 0u);
    CHECK_EQ(f.fs.node(a).source, 0u);
    CHECK_EQ(f.fs.bytes_used(), 0u);
    CHECK_EQ(f.fs.remove(a), 0u);
    CHECK_EQ(f.fs.backed_bytes(), 0u);
    CHECK_EQ(f.fs.used_nodes(), 1u);
}

void a_backed_file_replaces_one_of_its_name() {
    BackedFixture f;
    const u32 first = f.backed("a", 0);
    const u32 second = f.backed("A", 1);
    CHECK_EQ(second, first);
    CHECK_EQ(f.fs.node(first).size, 10u);
    CHECK_EQ(f.fs.node(first).source, 1u);
    CHECK_EQ(f.fs.backed_bytes(), 10u);
    make_dir(f.fs, 0, "d");
    u32 node = RamFs::kNone;
    CHECK_EQ(f.fs.create_backed(0, "d", 10, 1, node), ERROR_OBJECT_EXISTS);
    CHECK_EQ(f.fs.backed_bytes(), 10u);
}

void init_takes_a_root_name() {
    FakeStore fake;
    RamFs fs;
    CHECK(fs.init(wire(fake), "Nexus7"));
    CHECK(std::strcmp(fs.node(0).name, "Nexus7") == 0);
    fs.set_root_name("A name that is longer than the thirty characters");
    CHECK_EQ(std::strlen(fs.node(0).name), 30u);
    fs.set_root_name("Other");
    CHECK(std::strcmp(fs.node(0).name, "Other") == 0);
    CHECK_EQ(fs.rename(0, 0, "Third"), ERROR_OBJECT_IN_USE);
    CHECK(std::strcmp(fs.node(0).name, "Other") == 0);
    CHECK(fs.init(wire(fake)));
    CHECK(std::strcmp(fs.node(0).name, "Ram Disk") == 0);
}

void init_forgets_backed_files() {
    BackedFixture f;
    f.backed("a", 0);
    RamFs::Store again = wire(f.fake);
    CHECK(f.fs.init(again));
    CHECK_EQ(f.fs.backed_bytes(), 0u);
    CHECK_EQ(f.fs.used_nodes(), 1u);
}

// The alloc a copy-up needs may write to the backed file itself: the copy-up
// then finds the file plain already and takes nothing from the backed count a
// second time.
void a_write_during_a_copy_up_alloc() {
    BackedFixture f;
    u32 node = RamFs::kNone;
    CHECK_EQ(f.fs.create_backed(0, "a", 3000, 0, node), 0u);
    CHECK_EQ(f.fs.backed_bytes(), 3000ull);
    f.fake.fs = &f.fs;
    f.fake.nested_node = node;
    f.fake.nested_bytes = 300;
    write_text(f.fs, node, 0, "xx");
    CHECK_EQ(f.fs.backed_bytes(), 0ull);
    CHECK_EQ(f.fs.node(node).source, RamFs::kNone);
    CHECK_EQ(f.fs.node(node).size, 3000u);
    const std::vector<u8> back = read_all(f.fs, node);
    CHECK_EQ(back[0], 'x');
    CHECK_EQ(back[1], 'x');
    CHECK_EQ(back[2], 'b');
}

// What the files hold goes back to the store when the volume goes.
void destructor_frees_file_data() {
    FakeStore fake;
    {
        RamFs fs;
        CHECK(fs.init(wire(fake)));
        const u32 dir = make_dir(fs, 0, "dir");
        for (u32 i = 0; i < 100; ++i) {
            char name[16];
            std::snprintf(name, sizeof name, "f%u", i);
            const u32 node = make_file(fs, i % 2 == 0 ? 0 : dir, name);
            write_text(fs, node, 0, "some bytes");
        }
        CHECK(fake.live > 0u);
    }
    CHECK_EQ(fake.live, 0u);
}

int main() {
    a_write_during_a_copy_up_alloc();
    destructor_frees_file_data();
    CHECK(!constinit_probe.valid(0));
    CHECK_EQ(constinit_probe.used_nodes(), 0u);
    root_is_ram_disk();
    find_path_nested_case_insensitive();
    find_path_folds_latin1();
    invalid_names_rejected();
    write_in_pieces_reads_back();
    write_past_end_zero_fills();
    set_size_shrink_then_grow();
    create_file_truncates();
    create_file_over_dir();
    create_dir_duplicate();
    create_file_in_use();
    remove_rules();
    removing_files_releases_bytes();
    rename_rules();
    rename_case_only_keeps_node();
    alloc_failure_keeps_file();
    a_write_made_during_an_alloc_keeps_its_data();
    thousands_of_nodes();
    lowest_free_index_first();
    a_stale_cursor_still_lists();
    rename_keeps_index_order();
    no_table_memory_fails_cleanly();
    store_pages_hold_the_table();
    comment_limit();
    protection_and_date_stored();
    new_nodes_stamped();
    next_child_in_index_order();
    read_dir_wrong_type();
    init_twice_frees_data();
    a_store_that_grows_in_place_keeps_one_block();
    a_grow_that_fails_keeps_the_file();
    a_backed_node_reads_through_the_hook();
    a_node_without_a_hook_cannot_read();
    a_write_copies_the_file_up();
    a_write_past_the_end_extends_after_the_copy();
    growing_copies_up_and_zero_fills();
    shrinking_copies_only_the_prefix();
    the_same_size_keeps_the_source();
    truncating_drops_the_source_without_reading();
    a_failed_copy_leaves_the_node_backed();
    remove_and_rename_act_on_the_node_alone();
    a_backed_file_replaces_one_of_its_name();
    init_takes_a_root_name();
    init_forgets_backed_files();
    return check::finish("test_ram_fs");
}
