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

#include "boot_info.hpp"
#include "types.hpp"

namespace hombre::boot_files {

// What the loaders keep of the boot partition's floppy images, and how a
// directory name becomes the name the kernel lists.
enum class Verdict : u8 {
    Accepted,
    NotDiskImage,
    Empty,
    TooLarge,
    TooMany,
    TooMuch,
};

inline const char* to_string(Verdict verdict) {
    switch (verdict) {
    case Verdict::Accepted:
        return "accepted";
    case Verdict::NotDiskImage:
        return "not an ADF or DMS";
    case Verdict::Empty:
        return "empty file";
    case Verdict::TooLarge:
        return "larger than 4 MiB";
    case Verdict::TooMany:
        return "more than 32 files";
    case Verdict::TooMuch:
        return "the files together exceed 56 MiB";
    }
    return "unknown";
}

inline constexpr u32 kMaxNameChars = sizeof(BootFile::name) - 1;
// The monitor lists a name in 32 bytes, so the loaders store names that fit
// that listing: what the browser shows is a name it can insert.
inline constexpr u32 kBrowserNameChars = 31;
static_assert(kBrowserNameChars < sizeof(BootFile::name));

inline u32 length(const char16_t* text) {
    u32 n = 0;
    while (text[n] != u'\0') {
        ++n;
    }
    return n;
}

inline char16_t upper_ascii(char16_t c) {
    return c >= u'a' && c <= u'z' ? static_cast<char16_t>(c - u'a' + u'A') : c;
}

// "disk.ADF" and "Disk.dms" are disk images; the extension decides, as it
// does in the monitor's browser.
inline bool has_disk_suffix(const char16_t* name) {
    const u32 n = length(name);
    if (n < 4 || name[n - 4] != u'.') {
        return false;
    }
    const char16_t a = upper_ascii(name[n - 3]);
    const char16_t b = upper_ascii(name[n - 2]);
    const char16_t c = upper_ascii(name[n - 1]);
    return (a == u'A' && b == u'D' && c == u'F') ||
           (a == u'D' && b == u'M' && c == u'S');
}

inline char ascii_char(char16_t c) {
    return c <= 0x7F ? static_cast<char>(c) : '?';
}

// Copies a UCS-2 name into the BootFile name field, non-ASCII characters as
// '?' and a name longer than max_chars cut before the extension so the
// loader's filter still tells what kind of file it is.
inline void name_from_ucs2(char (&out)[sizeof(BootFile::name)], const char16_t* name,
                           u32 max_chars = kMaxNameChars) {
    const u32 n = length(name);
    u32 keep = n;
    u32 tail = 0;
    if (n > max_chars) {
        for (u32 i = n; i > 0; --i) {
            if (name[i - 1] == u'.') {
                tail = n - (i - 1);
                break;
            }
        }
        if (tail > max_chars) {
            tail = 0;
        }
        keep = max_chars - tail;
    }
    u32 at = 0;
    for (u32 i = 0; i < keep; ++i) {
        out[at++] = ascii_char(name[i]);
    }
    for (u32 i = n - tail; i < n; ++i) {
        out[at++] = ascii_char(name[i]);
    }
    out[at] = '\0';
}

struct Limit {
    u32 count = 0;
    u64 bytes = 0;
};

inline Verdict check(const Limit& used, u64 file_bytes) {
    if (file_bytes == 0) {
        return Verdict::Empty;
    }
    if (file_bytes > kBootFileMaxBytes) {
        return Verdict::TooLarge;
    }
    if (used.count >= kBootFileMaxCount) {
        return Verdict::TooMany;
    }
    if (used.bytes + file_bytes > kBootFilesMaxBytes) {
        return Verdict::TooMuch;
    }
    return Verdict::Accepted;
}

inline Verdict check(const Limit& used, const char16_t* name, u64 file_bytes) {
    if (!has_disk_suffix(name)) {
        return Verdict::NotDiskImage;
    }
    return check(used, file_bytes);
}

inline void take(Limit& used, u64 file_bytes) {
    ++used.count;
    used.bytes += file_bytes;
}

}