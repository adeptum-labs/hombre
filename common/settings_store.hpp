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

#pragma once

#include "pc_partitions.hpp"
#include "types.hpp"

namespace hombre::settings {

// Two slots hold settings in one file: a write cuts the slot it does not
// read, so a power cut or a pulled stick leaves the older slot intact and the
// newer one fails its CRC. Each slot is a fixed size, which lets the store
// find the body without any file system metadata.

inline constexpr char kFileName[] = "HOMBRE.CFG";
inline constexpr u32 kSlotBytes = 8192, kSlots = 2, kFileBytes = kSlotBytes * kSlots;
inline constexpr u32 kHeaderBytes = 32, kBodyBytes = kSlotBytes - kHeaderBytes;
inline constexpr u32 kVersion = 1;

// Slot, little endian: "HOMBRCFG", u32 version, u32 sequence, u32 body bytes,
// u32 crc32 of the body, 8 zero bytes; then the body, then zeroes.
struct Text {
    char data[kBodyBytes]{};
    u32 length = 0;
};

namespace settings_detail {

inline void put_le32(u8* p, u32 value) {
    for (u32 i = 0; i < 4; ++i) p[i] = static_cast<u8>(value >> (8 * i));
}

inline u32 length_of(const char* text) {
    u32 length = 0;
    while (text[length] != '\0') ++length;
    return length;
}

inline bool key_valid(const char* key) {
    if (key == nullptr || *key == '\0') return false;
    for (; *key != '\0'; ++key) {
        const char c = *key;
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
            return false;
    }
    return true;
}

inline bool value_valid(const char* value) {
    if (value == nullptr) return false;
    for (; *value != '\0'; ++value)
        if (*value < 0x20 || *value > 0x7E) return false;
    return true;
}

inline bool line_key_matches(const char* data, u32 begin, u32 equals, const char* key,
                             u32 key_length) {
    if (equals - begin != key_length) return false;
    for (u32 i = 0; i < key_length; ++i)
        if (data[begin + i] != key[i]) return false;
    return true;
}

}

inline bool encode_slot(const Text& text, u32 sequence, u8* slot) {
    if (slot == nullptr || text.length > kBodyBytes) return false;
    static constexpr char magic[8] = {'H', 'O', 'M', 'B', 'R', 'C', 'F', 'G'};
    for (u32 i = 0; i < 8; ++i) slot[i] = static_cast<u8>(magic[i]);
    settings_detail::put_le32(slot + 8, kVersion);
    settings_detail::put_le32(slot + 12, sequence);
    settings_detail::put_le32(slot + 16, text.length);
    settings_detail::put_le32(slot + 20,
                              pc_partitions_detail::crc32(reinterpret_cast<const u8*>(text.data),
                                                          text.length));
    for (u32 i = 24; i < kHeaderBytes; ++i) slot[i] = 0;
    for (u32 i = 0; i < text.length; ++i)
        slot[kHeaderBytes + i] = static_cast<u8>(text.data[i]);
    for (u32 i = kHeaderBytes + text.length; i < kSlotBytes; ++i) slot[i] = 0;
    return true;
}

// Whether the slot holds settings, without copying them out.
inline bool check_slot(const u8* slot, u32& sequence, u32& body_bytes) {
    if (slot == nullptr) return false;
    static constexpr char magic[8] = {'H', 'O', 'M', 'B', 'R', 'C', 'F', 'G'};
    for (u32 i = 0; i < 8; ++i)
        if (slot[i] != static_cast<u8>(magic[i])) return false;
    if (pc_partitions_detail::le32(slot + 8) != kVersion) return false;
    const u32 bytes = pc_partitions_detail::le32(slot + 16);
    if (bytes > kBodyBytes) return false;
    if (pc_partitions_detail::crc32(slot + kHeaderBytes, bytes) !=
        pc_partitions_detail::le32(slot + 20))
        return false;
    sequence = pc_partitions_detail::le32(slot + 12);
    body_bytes = bytes;
    return true;
}

inline bool decode_slot(const u8* slot, Text& text, u32& sequence) {
    u32 body_bytes = 0;
    if (!check_slot(slot, sequence, body_bytes)) return false;
    for (u32 i = 0; i < kBodyBytes; ++i)
        text.data[i] = i < body_bytes ? static_cast<char>(slot[kHeaderBytes + i]) : '\0';
    text.length = body_bytes;
    return true;
}

struct Choice {
    bool found = false;
    u32 slot = 0;
    u32 sequence = 0;
};

inline Choice choose(const u8* file, Text& text) {
    u32 first = 0, second = 0, bytes = 0;
    const bool first_valid = check_slot(file, first, bytes);
    const bool second_valid = check_slot(file + kSlotBytes, second, bytes);
    if (!first_valid && !second_valid) return Choice{};
    // Sequences wrap, so their difference decides which slot is newer.
    const u32 slot =
        first_valid && (!second_valid || static_cast<i32>(second - first) <= 0) ? 0 : 1;
    decode_slot(file + slot * kSlotBytes, text, slot == 0 ? first : second);
    return Choice{true, slot, slot == 0 ? first : second};
}

inline u32 next_slot(const Choice& choice) {
    if (!choice.found) return 0;
    return choice.slot == 0 ? 1 : 0;
}

inline u32 next_sequence(const Choice& choice) {
    return choice.found ? choice.sequence + 1 : 1;
}

inline bool file_size_ok(u32 bytes) {
    return bytes == kFileBytes;
}

// Where the value of the key's first line lies in the text.
inline bool find(const Text& text, const char* key, u32& begin, u32& length) {
    if (key == nullptr) return false;
    const u32 key_length = settings_detail::length_of(key);
    u32 at = 0;
    while (at < text.length) {
        const u32 line_start = at;
        while (at < text.length && text.data[at] != '\n') ++at;
        const u32 line_end = at;
        if (at < text.length) ++at;
        u32 end = line_end;
        if (end > line_start && text.data[end - 1] == '\r') --end;
        u32 equals = line_start;
        while (equals < end && text.data[equals] != '=') ++equals;
        if (equals == end ||
            !settings_detail::line_key_matches(text.data, line_start, equals, key, key_length))
            continue;
        begin = equals + 1;
        length = end - begin;
        return true;
    }
    return false;
}

inline bool get(const Text& text, const char* key, char* out, u32 capacity) {
    if (key == nullptr || out == nullptr || capacity == 0) return false;
    u32 begin = 0, value_length = 0;
    if (!find(text, key, begin, value_length)) return false;
    if (value_length > capacity - 1) return false;
    for (u32 i = 0; i < value_length; ++i) out[i] = text.data[begin + i];
    out[value_length] = '\0';
    return true;
}

// Whether older holds a value for the key that newer no longer holds: the
// key is gone or has another value.
inline bool value_dropped(const Text& older, const Text& newer, const char* key) {
    u32 old_begin = 0, old_length = 0, new_begin = 0, new_length = 0;
    if (!find(older, key, old_begin, old_length)) return false;
    if (!find(newer, key, new_begin, new_length) || new_length != old_length) return true;
    for (u32 i = 0; i < old_length; ++i)
        if (older.data[old_begin + i] != newer.data[new_begin + i]) return true;
    return false;
}

// Rewrites the text in place: the key's first line takes the new value, any
// further line with the key goes, and a new key is added at the end. The text
// is unchanged when the result would not fit.
inline bool set(Text& text, const char* key, const char* value) {
    if (!settings_detail::key_valid(key) || !settings_detail::value_valid(value)) return false;
    const u32 key_length = settings_detail::length_of(key);
    const u32 value_length = settings_detail::length_of(value);
    // The end of the line at `at`, its newline included.
    const auto line_end = [&text](u32 at) {
        while (at < text.length && text.data[at] != '\n') ++at;
        return at < text.length ? at + 1 : at;
    };
    const auto matches = [&](u32 at, u32 end) {
        u32 equals = at;
        while (equals < end && text.data[equals] != '=' && text.data[equals] != '\n') ++equals;
        return equals < end && text.data[equals] == '=' &&
               settings_detail::line_key_matches(text.data, at, equals, key, key_length);
    };

    u32 removed = 0;
    u32 place = 0;
    bool found = false;
    for (u32 at = 0; at < text.length; at = line_end(at)) {
        const u32 end = line_end(at);
        if (!matches(at, end)) continue;
        if (!found) place = at;
        found = true;
        removed += end - at;
    }
    const bool newline_first =
        !found && text.length > 0 && text.data[text.length - 1] != '\n';
    const u32 added = (newline_first ? 1 : 0) + key_length + 1 + value_length + 1;
    if (value_length > kBodyBytes || added > kBodyBytes - (text.length - removed)) return false;

    u32 kept = 0;
    for (u32 at = 0; at < text.length;) {
        const u32 end = line_end(at);
        if (matches(at, end)) {
            at = end;
            continue;
        }
        while (at < end) text.data[kept++] = text.data[at++];
    }
    if (!found) place = kept;
    for (u32 i = kept; i > place; --i) text.data[i - 1 + added] = text.data[i - 1];
    u32 out = place;
    if (newline_first) text.data[out++] = '\n';
    for (u32 i = 0; i < key_length; ++i) text.data[out++] = key[i];
    text.data[out++] = '=';
    for (u32 i = 0; i < value_length; ++i) text.data[out++] = value[i];
    text.data[out] = '\n';
    // A shorter text leaves nothing of the old lines behind it.
    for (u32 i = kept + added; i < text.length; ++i) text.data[i] = '\0';
    text.length = kept + added;
    return true;
}

// Rewrites the text in place without any line that has the key. Text without
// the key is left as it is; only an invalid key is refused.
inline bool remove(Text& text, const char* key) {
    if (!settings_detail::key_valid(key)) return false;
    const u32 key_length = settings_detail::length_of(key);
    const auto line_end = [&text](u32 at) {
        while (at < text.length && text.data[at] != '\n') ++at;
        return at < text.length ? at + 1 : at;
    };
    const auto matches = [&](u32 at, u32 end) {
        u32 equals = at;
        while (equals < end && text.data[equals] != '=' && text.data[equals] != '\n') ++equals;
        return equals < end && text.data[equals] == '=' &&
               settings_detail::line_key_matches(text.data, at, equals, key, key_length);
    };

    u32 kept = 0;
    for (u32 at = 0; at < text.length;) {
        const u32 end = line_end(at);
        if (matches(at, end)) {
            at = end;
            continue;
        }
        while (at < end) text.data[kept++] = text.data[at++];
    }
    // Nothing of the lines taken out stays behind the text.
    for (u32 i = kept; i < text.length; ++i) text.data[i] = '\0';
    text.length = kept;
    return true;
}

// The slots a save writes, in order. The one that is not the newest comes
// first, so the newest survives a write that stops part way. When the save
// drops the value of a key in secret_keys, the newest slot is written over
// next, so that no slot keeps the old value.
struct SavePlan {
    u32 count = 0;
    u32 slot[kSlots]{};
    u32 sequence[kSlots]{};
};

inline SavePlan plan_save(const Choice& choice, const Text& newest, const Text& text,
                          const char* const* secret_keys, u32 key_count) {
    SavePlan plan;
    plan.count = 1;
    plan.slot[0] = next_slot(choice);
    plan.sequence[0] = next_sequence(choice);
    if (!choice.found) return plan;
    for (u32 i = 0; i < key_count; ++i) {
        if (value_dropped(newest, text, secret_keys[i])) {
            plan.count = 2;
            plan.slot[1] = choice.slot;
            plan.sequence[1] = plan.sequence[0] + 1;
            break;
        }
    }
    return plan;
}

}
