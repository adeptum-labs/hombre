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

#include "../types.hpp"

namespace hombre {

inline constexpr u32 kArchiveMaxPath = 256;

namespace archive_names_detail {

inline constexpr u32 kNameLimit = 30;

inline char lower_ascii(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

}

// Cleans one archive path into out (NUL terminated, at least length + 1 bytes),
// returns its length; 0 when nothing is left. Components are split at '/'.
// Dropped: a leading '/', a leading "name:" device part (everything up to and
// including the first ':' of the first component), empty components, "." and
// "..", and a trailing '/'. Inside a component every ':' and every control
// character below 0x20 becomes '_'. Bytes >= 0x80 pass through.
inline u32 archive_clean_path(const char* path, u32 length, char* out) {
    if (out == nullptr) {
        return 0;
    }
    out[0] = '\0';
    if (path == nullptr || length == 0) {
        return 0;
    }
    u32 index = 0;
    while (index < length && path[index] == '/') {
        ++index;
    }
    u32 first_end = index;
    while (first_end < length && path[first_end] != '/') {
        ++first_end;
    }
    for (u32 i = index; i < first_end; ++i) {
        if (path[i] == ':') {
            index = i + 1;
            break;
        }
    }
    u32 written = 0;
    while (index < length) {
        while (index < length && path[index] == '/') {
            ++index;
        }
        if (index >= length) {
            break;
        }
        u32 end = index;
        while (end < length && path[end] != '/') {
            ++end;
        }
        const u32 component = end - index;
        const bool dot = component == 1 && path[index] == '.';
        const bool dotdot = component == 2 && path[index] == '.' && path[index + 1] == '.';
        if (!dot && !dotdot) {
            if (written != 0) {
                out[written++] = '/';
            }
            for (u32 i = index; i < end; ++i) {
                const u8 byte = static_cast<u8>(path[i]);
                out[written++] =
                    byte < 0x20u || byte == static_cast<u8>(':') ? '_' : static_cast<char>(byte);
            }
        }
        index = end;
    }
    out[written] = '\0';
    return written;
}

// The volume name from a file name: no directory part (cut at the last '/' or
// ':'), without one trailing ".lha", ".lzh" or ".lzx" (any case), ':' and '/'
// replaced by '_', control characters dropped, spaces trimmed at both ends, cut
// at 30 characters; empty -> the device name. out has 31 bytes.
inline u32 archive_volume_name(const char* file_name, const char* device, char* out) {
    if (out == nullptr) {
        return 0;
    }
    out[0] = '\0';
    const char* name = file_name != nullptr ? file_name : "";
    u32 total = 0;
    while (name[total] != '\0') {
        ++total;
    }
    u32 start = 0;
    for (u32 i = 0; i < total; ++i) {
        if (name[i] == '/' || name[i] == ':') {
            start = i + 1;
        }
    }
    u32 end = total;
    if (end - start >= 4 && name[end - 4] == '.') {
        const char a = archive_names_detail::lower_ascii(name[end - 3]);
        const char b = archive_names_detail::lower_ascii(name[end - 2]);
        const char c = archive_names_detail::lower_ascii(name[end - 1]);
        const bool lha = a == 'l' && b == 'h' && c == 'a';
        const bool lzh = a == 'l' && b == 'z' && c == 'h';
        const bool lzx = a == 'l' && b == 'z' && c == 'x';
        if (lha || lzh || lzx) {
            end -= 4;
        }
    }
    u32 stored = 0;
    u32 trimmed = 0;
    for (u32 i = start; i < end; ++i) {
        const u8 byte = static_cast<u8>(name[i]);
        if (byte < 0x20u) {
            continue;
        }
        char c = static_cast<char>(byte);
        if (c == ':' || c == '/') {
            c = '_';
        }
        if (stored == 0 && c == ' ') {
            continue;
        }
        if (stored < archive_names_detail::kNameLimit) {
            out[stored] = c;
            ++stored;
            if (c != ' ') {
                trimmed = stored;
            }
        } else if (c != ' ') {
            trimmed = archive_names_detail::kNameLimit;
        }
    }
    if (trimmed != 0) {
        out[trimmed] = '\0';
        return trimmed;
    }
    const char* fallback = device != nullptr ? device : "";
    u32 length = 0;
    while (length < archive_names_detail::kNameLimit && fallback[length] != '\0') {
        out[length] = fallback[length];
        ++length;
    }
    out[length] = '\0';
    return length;
}

// A name of more than 30 characters shortened: the first 30 when number is 0;
// else the first (30 - digits - 1) characters, '~' and number (digits = its
// decimal digit count). out has 31 bytes.
inline void archive_short_name(const char* name, u32 length, u32 number, char* out) {
    if (out == nullptr) {
        return;
    }
    if (name == nullptr || length == 0) {
        out[0] = '\0';
        return;
    }
    constexpr u32 limit = archive_names_detail::kNameLimit;
    if (number == 0) {
        const u32 count = length < limit ? length : limit;
        for (u32 i = 0; i < count; ++i) {
            out[i] = name[i];
        }
        out[count] = '\0';
        return;
    }
    u32 digits = 0;
    for (u32 value = number; value != 0; value /= 10) {
        ++digits;
    }
    const u32 prefix = limit - digits - 1;
    const u32 count = length < prefix ? length : prefix;
    for (u32 i = 0; i < count; ++i) {
        out[i] = name[i];
    }
    char reversed[10]{};
    u32 digit_count = 0;
    for (u32 value = number; value != 0; value /= 10) {
        reversed[digit_count++] = static_cast<char>('0' + value % 10);
    }
    u32 at = count;
    out[at++] = '~';
    while (digit_count > 0) {
        out[at++] = reversed[--digit_count];
    }
    out[at] = '\0';
}

}
