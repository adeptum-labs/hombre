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

inline bool add(char* out, u32& length, const char* data, u32 bytes) {
    if (bytes > kBodyBytes - length) return false;
    for (u32 i = 0; i < bytes; ++i) out[length + i] = data[i];
    length += bytes;
    return true;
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

inline bool decode_slot(const u8* slot, Text& text, u32& sequence) {
    if (slot == nullptr) return false;
    static constexpr char magic[8] = {'H', 'O', 'M', 'B', 'R', 'C', 'F', 'G'};
    for (u32 i = 0; i < 8; ++i)
        if (slot[i] != static_cast<u8>(magic[i])) return false;
    if (pc_partitions_detail::le32(slot + 8) != kVersion) return false;
    const u32 body_bytes = pc_partitions_detail::le32(slot + 16);
    if (body_bytes > kBodyBytes) return false;
    if (pc_partitions_detail::crc32(slot + kHeaderBytes, body_bytes) !=
        pc_partitions_detail::le32(slot + 20))
        return false;
    text = Text{};
    for (u32 i = 0; i < body_bytes; ++i) text.data[i] = static_cast<char>(slot[kHeaderBytes + i]);
    text.length = body_bytes;
    sequence = pc_partitions_detail::le32(slot + 12);
    return true;
}

struct Choice {
    bool found = false;
    u32 slot = 0;
    u32 sequence = 0;
};

inline Choice choose(const u8* file, Text& text) {
    Text first, second;
    u32 first_sequence = 0, second_sequence = 0;
    const bool first_valid = decode_slot(file, first, first_sequence);
    const bool second_valid = decode_slot(file + kSlotBytes, second, second_sequence);
    // Sequences wrap, so their difference decides which slot is newer.
    if (first_valid && (!second_valid ||
                        static_cast<i32>(second_sequence - first_sequence) <= 0)) {
        text = first;
        return Choice{true, 0, first_sequence};
    }
    if (second_valid) {
        text = second;
        return Choice{true, 1, second_sequence};
    }
    return Choice{};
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

inline bool get(const Text& text, const char* key, char* out, u32 capacity) {
    if (key == nullptr || out == nullptr || capacity == 0) return false;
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
        const u32 value_length = end - (equals + 1);
        if (value_length > capacity - 1) return false;
        for (u32 i = 0; i < value_length; ++i) out[i] = text.data[equals + 1 + i];
        out[value_length] = '\0';
        return true;
    }
    return false;
}

inline bool set(Text& text, const char* key, const char* value) {
    if (!settings_detail::key_valid(key) || !settings_detail::value_valid(value)) return false;
    const u32 key_length = settings_detail::length_of(key);
    const u32 value_length = settings_detail::length_of(value);
    char out[kBodyBytes];
    u32 length = 0;
    bool replaced = false;
    u32 at = 0;
    while (at < text.length) {
        const u32 line_start = at;
        while (at < text.length && text.data[at] != '\n') ++at;
        const bool terminated = at < text.length;
        const u32 line_end = at;
        if (terminated) ++at;
        u32 equals = line_start;
        while (equals < line_end && text.data[equals] != '=') ++equals;
        const bool matches = equals < line_end &&
            settings_detail::line_key_matches(text.data, line_start, equals, key, key_length);
        if (matches) {
            if (replaced) continue;
            replaced = true;
            if (!settings_detail::add(out, length, key, key_length) ||
                !settings_detail::add(out, length, "=", 1) ||
                !settings_detail::add(out, length, value, value_length) ||
                !settings_detail::add(out, length, "\n", 1))
                return false;
        } else {
            const u32 bytes = (terminated ? line_end + 1 : line_end) - line_start;
            if (!settings_detail::add(out, length, text.data + line_start, bytes)) return false;
        }
    }
    if (!replaced) {
        if (length > 0 && out[length - 1] != '\n' &&
            !settings_detail::add(out, length, "\n", 1))
            return false;
        if (!settings_detail::add(out, length, key, key_length) ||
            !settings_detail::add(out, length, "=", 1) ||
            !settings_detail::add(out, length, value, value_length) ||
            !settings_detail::add(out, length, "\n", 1))
            return false;
    }
    for (u32 i = 0; i < length; ++i) text.data[i] = out[i];
    text.length = length;
    return true;
}

}
