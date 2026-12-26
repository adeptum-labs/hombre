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

#include "types.hpp"

namespace hombre {

// Read-only access to an Amiga OFS or FFS volume of 512 byte blocks, either a
// whole floppy image held in memory or a partition read block by block through
// a BlockSource at an offset on its device: big endian, a root block in the
// middle of the volume, and directories that are hash tables of header blocks
// chained through the header that follows in the same bucket. Every block
// number that is read is checked against the volume, every header checksum is
// verified, and every chain is bounded, so a damaged image gives an error and
// never a stray read or a walk that does not end. A caller reading through a
// block source keeps each block it still holds at the same time in its own
// buffer. Nothing is allocated and nothing is kept between calls.

enum class DiskFormat : u32 { Unknown, Dms, Adz, Adf };

// "DMS!" at the start is a DMS archive, 1f 8b 08 the gzip header of an ADZ
// one; 901120 (DD) or 1802240 (HD) bytes is a raw image.
inline DiskFormat detect_disk_format(const u8* data, usize bytes) {
    if (bytes >= 4 && data[0] == 'D' && data[1] == 'M' && data[2] == 'S' && data[3] == '!') {
        return DiskFormat::Dms;
    }
    if (bytes >= 3 && data[0] == 0x1F && data[1] == 0x8B && data[2] == 0x08) {
        return DiskFormat::Adz;
    }
    if (bytes == 901120 || bytes == 1802240) {
        return DiskFormat::Adf;
    }
    return DiskFormat::Unknown;
}

enum class FsError : u32 {
    Ok,
    ImageSize,      // not a DD or HD floppy image
    NotDos,         // the bootblock does not start with "DOS"
    UnsupportedFs,  // a DOS type this reader does not know
    BadChecksum,    // a header block fails its checksum
    BadBlock,       // a block number or a field of a block is out of range
    NotFound,
    NotFile,        // a read of something that is not a file
    NotDir,         // a path through, or a listing of, something that is not a directory
    Loop,           // a hash or extension chain that never ends
    NameTooLong,    // a path component of more than 30 characters
    Io,             // the block source failed to read or write
    ReadOnly,       // a write to a volume that cannot be written
    Exists,         // a name already taken in the directory
    DiskFull,       // no free block left
    NotEmpty,       // a delete of a directory that still has entries
    BadName,        // a name or comment that cannot be stored, or a change the root cannot take
};

inline const char* fs_error_name(FsError error) {
    switch (error) {
    case FsError::Ok: return "ok";
    case FsError::ImageSize: return "not a floppy image size";
    case FsError::NotDos: return "not a DOS disk";
    case FsError::UnsupportedFs: return "unsupported file system";
    case FsError::BadChecksum: return "bad block checksum";
    case FsError::BadBlock: return "bad block";
    case FsError::NotFound: return "not found";
    case FsError::NotFile: return "not a file";
    case FsError::NotDir: return "not a directory";
    case FsError::Loop: return "chain loops";
    case FsError::NameTooLong: return "name too long";
    case FsError::Io: return "i/o error";
    case FsError::ReadOnly: return "volume is read-only";
    case FsError::Exists: return "object exists";
    case FsError::DiskFull: return "disk full";
    case FsError::NotEmpty: return "directory not empty";
    case FsError::BadName: return "bad name";
    }
    return "unknown";
}

// The used blocks of a volume, once they are counted.
struct AdfUsage {
    bool known = false;
    u32 used = 0;
};

// A device the volume can be read from: a whole image held in memory leaves
// `source` unused, a partition is read through it.
struct BlockSource {
    void* ctx = nullptr;
    // Reads one 512-byte block, numbered from the start of the device; false on an I/O error.
    bool (*read)(void* ctx, u32 block, u8* out) = nullptr;
    // Writes one block; null on a read-only source.
    bool (*write)(void* ctx, u32 block, const u8* data) = nullptr;
    // Puts every block written so far on the medium; null when writes need no flush.
    bool (*flush)(void* ctx) = nullptr;
    // Where the count of used blocks is kept, shared by every mount of the
    // volume; null when it is counted each time.
    AdfUsage* usage = nullptr;
};

struct AdfVolume {
    const u8* image;       // non-null when the whole volume is held in memory
    BlockSource source;    // used instead when image is null
    u32 first_block;       // device block of the volume's block 0
    u32 block_count;       // blocks in the volume, counting block 0
    u32 reserved;          // blocks before the first a header may be in: 2 for floppies
    u32 root_block;
    u8 dos_type;           // the low byte of the DOS\x id
    bool ffs;
    // Names fold the Latin-1 letters as well as ASCII. Set for the INTL
    // types and for the directory cache types, which always do.
    bool intl;
    bool bootblock_checksum_ok;
    char name[32];
};

// Identifies a volume DOS serves: a drive, RAM:, the ROM fonts or a mounted
// archive. Wide enough that archives never run out of ids.
using VolumeId = u32;
inline constexpr VolumeId kNoVolume = ~VolumeId{0};

struct DirEntry {
    char name[32];
    bool is_dir;
    u32 size;
    u32 header_block;
    VolumeId volume;
};

using DirVisitor = void (*)(void* ctx, const DirEntry& entry);

namespace amiga_fs_detail {

inline constexpr u32 block_bytes = 512;
inline constexpr u32 block_longs = 128;
inline constexpr u32 hash_slots = 72;
inline constexpr u32 name_max = 30;

// Long indices; the trailing ones count back from the end of the block.
inline constexpr u32 l_type = 0;
inline constexpr u32 l_own = 1;
inline constexpr u32 l_count = 2;  // data pointers in this block
inline constexpr u32 l_table = 6;  // the 72 hash table longs of a directory
inline constexpr u32 l_last_pointer = block_longs - 51;  // data pointers run downwards from here
inline constexpr u32 l_size = block_longs - 47;
inline constexpr u32 l_name = block_longs - 20;  // length byte, then the name
inline constexpr u32 l_hash_next = block_longs - 4;
inline constexpr u32 l_parent = block_longs - 3;
inline constexpr u32 l_extension = block_longs - 2;
inline constexpr u32 l_sec_type = block_longs - 1;
// The root block's bitmap: the flag, -1 while the bitmap is valid, the
// first 25 bitmap block pointers and the first extension block of the rest.
inline constexpr u32 l_bm_flag = 78;
inline constexpr u32 l_bm_pages = 79;
inline constexpr u32 l_bm_ext = 104;
inline constexpr u32 bm_valid = 0xFFFFFFFFu;
inline constexpr u32 bm_pages_max = 25;
// A bitmap block is a checksum and 127 longs of bits, one bit a block from
// block `reserved` on, the lowest bit of each long first; a set bit is a free
// block.
inline constexpr u32 bm_longs = block_longs - 1;
inline constexpr u32 bm_span = bm_longs * 32;
// A bitmap extension block holds 127 more page pointers and the next
// extension block in its last long.
inline constexpr u32 bm_ext_pages = block_longs - 1;
// How many stretches the bitmap pages of a sound volume may lie in.
inline constexpr u32 bm_searches = 64;

inline constexpr u32 t_header = 2;
inline constexpr u32 t_data = 8;
inline constexpr u32 t_list = 16;
inline constexpr u32 st_root = 1;
inline constexpr u32 st_dir = 2;
inline constexpr u32 st_file = 0xFFFFFFFDu;  // -3

inline constexpr u32 ofs_header_bytes = 24;

inline u32 be32(const u8* p) {
    return (u32{p[0]} << 24) | (u32{p[1]} << 16) | (u32{p[2]} << 8) | u32{p[3]};
}

inline u32 long_at(const u8* block, u32 index) { return be32(block + index * 4); }

// The block, or null when the number is not one a header or data block can
// have: the blocks before `reserved` are the bootblock. An image is read
// straight from memory and leaves `buf` alone; a source fills `buf`.
inline const u8* block_at(const AdfVolume& v, u32 number, u8* buf) {
    if (number < v.reserved || number >= v.block_count) {
        return nullptr;
    }
    if (v.image != nullptr) {
        return v.image + (static_cast<usize>(v.first_block) + number) * block_bytes;
    }
    if (v.source.read == nullptr) {
        return nullptr;
    }
    return v.source.read(v.source.ctx, v.first_block + number, buf) ? buf : nullptr;
}

// The block, with the error set when it cannot be read: a number outside the
// volume is a bad block, a failed source read an i/o error.
inline const u8* block_at_checked(const AdfVolume& v, u32 number, u8* buf, FsError& error) {
    if (number < v.reserved || number >= v.block_count) {
        error = FsError::BadBlock;
        return nullptr;
    }
    const u8* block = block_at(v, number, buf);
    if (block == nullptr) {
        error = FsError::Io;
    }
    return block;
}

inline bool block_sums_to_zero(const u8* block) {
    u32 sum = 0;
    for (u32 i = 0; i < block_longs; ++i) {
        sum += long_at(block, i);
    }
    return sum == 0;
}

// The bootblock checksum adds with the carry brought round, over both
// blocks, with the stored sum counted as zero, and stores the complement.
inline bool bootblock_sum_ok(const u8* image) {
    u32 sum = 0;
    for (u32 i = 0; i < 2 * block_longs; ++i) {
        if (i == 1) {
            continue;
        }
        const u32 d = long_at(image, i);
        if (0xFFFFFFFFu - sum < d) {
            ++sum;
        }
        sum += d;
    }
    return ~sum == long_at(image, 1);
}

inline u8 fold(u8 c, bool intl) {
    if (c >= 'a' && c <= 'z') {
        return static_cast<u8>(c - 32);
    }
    if (intl && c >= 224 && c <= 254 && c != 247) {
        return static_cast<u8>(c - 32);
    }
    return c;
}

inline u32 hash_name(const u8* name, u32 length, bool intl) {
    u32 h = length;
    for (u32 i = 0; i < length; ++i) {
        h = (h * 13 + fold(name[i], intl)) & 0x7FF;
    }
    return h % hash_slots;
}

inline bool name_matches(const u8* block, const u8* name, u32 length, bool intl) {
    if (block[l_name * 4] != length) {
        return false;
    }
    for (u32 i = 0; i < length; ++i) {
        if (fold(block[l_name * 4 + 1 + i], intl) != fold(name[i], intl)) {
            return false;
        }
    }
    return true;
}

// A file, directory or root header: checksum, type and own block number.
// The secondary type is left to the caller.
inline const u8* load_header(const AdfVolume& v, u32 number, u8* buf, FsError& error) {
    const u8* block = block_at_checked(v, number, buf, error);
    if (block == nullptr) {
        return nullptr;
    }
    if (!block_sums_to_zero(block)) {
        error = FsError::BadChecksum;
        return nullptr;
    }
    // The root block leaves its own number out; every other header has it.
    if (long_at(block, l_type) != t_header || block[l_name * 4] > name_max ||
        (long_at(block, l_sec_type) != st_root && long_at(block, l_own) != number)) {
        error = FsError::BadBlock;
        return nullptr;
    }
    return block;
}

inline bool is_dir_type(u32 sec_type) { return sec_type == st_root || sec_type == st_dir; }

inline void fill_entry(const u8* header, u32 number, DirEntry& out) {
    const u32 length = header[l_name * 4];
    for (u32 i = 0; i < length; ++i) {
        out.name[i] = static_cast<char>(header[l_name * 4 + 1 + i]);
    }
    out.name[length] = '\0';
    out.is_dir = is_dir_type(long_at(header, l_sec_type));
    out.size = out.is_dir ? 0 : long_at(header, l_size);
    out.header_block = number;
    out.volume = 0;
}

// The directory header `dir` and a name: walks the bucket's chain. The chain
// can pass through at most every block of the disk.
inline FsError find_in_dir(const AdfVolume& v, const u8* dir, const u8* name, u32 length,
                           DirEntry& out) {
    u32 number = long_at(dir, l_table + hash_name(name, length, v.intl));
    u8 buf[block_bytes];
    for (u32 step = 0; number != 0; ++step) {
        if (step >= v.block_count) {
            return FsError::Loop;
        }
        FsError error = FsError::Ok;
        const u8* header = load_header(v, number, buf, error);
        if (header == nullptr) {
            return error;
        }
        if (name_matches(header, name, length, v.intl)) {
            fill_entry(header, number, out);
            return FsError::Ok;
        }
        number = long_at(header, l_hash_next);
    }
    return FsError::NotFound;
}

// The fields both mounts set from the bootblock, then the root header its
// root block holds.
inline FsError mount_root(AdfVolume& volume, const u8* boot) {
    if (boot[0] != 'D' || boot[1] != 'O' || boot[2] != 'S') {
        return FsError::NotDos;
    }
    // Bit 0 is FFS, bit 1 INTL, bit 2 the directory cache, which leaves the
    // hash table in place and adds blocks this reader does not look at. The
    // long name types (6 and 7) and anything above are not read.
    const u8 flags = boot[3];
    if (flags > 5) {
        return FsError::UnsupportedFs;
    }
    volume.dos_type = flags;
    volume.root_block = (volume.block_count - 1 + volume.reserved) / 2;
    volume.ffs = (flags & 1) != 0;
    volume.intl = (flags & 6) != 0;
    volume.name[0] = '\0';

    FsError error = FsError::Ok;
    u8 root_buf[block_bytes];
    const u8* root = load_header(volume, volume.root_block, root_buf, error);
    if (root == nullptr) {
        return error;
    }
    if (long_at(root, l_sec_type) != st_root || long_at(root, 3) != hash_slots) {
        return FsError::BadBlock;
    }
    DirEntry entry;
    fill_entry(root, volume.root_block, entry);
    u32 i = 0;
    for (; entry.name[i] != '\0'; ++i) {
        volume.name[i] = entry.name[i];
    }
    volume.name[i] = '\0';
    return FsError::Ok;
}

}

inline FsError adf_mount(const u8* image, usize bytes, AdfVolume& volume) {
    using namespace amiga_fs_detail;
    if (bytes != 901120 && bytes != 1802240) {
        return FsError::ImageSize;
    }
    volume.image = image;
    volume.source = BlockSource{};
    volume.first_block = 0;
    volume.block_count = static_cast<u32>(bytes / block_bytes);
    volume.reserved = 2;
    volume.bootblock_checksum_ok = bootblock_sum_ok(image);
    return mount_root(volume, image);
}

// Mounts a partition whose block 0 is at `first_block` on the device. The
// bootblock checksum is not checked, as a partition has no bootblock of its
// own.
inline FsError adf_mount_partition(const BlockSource& source, u32 first_block, u32 block_count,
                                   u32 reserved, AdfVolume& volume) {
    using namespace amiga_fs_detail;
    u8 boot[block_bytes];
    if (source.read == nullptr || !source.read(source.ctx, first_block, boot)) {
        return FsError::Io;
    }
    volume.image = nullptr;
    volume.source = source;
    volume.first_block = first_block;
    volume.block_count = block_count;
    volume.reserved = reserved;
    volume.bootblock_checksum_ok = false;
    return mount_root(volume, boot);
}

// Mounts a whole floppy read through a source, as adf_mount does an image:
// a DD or HD disk's size, with the bootblock checksum looked at.
inline FsError adf_mount_floppy(const BlockSource& source, u32 blocks, AdfVolume& volume) {
    using namespace amiga_fs_detail;
    if (blocks != 1760 && blocks != 3520) {
        return FsError::ImageSize;
    }
    u8 boot[2 * block_bytes];
    if (source.read == nullptr || !source.read(source.ctx, 0, boot) ||
        !source.read(source.ctx, 1, boot + block_bytes)) {
        return FsError::Io;
    }
    volume.image = nullptr;
    volume.source = source;
    volume.first_block = 0;
    volume.block_count = blocks;
    volume.reserved = 2;
    volume.bootblock_checksum_ok = bootblock_sum_ok(boot);
    return mount_root(volume, boot);
}

namespace amiga_fs_detail {

// Calls page(index, block number) for each page of the bitmap in turn, from
// the root and then the chain of extension blocks. False when the chain ends
// early or page says so.
template <typename Page>
bool for_each_bitmap_page(const AdfVolume& volume, u32 pages, Page page) {
    u8 buf[block_bytes];
    const u8* list = block_at(volume, volume.root_block, buf);
    if (list == nullptr) {
        return false;
    }
    const u32 first_extension = long_at(list, l_bm_ext);
    for (u32 i = 0; i < pages && i < bm_pages_max; ++i) {
        if (!page(i, long_at(list, l_bm_pages + i))) {
            return false;
        }
    }
    u32 extension = first_extension;
    for (u32 done = bm_pages_max; done < pages;) {
        list = extension == 0 ? nullptr : block_at(volume, extension, buf);
        if (list == nullptr) {
            return false;
        }
        for (u32 i = 0; i < bm_ext_pages && done < pages; ++i, ++done) {
            if (!page(done, long_at(list, i))) {
                return false;
            }
        }
        extension = long_at(list, block_longs - 1);
    }
    return true;
}

// The used blocks by the bitmap on the disk; false when it cannot be counted.
inline bool count_used_blocks(const AdfVolume& volume, u32& used) {
    const u32 blocks = volume.block_count - volume.reserved;
    const u32 pages = (blocks - 1) / bm_span + 1;
    u8 buf[block_bytes];
    const u8* root = block_at(volume, volume.root_block, buf);
    if (root == nullptr || long_at(root, l_bm_flag) != bm_valid) {
        return false;
    }
    used = 0;
    const bool counted = for_each_bitmap_page(volume, pages, [&](u32 index, u32 number) {
        const u8* page = block_at(volume, number, buf);
        if (page == nullptr) {
            return false;
        }
        const u32 covered = blocks - index * bm_span;
        const u32 count = covered < bm_span ? covered : bm_span;
        u32 free_bits = 0;
        for (u32 l = 0; l * 32 < count; ++l) {
            u32 word = long_at(page, 1 + l);
            const u32 bits = count - l * 32;
            if (bits < 32) {
                word &= (1u << bits) - 1;
            }
            // Counted by hand: the kernel has no libgcc for a popcount builtin.
            for (; word != 0; word &= word - 1) {
                ++free_bits;
            }
        }
        used += count - free_bits;
        return true;
    });
    if (!counted) {
        return false;
    }
    // The root and the bitmap pages are in use even when their own bits say
    // otherwise. Pages mostly follow each other, so the page that has the bits
    // of one has those of the next. Each other page is looked for from the
    // start of the chain, so on a damaged disk that has them all over the
    // search ends, and the bits are taken as they stand.
    u32 held = ~0u;
    u32 searches = bm_searches + pages / bm_span;
    const auto count_if_free = [&](u32 number) {
        if (number < volume.reserved || number >= volume.block_count) {
            return true;
        }
        const u32 bit = number - volume.reserved;
        if (bit / bm_span != held) {
            if (searches == 0) {
                return true;
            }
            --searches;
            held = ~0u;
            bool read = false;
            (void)for_each_bitmap_page(volume, pages, [&](u32 index, u32 at) {
                if (index != bit / bm_span) {
                    return true;
                }
                const u8* page = block_at(volume, at, buf);
                if (page != nullptr && page != buf) {
                    __builtin_memcpy(buf, page, block_bytes);
                }
                read = page != nullptr;
                return false;
            });
            if (!read) {
                return false;
            }
            held = bit / bm_span;
        }
        const u32 in_page = bit % bm_span;
        used += (long_at(buf, 1 + in_page / 32) >> (in_page % 32)) & 1;
        return true;
    };
    return count_if_free(volume.root_block) &&
           for_each_bitmap_page(volume, pages, [&](u32, u32 number) {
               return number == volume.root_block || count_if_free(number);
           });
}

}

// How many of the volume's blocks are in use, by the bitmap its root block
// names: every block from `reserved` to block_count - 1 has a bit, set while
// the block is free, and the root block and the bitmap pages themselves
// always count as used. A volume whose bitmap is not marked valid, or has
// pages that are not blocks of the volume, reports every block used.
//
// A large disk has tens of thousands of pages, so a source with a place for
// the count is read through once, and the writes keep the count right.
inline u32 adf_used_blocks(const AdfVolume& volume) {
    if (volume.block_count <= volume.reserved) {
        return 0;
    }
    const u32 blocks = volume.block_count - volume.reserved;
    AdfUsage* const usage = volume.image == nullptr ? volume.source.usage : nullptr;
    if (usage != nullptr && usage->known) {
        return usage->used < blocks ? usage->used : blocks;
    }
    u32 used = 0;
    if (!amiga_fs_detail::count_used_blocks(volume, used)) {
        used = blocks;
    }
    if (usage != nullptr) {
        *usage = AdfUsage{true, used};
    }
    return used;
}

// Looks a path up: components separated by '/', names compared without
// regard to case, an optional leading "Volume:" (any case, and empty is the
// volume itself), and "" for the root. Empty components are skipped.
inline FsError adf_find(const AdfVolume& volume, const char* path, DirEntry& out) {
    using namespace amiga_fs_detail;
    const u8* p = reinterpret_cast<const u8*>(path);

    // A colon before the first slash ends a volume name.
    u32 prefix = 0;
    while (p[prefix] != '\0' && p[prefix] != '/' && p[prefix] != ':') {
        ++prefix;
    }
    if (p[prefix] == ':') {
        if (prefix > name_max) {
            return FsError::NameTooLong;
        }
        const u8* volume_name = reinterpret_cast<const u8*>(volume.name);
        u32 length = 0;
        while (volume.name[length] != '\0') {
            ++length;
        }
        if (prefix != 0) {
            if (prefix != length) {
                return FsError::NotFound;
            }
            for (u32 i = 0; i < length; ++i) {
                if (fold(p[i], volume.intl) != fold(volume_name[i], volume.intl)) {
                    return FsError::NotFound;
                }
            }
        }
        p += prefix + 1;
    }

    FsError error = FsError::Ok;
    u8 root_buf[block_bytes];
    const u8* root = load_header(volume, volume.root_block, root_buf, error);
    if (root == nullptr) {
        return error;
    }
    fill_entry(root, volume.root_block, out);

    for (;;) {
        while (*p == '/') {
            ++p;
        }
        if (*p == '\0') {
            return FsError::Ok;
        }
        u32 length = 0;
        while (p[length] != '\0' && p[length] != '/') {
            ++length;
        }
        if (length > name_max) {
            return FsError::NameTooLong;
        }
        if (!out.is_dir) {
            return FsError::NotDir;
        }
        const u8* dir = load_header(volume, out.header_block, root_buf, error);
        if (dir == nullptr) {
            return error;
        }
        const FsError found = find_in_dir(volume, dir, p, length, out);
        if (found != FsError::Ok) {
            return found;
        }
        p += length;
    }
}

// Calls the visitor once for each entry of the directory at `path`, in hash
// table order. A bucket whose chain is damaged reports nothing from that
// bucket, but earlier buckets have been reported by then.
inline FsError adf_list(const AdfVolume& volume, const char* path, DirVisitor visitor, void* ctx) {
    using namespace amiga_fs_detail;
    DirEntry dir_entry;
    FsError error = adf_find(volume, path, dir_entry);
    if (error != FsError::Ok) {
        return error;
    }
    if (!dir_entry.is_dir) {
        return FsError::NotDir;
    }
    u8 dir_buf[block_bytes];
    const u8* dir = load_header(volume, dir_entry.header_block, dir_buf, error);
    if (dir == nullptr) {
        return error;
    }
    u8 chain_buf[block_bytes];
    for (u32 slot = 0; slot < hash_slots; ++slot) {
        const u32 first = long_at(dir, l_table + slot);
        // First walk the whole chain to see that it is sound, then report it.
        u32 count = 0;
        for (u32 number = first; number != 0;) {
            if (count >= volume.block_count) {
                return FsError::Loop;
            }
            const u8* header = load_header(volume, number, chain_buf, error);
            if (header == nullptr) {
                return error;
            }
            ++count;
            number = long_at(header, l_hash_next);
        }
        u32 number = first;
        for (u32 i = 0; i < count; ++i) {
            const u8* header = block_at_checked(volume, number, chain_buf, error);
            if (header == nullptr) {
                return error;
            }
            DirEntry entry;
            fill_entry(header, number, entry);
            if (visitor != nullptr) {
                visitor(ctx, entry);
            }
            number = long_at(header, l_hash_next);
        }
    }
    return FsError::Ok;
}

namespace amiga_fs_detail {

// A block that holds data pointers: the file header, or an extension block
// reached through the chain that starts there.
struct PointerBlocks {
    const u8* table;  // the block pointers are being read from
    u32 block;        // its number
    u32 header;       // the file header's number
    u32 hops;         // extension blocks moved over so far
    // Brent's cycle detection: the block remembered at a power of two hops.
    u32 mark;
    u32 power;
    u32 since_mark;
};

inline FsError start_pointer_blocks(PointerBlocks& w, const u8* header, u32 header_number) {
    if (long_at(header, l_count) > hash_slots) {
        return FsError::BadBlock;
    }
    w.table = header;
    w.block = header_number;
    w.header = header_number;
    w.hops = 0;
    w.mark = header_number;
    w.power = 1;
    w.since_mark = 0;
    return FsError::Ok;
}

// Moves to the next extension block of the file.
inline FsError next_pointer_block(const AdfVolume& v, PointerBlocks& w, u8* buf) {
    const u32 next = long_at(w.table, l_extension);
    if (next == 0) {
        return FsError::BadBlock;  // the file claims more data than it has pointers for
    }
    FsError error = FsError::Ok;
    const u8* block = block_at_checked(v, next, buf, error);
    if (block == nullptr) {
        return error;
    }
    if (!block_sums_to_zero(block)) {
        return FsError::BadChecksum;
    }
    if (long_at(block, l_type) != t_list || long_at(block, l_own) != next ||
        long_at(block, l_count) > hash_slots || long_at(block, l_parent) != w.header) {
        return FsError::BadBlock;
    }
    if (next == w.block || next == w.mark || ++w.hops > v.block_count) {
        return FsError::Loop;
    }
    w.table = block;
    w.block = next;
    if (++w.since_mark == w.power) {
        w.mark = next;
        w.power *= 2;
        w.since_mark = 0;
    }
    return FsError::Ok;
}

}

// Reads up to `capacity` bytes of a file from `offset`. `read` is the number
// of bytes stored, less than `capacity` only at the end of the file. The
// entry is looked at again, so a stale or damaged one is an error.
//
// An OFS data block must say it is a data block, or the read fails with
// BadBlock. Its checksum, its header key, its sequence number and its data
// size (at most 488) are only counted: real disks carry blocks that fail
// each of the first three on their own (a patched block, a file made of
// another file's tail, a copy that kept an old key) and still read right.
// `inconsistent`, when given, receives the number of blocks read that failed
// any of the four, so a caller can warn or refuse.
inline FsError adf_read(const AdfVolume& volume, const DirEntry& file, u32 offset, u8* out,
                        u32 capacity, u32& read, u32* inconsistent = nullptr) {
    using namespace amiga_fs_detail;
    read = 0;
    u32 suspect = 0;
    if (inconsistent != nullptr) {
        *inconsistent = 0;
    }
    FsError error = FsError::Ok;
    u8 header_buf[block_bytes];
    const u8* header = load_header(volume, file.header_block, header_buf, error);
    if (header == nullptr) {
        return error;
    }
    if (long_at(header, l_sec_type) != st_file) {
        return FsError::NotFile;
    }
    const u32 size = long_at(header, l_size);
    if (offset >= size || capacity == 0) {
        return FsError::Ok;
    }
    const u32 want = (size - offset < capacity) ? size - offset : capacity;
    const u32 data_offset = volume.ffs ? 0 : ofs_header_bytes;
    const u32 payload = volume.ffs ? block_bytes : block_bytes - ofs_header_bytes;

    PointerBlocks blocks;
    error = start_pointer_blocks(blocks, header, file.header_block);
    if (error != FsError::Ok) {
        return error;
    }
    const u32 first_block = offset / payload;
    for (u32 skip = first_block / hash_slots; skip > 0; --skip) {
        error = next_pointer_block(volume, blocks, header_buf);
        if (error != FsError::Ok) {
            return error;
        }
    }
    u32 slot = first_block % hash_slots;
    u32 skip_bytes = offset % payload;
    u32 index = first_block;  // the block's place in the file, from 0
    u32 done = 0;
    u8 data_buf[block_bytes];
    while (done < want) {
        if (slot == hash_slots) {
            error = next_pointer_block(volume, blocks, header_buf);
            if (error != FsError::Ok) {
                return error;
            }
            slot = 0;
        }
        if (slot >= long_at(blocks.table, l_count)) {
            return FsError::BadBlock;  // the size claims more data than the pointers cover
        }
        const u8* data =
            block_at_checked(volume, long_at(blocks.table, l_last_pointer - slot), data_buf, error);
        if (data == nullptr) {
            return error;
        }
        if (!volume.ffs) {
            // An OFS data block names its file, its place in it and how
            // much of it is data.
            if (long_at(data, l_type) != t_data) {
                return FsError::BadBlock;
            }
            if (!block_sums_to_zero(data) || long_at(data, l_own) != file.header_block ||
                long_at(data, 2) != index + 1 || long_at(data, 3) > payload) {
                ++suspect;
            }
        }
        u32 chunk = payload - skip_bytes;
        if (want - done < chunk) {
            chunk = want - done;
        }
        __builtin_memcpy(out + done, data + data_offset + skip_bytes, chunk);
        done += chunk;
        skip_bytes = 0;
        ++slot;
        ++index;
    }
    read = done;
    if (inconsistent != nullptr) {
        *inconsistent = suspect;
    }
    return FsError::Ok;
}

// The data blocks of an FFS file, the first `count` of them in file order,
// for a caller that writes the file's bytes in place. Refused for OFS, whose
// data blocks carry a header; for a file shorter than count blocks; and for a
// block out of the volume, given twice, or one of the file's own header and
// extension blocks, which an in-place write would destroy.
inline FsError adf_file_blocks(const AdfVolume& volume, u32 header_block, u64* out, u32 count) {
    using namespace amiga_fs_detail;
    if (!volume.ffs) {
        return FsError::UnsupportedFs;
    }
    FsError error = FsError::Ok;
    u8 buf[block_bytes];
    const u8* header = load_header(volume, header_block, buf, error);
    if (header == nullptr) {
        return error;
    }
    if (long_at(header, l_sec_type) != st_file) {
        return FsError::NotFile;
    }
    if (long_at(header, l_size) < u64{count} * block_bytes) {
        return FsError::BadBlock;
    }
    PointerBlocks blocks;
    error = start_pointer_blocks(blocks, header, header_block);
    if (error != FsError::Ok) {
        return error;
    }
    // The header and the extension blocks of a high density floppy's file.
    constexpr u32 kMaxTables = 3520 / hash_slots + 2;
    u32 tables[kMaxTables] = {header_block};
    u32 table_count = 1;
    for (u32 i = 0, slot = 0; i < count; ++i, ++slot) {
        if (slot == hash_slots) {
            error = next_pointer_block(volume, blocks, buf);
            if (error != FsError::Ok) {
                return error;
            }
            if (table_count == kMaxTables) {
                return FsError::BadBlock;
            }
            tables[table_count++] = blocks.block;
            slot = 0;
        }
        if (slot >= long_at(blocks.table, l_count)) {
            return FsError::BadBlock;
        }
        const u32 block = long_at(blocks.table, l_last_pointer - slot);
        if (block < volume.reserved || block >= volume.block_count ||
            block == volume.root_block) {
            return FsError::BadBlock;
        }
        out[i] = block;
    }
    // A few thousand blocks at most, looked at once per insert.
    for (u32 i = 0; i < count; ++i) {
        for (u32 t = 0; t < table_count; ++t) {
            if (out[i] == tables[t]) {
                return FsError::BadBlock;
            }
        }
        for (u32 j = i + 1; j < count; ++j) {
            if (out[i] == out[j]) {
                return FsError::BadBlock;
            }
        }
    }
    return FsError::Ok;
}

}
