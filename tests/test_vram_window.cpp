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
#include "fw_cfg_dir.hpp"
#include "gfx/vram_window.hpp"

using namespace hombre;

namespace {

constexpr u64 kMiB = 1ull << 20;

void screen_reserve_is_the_largest_mode_rounded_up() {
    static_assert(gfx::screen_reserve(64 * kMiB, 8 * kMiB) == 8 * kMiB);
    static_assert(gfx::screen_reserve(64 * kMiB, 8 * kMiB + 1) == 10 * kMiB);
    static_assert(gfx::screen_reserve(64 * kMiB, 1920 * 1080 * 4) == 8 * kMiB);
    CHECK_EQ(gfx::screen_reserve(64 * kMiB, 8 * kMiB + 1), 10u * kMiB);
    CHECK_EQ(gfx::screen_reserve(16 * kMiB, 1920 * 1080 * 4), 8u * kMiB);
    CHECK_EQ(gfx::screen_reserve(64 * kMiB, 8 * kMiB - 1), 8u * kMiB);
}

void screen_reserve_is_at_most_half_the_video_memory() {
    static_assert(gfx::screen_reserve(64 * kMiB, 768 * kMiB) == 32 * kMiB);
    static_assert(gfx::screen_reserve(64 * kMiB, 32 * kMiB) == 32 * kMiB);
    CHECK_EQ(gfx::screen_reserve(64 * kMiB, 768 * kMiB), 32u * kMiB);
    CHECK_EQ(gfx::screen_reserve(16 * kMiB, 64 * kMiB), 8u * kMiB);
    CHECK_EQ(gfx::screen_reserve(3 * kMiB, 8 * kMiB), 2u * kMiB);
}

void the_window_is_the_free_pages_that_remain() {
    static_assert(gfx::window_bytes(64 * kMiB, 32 * kMiB) == 32 * kMiB);
    static_assert(gfx::window_bytes(64 * kMiB, 8 * kMiB) == 56 * kMiB);
    static_assert(gfx::window_bytes(3 * kMiB, 2 * kMiB) == 0);
    CHECK_EQ(gfx::window_bytes(16 * kMiB, 8 * kMiB), 8u * kMiB);
    CHECK_EQ(gfx::window_bytes(5 * kMiB, 0), 4u * kMiB);
    CHECK_EQ(gfx::window_bytes(64 * kMiB, 64 * kMiB), 0u);
    CHECK_EQ(gfx::window_bytes(0, 0), 0u);
}

void the_window_between_two_bounds_is_whole_pages_up_to_the_cap() {
    static_assert(gfx::window_span(8 * kMiB, 72 * kMiB, 64 * kMiB) == 64 * kMiB);
    static_assert(gfx::window_span(8 * kMiB, 40 * kMiB, 64 * kMiB) == 32 * kMiB);
    static_assert(gfx::window_span(8 * kMiB, 9 * kMiB, 64 * kMiB) == 0);
    static_assert(gfx::window_span(9 * kMiB, 8 * kMiB, 64 * kMiB) == 0);
    static_assert(gfx::window_span(8 * kMiB, 16 * kMiB, 5 * kMiB) == 4 * kMiB);
    CHECK_EQ(gfx::window_span(8 * kMiB + 1, 10 * kMiB + 5, 64 * kMiB), 2u * kMiB);
    CHECK_EQ(gfx::window_span(0, 64 * kMiB, 64 * kMiB), 64u * kMiB);
}

void the_window_fits_below_the_limit() {
    static_assert(gfx::window_fit(64 * kMiB, 0x7C000000, 0x80000000) == 64 * kMiB);
    CHECK_EQ(gfx::window_fit(64 * kMiB, 0x7C000000, 0x80000000), 64u * kMiB);
    CHECK_EQ(gfx::window_fit(128 * kMiB, 0x7C000000, 0x80000000), 64u * kMiB);
    CHECK_EQ(gfx::window_fit(16 * kMiB, 0x24600000, 0x80000000), 16u * kMiB);
    // 47 MiB of room give 46 MiB of whole 2 MiB pages.
    CHECK_EQ(gfx::window_fit(64 * kMiB, 0x7D100000, 0x80000000), 46u * kMiB);
    CHECK_EQ(gfx::window_fit(8 * kMiB, 0x80000000, 0x80000000), 0u);
    CHECK_EQ(gfx::window_fit(8 * kMiB, 0x90000000, 0x80000000), 0u);
}

void put_be32(u8* bytes, u32 value) {
    bytes[0] = static_cast<u8>(value >> 24);
    bytes[1] = static_cast<u8>(value >> 16);
    bytes[2] = static_cast<u8>(value >> 8);
    bytes[3] = static_cast<u8>(value);
}

void put_entry(u8* entry, u32 size, u16 select, const char* name) {
    put_be32(entry, size);
    entry[4] = static_cast<u8>(select >> 8);
    entry[5] = static_cast<u8>(select);
    for (u32 i = 0; i < fw_cfg::kNameBytes && name[i] != '\0'; ++i) {
        entry[fw_cfg::kNameAt + i] = static_cast<u8>(name[i]);
    }
}

void the_directory_gives_a_file_its_selector_and_size() {
    u8 directory[4 + 2 * fw_cfg::kEntryBytes] = {};
    put_be32(directory, 2);
    put_entry(directory + 4, 3, 0x20, "opt/other");
    put_entry(directory + 4 + fw_cfg::kEntryBytes, 5, 0x21, "opt/hombre/vram");

    fw_cfg::FileEntry entry{};
    CHECK(fw_cfg::find_file(directory, sizeof directory, "opt/hombre/vram", entry));
    CHECK_EQ(entry.select, 0x21);
    CHECK_EQ(entry.size, 5u);
    CHECK(fw_cfg::find_file(directory, sizeof directory, "opt/other", entry));
    CHECK_EQ(entry.select, 0x20);
    CHECK_EQ(entry.size, 3u);
    CHECK(!fw_cfg::find_file(directory, sizeof directory, "opt/hombre/vram2", entry));
    CHECK(!fw_cfg::find_file(directory, sizeof directory, "opt", entry));
}

void a_directory_that_lies_about_its_entries_finds_nothing() {
    u8 directory[4 + fw_cfg::kEntryBytes] = {};
    put_be32(directory, 2);
    put_entry(directory + 4, 5, 0x21, "opt/hombre/vram");

    fw_cfg::FileEntry entry{};
    CHECK(!fw_cfg::find_file(directory, sizeof directory, "opt/hombre/vram", entry));
    CHECK(!fw_cfg::find_file(directory, 3, "opt/hombre/vram", entry));
    CHECK(!fw_cfg::find_file(directory, 0, "opt/hombre/vram", entry));
}

void a_name_without_a_terminator_is_no_name() {
    u8 directory[4 + fw_cfg::kEntryBytes] = {};
    put_be32(directory, 1);
    put_entry(directory + 4, 5, 0x21, "opt/hombre/vram");
    for (u32 i = 0; i < fw_cfg::kNameBytes; ++i) {
        directory[4 + fw_cfg::kNameAt + i] = 'a';
    }

    char name[fw_cfg::kNameBytes + 1] = {};
    for (u32 i = 0; i < fw_cfg::kNameBytes; ++i) {
        name[i] = 'a';
    }
    fw_cfg::FileEntry entry{};
    CHECK(!fw_cfg::find_file(directory, sizeof directory, name, entry));
}

}

int main() {
    screen_reserve_is_the_largest_mode_rounded_up();
    screen_reserve_is_at_most_half_the_video_memory();
    the_window_is_the_free_pages_that_remain();
    the_window_between_two_bounds_is_whole_pages_up_to_the_cap();
    the_window_fits_below_the_limit();
    the_directory_gives_a_file_its_selector_and_size();
    a_directory_that_lies_about_its_entries_finds_nothing();
    a_name_without_a_terminator_is_no_name();
    return check::finish("test_vram_window");
}
