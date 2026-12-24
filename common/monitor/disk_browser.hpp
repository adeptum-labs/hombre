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

#include "../amiga_fs.hpp"
#include "../boot_files.hpp"
#include "../fat32_reader.hpp"
#include "../types.hpp"
#include "monitor_request.hpp"
#include "monitor_snapshot.hpp"

// The monitor's disk browser: the directory listings it shows and the paths
// its requests carry. Header only, so the host tests and the kernel share it.

namespace hombre {

inline constexpr u32 kDiskPartitionBytes = 32;
inline constexpr u32 kDiskPathBytes = sizeof(MonitorListing::path);

// The outcome of a FAT directory listing; Truncated is a listing the view
// cannot hold whole but may still show.
enum class FatDirStatus : u8 {
    Ok,
    NotFound,
    NotADirectory,
    ReadError,
    Truncated,
};

namespace disk_browser_detail {

inline char fold_ascii(char c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

// Names are compared without regard to ASCII case, as AmigaDOS compares
// device names and as the listing's order asks.
inline bool same_name(const char* a, const char* b) {
    while (*a != '\0' && fold_ascii(*a) == fold_ascii(*b)) {
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

inline bool has_disk_suffix(const char* name) {
    u32 length = 0;
    while (name[length] != '\0') {
        ++length;
    }
    if (length < 4 || name[length - 4] != '.') {
        return false;
    }
    const char* suffix = name + length - 3;
    return same_name(suffix, "adf") || same_name(suffix, "adz") || same_name(suffix, "dms");
}

// .lha, .lzh and .lzx, whatever the case: the files the browser offers for a
// mount. The content decides at the mount; this only chooses what to list.
inline bool has_archive_suffix(const char* name) {
    u32 length = 0;
    while (name[length] != '\0') {
        ++length;
    }
    if (length < 4 || name[length - 4] != '.') {
        return false;
    }
    const char* suffix = name + length - 3;
    return same_name(suffix, "lha") || same_name(suffix, "lzh") || same_name(suffix, "lzx");
}

inline bool has_archive_suffix(const char16_t* name) {
    char text[5]{};
    u32 length = 0;
    while (name[length] != u'\0') {
        ++length;
    }
    if (length < 4 || name[length - 4] != u'.') {
        return false;
    }
    for (u32 i = 0; i < 3; ++i) {
        const char16_t c = name[length - 3 + i];
        if (c > 0x7E) {
            return false;
        }
        text[i + 1] = static_cast<char>(c);
    }
    text[0] = '.';
    return has_archive_suffix(text);
}

inline void copy_name(char (&out)[sizeof(MonitorEntry::name)], const char* name) {
    u32 i = 0;
    for (; name[i] != '\0' && i + 1 < sizeof out; ++i) {
        out[i] = name[i];
    }
    out[i] = '\0';
}

inline bool entry_before(const MonitorEntry& a, const MonitorEntry& b) {
    if (a.is_dir != b.is_dir) {
        return a.is_dir;
    }
    for (u32 i = 0;; ++i) {
        const char fa = fold_ascii(a.name[i]);
        const char fb = fold_ascii(b.name[i]);
        if (fa != fb || fa == '\0') {
            return fa < fb;
        }
    }
}

// Keeps the entries the listing has room for, in order, so a directory with
// more entries than that still lists its first ones rather than those the
// file system happened to visit first.
inline void add_entry(MonitorListing& listing, const MonitorEntry& entry, bool& truncated) {
    u32 at = 0;
    while (at < listing.count && !entry_before(entry, listing.entries[at])) {
        ++at;
    }
    if (at >= MonitorSnapshot::kMaxEntries) {
        truncated = true;
        return;
    }
    const u32 last = listing.count < MonitorSnapshot::kMaxEntries
                         ? listing.count
                         : MonitorSnapshot::kMaxEntries - 1;
    for (u32 i = last; i > at; --i) {
        listing.entries[i] = listing.entries[i - 1];
    }
    listing.entries[at] = entry;
    if (listing.count < MonitorSnapshot::kMaxEntries) {
        ++listing.count;
    } else {
        truncated = true;
    }
}

inline void add_name(MonitorListing& listing, const char* name, bool is_dir, bool& truncated) {
    MonitorEntry entry;
    copy_name(entry.name, name);
    entry.is_dir = is_dir;
    add_entry(listing, entry, truncated);
}

// Puts a name ahead of the sorted entries, where the boot partition's own
// directory belongs.
inline void add_first(MonitorListing& listing, const char* name, bool is_dir,
                      bool& truncated) {
    if (listing.count == MonitorSnapshot::kMaxEntries) {
        truncated = true;
        return;
    }
    for (u32 i = listing.count; i > 0; --i) {
        listing.entries[i] = listing.entries[i - 1];
    }
    copy_name(listing.entries[0].name, name);
    listing.entries[0].is_dir = is_dir;
    ++listing.count;
}

static_assert(boot_files::kBrowserNameChars < sizeof(MonitorEntry::name));

// A directory name as the listing shows it: ASCII, at most
// kBrowserNameChars long, with the extension kept when the name is cut.
inline void fat_display_name(const char16_t* name,
                             char (&out)[boot_files::kBrowserNameChars + 1]) {
    char text[sizeof(BootFile::name)];
    boot_files::name_from_ucs2(text, name, boot_files::kBrowserNameChars);
    u32 i = 0;
    for (; i + 1 < sizeof out && text[i] != '\0'; ++i) {
        out[i] = text[i];
    }
    out[i] = '\0';
}

// What one FAT listing works out: the names it has shown so far, to keep
// the browser names unique in directory order, and either the listing to
// fill or the display name to find.
struct FatListContext {
    MonitorListing* listing = nullptr;
    const char* wanted = nullptr;
    Fat32File wanted_file{};
    bool found = false;
    bool truncated = false;
    MonitorFilter filter = MonitorFilter::Images;
    u32 taken_count = 0;
    char taken[MonitorSnapshot::kMaxEntries][boot_files::kBrowserNameChars + 1]{};
};

inline void add_fat_name(FatListContext& context, const char16_t* name, const Fat32File& file) {
    char display[boot_files::kBrowserNameChars + 1];
    fat_display_name(name, display);
    if (context.taken_count < MonitorSnapshot::kMaxEntries) {
        boot_files::make_unique_name(display, context.taken, context.taken_count);
        u32 i = 0;
        for (; display[i] != '\0'; ++i) {
            context.taken[context.taken_count][i] = display[i];
        }
        context.taken[context.taken_count][i] = '\0';
        ++context.taken_count;
    }
    if (context.wanted != nullptr) {
        if (same_name(context.wanted, display)) {
            context.found = true;
            context.wanted_file = file;
        }
        return;
    }
    add_name(*context.listing, display, (file.attributes & 0x10) != 0, context.truncated);
}

// A directory goes to the listing as it is; a file only when it is a disk
// image the monitor can insert: an ADF, ADZ or DMS of one byte to four MiB.
inline void list_fat_entry(void* ctx, const char16_t* name, const Fat32File& file) {
    FatListContext& context = *static_cast<FatListContext*>(ctx);
    if ((file.attributes & 0x10) == 0) {
        if (context.filter == MonitorFilter::Archives) {
            // An archive of any size, empty ones too: the mount says what it is.
            if (!has_archive_suffix(name)) {
                return;
            }
        } else if (!boot_files::has_disk_suffix(name) || file.size == 0 ||
                   file.size > kBootFileMaxBytes) {
            return;
        }
    }
    add_fat_name(context, name, file);
}

inline void fat_listing_error(MonitorListing& listing, const char* text) {
    listing.count = 0;
    listing.truncated = false;
    u32 i = 0;
    for (; text[i] != '\0' && i + 1 < sizeof listing.error; ++i) {
        listing.error[i] = text[i];
    }
    listing.error[i] = '\0';
}

// Makes a context ready to find `wanted` in one directory listing.
inline void reset_fat_find(FatListContext& context, const char* wanted) {
    context.listing = nullptr;
    context.wanted = wanted;
    context.wanted_file = Fat32File{};
    context.found = false;
    context.truncated = false;
    context.taken_count = 0;
}

// Finds an entry the listing leaves out, by its display name before it is
// made unique: a file that is no disk image, named as a directory.
struct FatAnyFind {
    const char* wanted;
    bool found;
    Fat32File file;
};

inline void find_any_fat_entry(void* ctx, const char16_t* name, const Fat32File& file) {
    FatAnyFind& find = *static_cast<FatAnyFind*>(ctx);
    char display[boot_files::kBrowserNameChars + 1];
    fat_display_name(name, display);
    if (!find.found && same_name(find.wanted, display)) {
        find.found = true;
        find.file = file;
    }
}

// Resolves a browser path to the FAT directory it names. Each component is
// a name as the listing of the directory before it shows it, so a drawer
// whose name was cut, made unique or had characters replaced is found by
// the name the browser showed. Leading, trailing and repeated slashes are
// ignored, and an empty path names the root. `scratch` is used for the
// listing rules.
inline FatDirStatus fat_directory(Fat32Reader& reader, const char* path, Fat32File& dir,
                                  FatListContext& scratch,
                                  MonitorFilter filter = MonitorFilter::Images) {
    Fat32File current;
    current.attributes = 0x10;
    const char* p = path;
    while (*p == '/') {
        ++p;
    }
    while (*p != '\0') {
        char component[kDiskPathBytes];
        u32 length = 0;
        while (p[length] != '\0' && p[length] != '/') {
            if (length + 1 >= sizeof component) {
                return FatDirStatus::NotFound;
            }
            component[length] = p[length];
            ++length;
        }
        component[length] = '\0';
        reset_fat_find(scratch, component);
        scratch.filter = filter;
        if (reader.list_dir(current, &list_fat_entry, &scratch) != Fat32Error::Ok) {
            return FatDirStatus::ReadError;
        }
        if (scratch.found) {
            current = scratch.wanted_file;
        } else {
            FatAnyFind any{component, false, Fat32File{}};
            if (reader.list_dir(current, &find_any_fat_entry, &any) != Fat32Error::Ok) {
                return FatDirStatus::ReadError;
            }
            if (!any.found) {
                return FatDirStatus::NotFound;
            }
            current = any.file;
        }
        if ((current.attributes & 0x10) == 0) {
            return FatDirStatus::NotADirectory;
        }
        p += length;
        while (*p == '/') {
            ++p;
        }
    }
    dir = current;
    return FatDirStatus::Ok;
}

}

// "DH0:Disks/x.adf" gives partition "DH0" and path "Disks/x.adf"; false
// when the path names no partition.
inline bool disk_browser_split(const char* path, char (&partition)[kDiskPartitionBytes],
                               char (&rest)[kDiskPathBytes]) {
    partition[0] = '\0';
    rest[0] = '\0';
    u32 colon = 0;
    while (path[colon] != '\0' && path[colon] != ':' && path[colon] != '/') {
        ++colon;
    }
    if (colon == 0 || path[colon] != ':') {
        return false;
    }
    u32 i = 0;
    for (; i < colon; ++i) {
        if (i + 1 >= kDiskPartitionBytes) {
            return false;
        }
        partition[i] = path[i];
    }
    partition[i] = '\0';
    const char* p = path + colon + 1;
    while (*p == '/') {
        ++p;
    }
    u32 n = 0;
    for (; p[n] != '\0' && n + 1 < kDiskPathBytes; ++n) {
        rest[n] = p[n];
    }
    rest[n] = '\0';
    return true;
}

// "Games/Sub/x.adf" gives directory "Games/Sub" and name "x.adf"; a path
// without a slash names a file of the root, whose directory is "". False
// for an empty name, as a path that ends in a slash has.
inline bool disk_browser_split_leaf(const char* path, char (&dir)[kDiskPathBytes],
                                    char (&name)[kDiskPathBytes]) {
    dir[0] = '\0';
    name[0] = '\0';
    u32 length = 0;
    u32 slash = ~0u;
    for (; path[length] != '\0'; ++length) {
        if (path[length] == '/') {
            slash = length;
        }
    }
    const u32 name_at = slash == ~0u ? 0 : slash + 1;
    if (name_at == length || length >= kDiskPathBytes) {
        return false;
    }
    const u32 dir_length = slash == ~0u ? 0 : slash;
    for (u32 i = 0; i < dir_length; ++i) {
        dir[i] = path[i];
    }
    dir[dir_length] = '\0';
    u32 n = 0;
    for (; path[name_at + n] != '\0'; ++n) {
        name[n] = path[name_at + n];
    }
    name[n] = '\0';
    return true;
}

// A file no floppy drive takes, whatever its name's case: HOMBRE.CFG holds
// the WiFi key, which no Amiga program may read through a disk image.
inline bool disk_browser_refuses(const char* name) {
    return disk_browser_detail::same_name(name, "HOMBRE.CFG");
}

// The partition's device names, without their colons, as directories
// "DH0:" and on. With has_boot, "BOOT:" comes first.
inline void disk_browser_list_partitions(const char* const* devices, u32 count,
                                         MonitorListing& listing, bool has_boot = false) {
    listing = MonitorListing{};
    bool truncated = false;
    for (u32 i = 0; i < count; ++i) {
        const char* device = devices[i];
        if (device == nullptr || device[0] == '\0') {
            continue;
        }
        char name[sizeof(MonitorEntry::name)];
        u32 n = 0;
        // One byte stays for the colon, one for the terminator.
        for (; device[n] != '\0' && n + 2 < sizeof name; ++n) {
            name[n] = device[n];
        }
        name[n++] = ':';
        name[n] = '\0';
        disk_browser_detail::add_name(listing, name, true, truncated);
    }
    if (has_boot) {
        disk_browser_detail::add_first(listing, "BOOT:", true, truncated);
    }
    listing.truncated = truncated;
}

// Lists the floppy images the loader read from the boot partition.
inline void disk_browser_list_boot_files(const BootFile* files, u32 count, const char* path,
                                         MonitorListing& listing) {
    listing = MonitorListing{};
    u32 n = 0;
    for (; path[n] != '\0' && n + 1 < sizeof listing.path; ++n) {
        listing.path[n] = path[n];
    }
    listing.path[n] = '\0';
    bool truncated = false;
    for (u32 i = 0; files != nullptr && i < count; ++i) {
        disk_browser_detail::add_name(listing, files[i].name, false, truncated);
    }
    listing.truncated = truncated;
}

// The image a listing entry names, compared without regard to case.
inline const BootFile* disk_browser_find_boot_file(const BootFile* files, u32 count,
                                                   const char* name) {
    for (u32 i = 0; files != nullptr && i < count; ++i) {
        if (disk_browser_detail::same_name(files[i].name, name)) {
            return &files[i];
        }
    }
    return nullptr;
}

// Lists the directory path in volume: its directories and the files whose
// name ends in .adf, .adz or .dms, directories first and otherwise by name
// without regard to case.
inline void disk_browser_list_directory(const AdfVolume& volume, const char* path,
                                        MonitorListing& listing,
                                        MonitorFilter filter = MonitorFilter::Images) {
    listing = MonitorListing{};
    u32 n = 0;
    for (; path[n] != '\0' && n + 1 < sizeof listing.path; ++n) {
        listing.path[n] = path[n];
    }
    listing.path[n] = '\0';

    struct Context {
        MonitorListing* listing;
        bool truncated;
        MonitorFilter filter;
    } context{&listing, false, filter};

    const auto visit = [](void* ctx, const DirEntry& entry) {
        Context& c = *static_cast<Context*>(ctx);
        if (entry.is_dir || (c.filter == MonitorFilter::Archives
                                 ? disk_browser_detail::has_archive_suffix(entry.name)
                                 : disk_browser_detail::has_disk_suffix(entry.name))) {
            disk_browser_detail::add_name(*c.listing, entry.name, entry.is_dir, c.truncated);
        }
    };
    const FsError error = adf_list(volume, path, visit, &context);
    if (error != FsError::Ok) {
        listing.count = 0;
        listing.truncated = false;
        u32 i = 0;
        for (const char* text = fs_error_name(error); text[i] != '\0' && i + 1 < sizeof listing.error;
             ++i) {
            listing.error[i] = text[i];
        }
        listing.error[i] = '\0';
        return;
    }
    listing.truncated = context.truncated;
}

// Lists the directory path on a FAT volume: its directories and the ADF and
// DMS files of one byte to four MiB, directories first and otherwise by
// name without regard to case. A long name becomes the browser's 31
// character form and the names are made unique in directory order.
inline FatDirStatus disk_browser_list_fat_directory(Fat32Reader& reader, const char* path,
                                                    MonitorListing& listing,
                                                    MonitorFilter filter = MonitorFilter::Images) {
    using namespace disk_browser_detail;
    listing = MonitorListing{};
    u32 n = 0;
    for (; path[n] != '\0' && n + 1 < sizeof listing.path; ++n) {
        listing.path[n] = path[n];
    }
    listing.path[n] = '\0';

    Fat32File dir;
    FatListContext context;
    const FatDirStatus status = fat_directory(reader, path, dir, context, filter);
    if (status != FatDirStatus::Ok) {
        fat_listing_error(listing, status == FatDirStatus::NotFound  ? "not found"
                                  : status == FatDirStatus::NotADirectory ? "not a directory"
                                                                          : "i/o error");
        return status;
    }
    reset_fat_find(context, nullptr);
    context.filter = filter;
    context.listing = &listing;
    const Fat32Error error = reader.list_dir(dir, &list_fat_entry, &context);
    if (error != Fat32Error::Ok) {
        fat_listing_error(listing, to_string(error));
        return FatDirStatus::ReadError;
    }
    listing.truncated = context.truncated;
    return context.truncated ? FatDirStatus::Truncated : FatDirStatus::Ok;
}

// Finds the FAT entry a listing line of path names. The listing rules are
// run again, for each drawer on the path too, so a name the 31 character
// form or the uniqueness suffix changed resolves to the entry it was made
// from.
inline bool disk_browser_find_fat_file(Fat32Reader& reader, const char* dir_path,
                                       const char* display_name, Fat32File& out,
                                       MonitorFilter filter = MonitorFilter::Images) {
    using namespace disk_browser_detail;
    if (disk_browser_refuses(display_name)) {
        return false;
    }
    Fat32File dir;
    FatListContext context;
    if (fat_directory(reader, dir_path, dir, context, filter) != FatDirStatus::Ok) {
        return false;
    }
    reset_fat_find(context, display_name);
    context.filter = filter;
    if (reader.list_dir(dir, &list_fat_entry, &context) != Fat32Error::Ok) {
        return false;
    }
    if (!context.found) {
        return false;
    }
    out = context.wanted_file;
    return true;
}

}
