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
#include "settings_store.hpp"

#include <initializer_list>
#include <string>

using namespace hombre::settings;
using hombre::u32;
using hombre::u8;

namespace {

std::string body(const Text& text) { return std::string(text.data, text.length); }

void fill(Text& text, const char* lines) {
    while (text.length < kBodyBytes && lines[text.length] != '\0') {
        text.data[text.length] = lines[text.length];
        ++text.length;
    }
}

void write_le32(u8* p, u32 value) {
    for (u32 i = 0; i < 4; ++i) p[i] = static_cast<u8>(value >> (8 * i));
}

void round_trip() {
    Text source;
    CHECK(set(source, "wired.enabled", "on"));
    u8 slot[kSlotBytes]{};
    CHECK(encode_slot(source, 7, slot));
    Text decoded;
    u32 sequence = 0;
    CHECK(decode_slot(slot, decoded, sequence));
    CHECK_EQ(sequence, 7u);
    CHECK(body(decoded) == "wired.enabled=on\n");
    CHECK_EQ(decoded.length, source.length);
}

void header_layout() {
    Text source;
    CHECK(set(source, "wired.enabled", "on"));
    u8 slot[kSlotBytes]{};
    CHECK(encode_slot(source, 7, slot));
    CHECK(std::string(reinterpret_cast<const char*>(slot), 8) == "HOMBRCFG");
    CHECK_EQ(hombre::pc_partitions_detail::le32(slot + 8), 1u);
    CHECK_EQ(hombre::pc_partitions_detail::le32(slot + 12), 7u);
    CHECK_EQ(hombre::pc_partitions_detail::le32(slot + 16), source.length);
    CHECK_EQ(hombre::pc_partitions_detail::le32(slot + 20),
             hombre::pc_partitions_detail::crc32(slot + kHeaderBytes, source.length));
    for (u32 i = 24; i < kHeaderBytes; ++i) CHECK_EQ(slot[i], u8{0});
    for (u32 i = kHeaderBytes + source.length; i < kSlotBytes; ++i) CHECK_EQ(slot[i], u8{0});
}

void damage_is_refused() {
    Text source;
    CHECK(set(source, "wired.enabled", "on"));
    u8 slot[kSlotBytes]{};
    CHECK(encode_slot(source, 3, slot));
    Text decoded;
    u32 sequence = 0;

    u8 changed[kSlotBytes]{};
    for (u32 i = 0; i < kSlotBytes; ++i) changed[i] = slot[i];
    changed[kHeaderBytes] = static_cast<u8>(changed[kHeaderBytes] ^ 0xFF);
    CHECK(!decode_slot(changed, decoded, sequence));

    for (u32 i = 0; i < kSlotBytes; ++i) changed[i] = slot[i];
    changed[0] = 'X';
    CHECK(!decode_slot(changed, decoded, sequence));

    for (u32 i = 0; i < kSlotBytes; ++i) changed[i] = slot[i];
    write_le32(changed + 8, 2);
    CHECK(!decode_slot(changed, decoded, sequence));

    for (u32 i = 0; i < kSlotBytes; ++i) changed[i] = slot[i];
    write_le32(changed + 16, kBodyBytes + 1);
    CHECK(!decode_slot(changed, decoded, sequence));
}

void choose_takes_the_newer() {
    Text older, newer;
    CHECK(set(older, "wired.mode", "automatic"));
    CHECK(set(newer, "wired.mode", "manual"));

    u8 file[kFileBytes]{};
    CHECK(encode_slot(older, 5, file));
    CHECK(encode_slot(newer, 6, file + kSlotBytes));
    Text chosen;
    Choice choice = choose(file, chosen);
    CHECK(choice.found);
    CHECK_EQ(choice.slot, 1u);
    CHECK_EQ(choice.sequence, 6u);
    CHECK_EQ(next_slot(choice), 0u);
    CHECK_EQ(next_sequence(choice), 7u);
    CHECK(body(chosen) == "wired.mode=manual\n");

    CHECK(encode_slot(older, 0xFFFFFFFFu, file));
    CHECK(encode_slot(newer, 0u, file + kSlotBytes));
    choice = choose(file, chosen);
    CHECK(choice.found);
    CHECK_EQ(choice.slot, 1u);
    CHECK_EQ(choice.sequence, 0u);

    u8 none[kFileBytes]{};
    choice = choose(none, chosen);
    CHECK(!choice.found);
    CHECK_EQ(choice.slot, 0u);
    CHECK_EQ(next_slot(choice), 0u);
    CHECK_EQ(next_sequence(choice), 1u);
}

void half_written_slot_loses_to_the_older_one() {
    Text older, newer;
    CHECK(set(older, "wired.mode", "automatic"));
    CHECK(set(newer, "wired.mode", "manual"));
    u8 file[kFileBytes]{};
    CHECK(encode_slot(older, 3, file));
    CHECK(encode_slot(newer, 4, file + kSlotBytes));
    file[kSlotBytes + kHeaderBytes] = static_cast<u8>(file[kSlotBytes + kHeaderBytes] ^ 0xFF);
    Text chosen;
    const Choice choice = choose(file, chosen);
    CHECK(choice.found);
    CHECK_EQ(choice.slot, 0u);
    CHECK_EQ(choice.sequence, 3u);
    CHECK(body(chosen) == "wired.mode=automatic\n");
}

void only_the_exact_size_is_used() {
    CHECK(file_size_ok(kFileBytes));
    CHECK(!file_size_ok(0));
    CHECK(!file_size_ok(kFileBytes - 1));
    CHECK(!file_size_ok(kFileBytes + 1));
    CHECK(!file_size_ok(2 * kFileBytes));
}

void set_and_get() {
    Text text;
    CHECK(set(text, "a.b", "1"));
    CHECK(body(text) == "a.b=1\n");

    Text order;
    CHECK(set(order, "x", "1"));
    CHECK(set(order, "y", "2"));
    CHECK(set(order, "z", "3"));
    CHECK(set(order, "y", "9"));
    CHECK(body(order) == "x=1\ny=9\nz=3\n");

    Text duplicate;
    fill(duplicate, "a=1\nb=2\na=3\n");
    CHECK(set(duplicate, "a", "7"));
    CHECK(body(duplicate) == "a=7\nb=2\n");

    Text ten;
    CHECK(set(ten, "k", "1234567890"));
    char small[10];
    CHECK(!get(ten, "k", small, sizeof(small)));
    char large[11];
    CHECK(get(ten, "k", large, sizeof(large)));
    CHECK(std::string(large) == "1234567890");
    CHECK(!get(ten, "missing", large, sizeof(large)));
}

void store_keeps_other_lines() {
    Text text;
    CHECK(set(text, "link.peer", "abc"));
    CHECK(set(text, "wired.mode", "manual"));
    CHECK(set(text, "wired.mode", "automatic"));
    CHECK(body(text) == "link.peer=abc\nwired.mode=automatic\n");
}

void remove_drops_every_line() {
    Text duplicate;
    fill(duplicate, "a=1\nkeep=2\na=3\n");
    CHECK(remove(duplicate, "a"));
    CHECK(body(duplicate) == "keep=2\n");

    Text absent;
    fill(absent, "x=1\ny=2\n");
    const std::string before = body(absent);
    CHECK(remove(absent, "missing"));
    CHECK(body(absent) == before);

    Text bad;
    fill(bad, "x=1\n");
    CHECK(!remove(bad, "Bad"));
    CHECK(body(bad) == "x=1\n");

    Text empty;
    CHECK(remove(empty, "x"));
    CHECK(body(empty).empty());
}

void crlf_lines_read() {
    Text text;
    fill(text, "wired.mode=manual\r\n");
    char value[16];
    CHECK(get(text, "wired.mode", value, sizeof(value)));
    CHECK(std::string(value) == "manual");
}

void bad_input_is_refused() {
    Text text;
    CHECK(set(text, "link.peer", "abc"));
    const std::string before = body(text);
    for (const char* key : {"A", "a=b", "a\nb", ""}) CHECK(!set(text, key, "1"));
    for (const char* value : {"a\nb", "\x7f"}) CHECK(!set(text, "k", value));
    CHECK(body(text) == before);

    Text full;
    for (u32 i = 0; i < kBodyBytes; ++i) full.data[i] = 'a';
    full.length = kBodyBytes;
    const std::string full_before = body(full);
    CHECK(!set(full, "k", "v"));
    CHECK(body(full) == full_before);
}

}

int main() {
    round_trip();
    header_layout();
    damage_is_refused();
    choose_takes_the_newer();
    half_written_slot_loses_to_the_older_one();
    only_the_exact_size_is_used();
    set_and_get();
    store_keeps_other_lines();
    remove_drops_every_line();
    crlf_lines_read();
    bad_input_is_refused();
    return check::finish("test_settings_store");
}
