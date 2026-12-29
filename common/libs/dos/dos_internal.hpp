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

// What the files of dos.library share: the natives' struct, the
// helpers and values more than one of them uses, and the gated
// functions' definitions.

#include "command_failure.hpp"
#include "dos.hpp"
#include "hunk.hpp"

#include "../../amiga_fs_write.hpp"
#include "../../con_spec.hpp"
#include "../../dos_pattern.hpp"
#include "../graphics/lock_set.hpp"

#include <algorithm>
#include <vector>

namespace hombre {

using m68k::CpuState;
using m68k::ExitReason;
using m68k::GuestMemory;
using m68k::Machine;
using native::Bus;
using native::LogLine;
using namespace ndk;

namespace dos_detail {

inline constexpr u32 kConsoleOut = 1;

// A handle BPTR carries the low two bits of the slot generation in its top
// two bits, which the shift of BADDR drops: a program that reads the
// FileHandle through the BPTR finds it.
inline constexpr u32 kHandleBptrMask = 0x003FFFFF;
inline constexpr u32 kHandleGenerationShift = 30;
inline constexpr u32 kHandleGenerationMask = 3;
inline constexpr u32 kPathNodeBytes = 8;            // a node of cli_CommandDir
inline constexpr u32 kMaxName = 256;                // bytes of a guest name dos reads, NUL included

inline constexpr u32 kChunk = 128;
inline constexpr u32 kMaxComponent = 30;
inline constexpr u32 kFaultText = 256;
inline constexpr u32 kFailLevel = 10;
inline constexpr u32 kMaxVars = 1u << 16;  // nodes a walk of pr_LocalVars visits at most

inline constexpr u8 SIGB_DOS = 8;

inline constexpr char kProcessName[] = "Hombre Shell";
inline constexpr char kPrompt[] = "%N.%S> ";

constexpr u32 align4(u32 v) {
    return (v + 3) & ~3u;
}

// Where dos's structures sit in its block of guest memory.
inline constexpr u32 kRootAt = 0;
inline constexpr u32 kInfoAt = kRootAt + rn_SIZEOF;
inline constexpr u32 kTaskArrayAt = align4(kInfoAt + di_SIZEOF);
// The first block of CLI numbers: entry 0 is how many it holds, entry n the
// port of CLI n. Its node on rn_CliList follows it.
inline constexpr u32 kTaskArrayEntries = Dos::kClisPerBlock + 1;
// A CliProcList: a MinNode, cpl_First and cpl_Array.
inline constexpr u32 kCliNodeFirst = 8;
inline constexpr u32 kCliNodeArray = 12;
inline constexpr u32 kCliNodeBytes = 16;
inline constexpr u32 kCliNodeAt = kTaskArrayAt + kTaskArrayEntries * 4;
// Per drive a volume node with its name (a BSTR of up to 30 characters),
// a device node with its device name (the same), and a file system port.
inline constexpr u32 kVolumeAt = kCliNodeAt + kCliNodeBytes;
inline constexpr u32 kVolumeBytes = DosList_SIZEOF + 32;
inline constexpr u32 kRamVolumeAt = kVolumeAt + Dos::kMaxDrives * kVolumeBytes;
inline constexpr u32 kRamVolumeNameAt = kRamVolumeAt + DosList_SIZEOF;  // "Ram Disk" BSTR
inline constexpr u32 kDeviceAt = kRamVolumeNameAt + 12;
inline constexpr u32 kDeviceBytes = DosList_SIZEOF + 32;
inline constexpr u32 kRamDeviceAt = kDeviceAt + Dos::kMaxDrives * kDeviceBytes;
inline constexpr u32 kRamDeviceNameAt = kRamDeviceAt + DosList_SIZEOF;  // "RAM" BSTR
// Per drive a FileSysStartupMsg followed by its DosEnvec. The floppy drives
// name trackdisk.device and the partitions scsi.device, each as a BSTR, and
// their own unit.
inline constexpr char kStartupDevice[] = "scsi.device";
inline constexpr u32 kStartupAt = kRamDeviceNameAt + 8;
inline constexpr u32 kStartupBytes = FileSysStartupMsg_SIZEOF + envec::longs * 4;
inline constexpr u32 kStartupDeviceAt = kStartupAt + Dos::kMaxDrives * kStartupBytes;
inline constexpr char kFloppyDevice[] = "trackdisk.device";
inline constexpr u32 kFloppyDeviceAt =
    kStartupDeviceAt + align4(sizeof kStartupDevice + 1);
inline constexpr u32 kPortAt = kFloppyDeviceAt + align4(sizeof kFloppyDevice + 1);
inline constexpr u32 kPortBytes = align4(MP_SIZE);
inline constexpr u32 kRamPortAt = kPortAt + Dos::kMaxDrives * kPortBytes;
inline constexpr u32 kProcessAt = align4(kRamPortAt + MP_SIZE);
inline constexpr u32 kProcessNameAt = kProcessAt + pr_SIZEOF;
inline constexpr u32 kCliAt = align4(kProcessNameAt + sizeof kProcessName);

// The messages Fault and PrintFault give, in Hombre's own words.
struct FaultText {
    u32 code;
    const char* text;
};

inline constexpr FaultText kFaults[] = {
    {ERROR_NO_FREE_STORE, "out of memory"},
    {ERROR_TASK_TABLE_FULL, "no room for another process"},
    {ERROR_BAD_TEMPLATE, "malformed template"},
    {ERROR_BAD_NUMBER, "not a valid number"},
    {ERROR_REQUIRED_ARG_MISSING, "mandatory argument not given"},
    {ERROR_KEY_NEEDS_ARG, "keyword given without its value"},
    {ERROR_TOO_MANY_ARGS, "wrong number of arguments"},
    {ERROR_UNMATCHED_QUOTES, "quote left open"},
    {ERROR_LINE_TOO_LONG, "command line too long or malformed"},
    {ERROR_FILE_NOT_OBJECT, "not a loadable program"},
    {ERROR_INVALID_RESIDENT_LIBRARY, "resident library is unusable"},
    {ERROR_NO_DEFAULT_DIR, "no current directory"},
    {ERROR_OBJECT_IN_USE, "busy, in use elsewhere"},
    {ERROR_OBJECT_EXISTS, "name already taken"},
    {ERROR_DIR_NOT_FOUND, "no such directory"},
    {ERROR_OBJECT_NOT_FOUND, "no such file or directory"},
    {ERROR_BAD_STREAM_NAME, "bad console window specification"},
    {ERROR_OBJECT_TOO_LARGE, "exceeds the size limit"},
    {ERROR_ACTION_NOT_KNOWN, "operation not supported here"},
    {ERROR_INVALID_COMPONENT_NAME, "bad name in path"},
    {ERROR_INVALID_LOCK, "not a valid lock or handle"},
    {ERROR_OBJECT_WRONG_TYPE, "file or directory of the wrong kind"},
    {ERROR_DISK_NOT_VALIDATED, "volume needs validating"},
    {ERROR_DISK_WRITE_PROTECTED, "volume is read-only"},
    {ERROR_RENAME_ACROSS_DEVICES, "cannot rename onto another volume"},
    {ERROR_DIRECTORY_NOT_EMPTY, "directory still has entries"},
    {ERROR_TOO_MANY_LEVELS, "path nests too deep"},
    {ERROR_DEVICE_NOT_MOUNTED, "no such device or volume"},
    {ERROR_SEEK_ERROR, "position outside the file"},
    {ERROR_COMMENT_TOO_BIG, "comment exceeds its limit"},
    {ERROR_DISK_FULL, "no space left on the volume"},
    {ERROR_DELETE_PROTECTED, "deleting not allowed"},
    {ERROR_WRITE_PROTECTED, "writing not allowed"},
    {ERROR_READ_PROTECTED, "reading not allowed"},
    {ERROR_NOT_A_DOS_DISK, "volume format not recognised"},
    {ERROR_NO_DISK, "drive is empty"},
    {ERROR_NO_MORE_ENTRIES, "end of the directory"},
    {ERROR_IS_SOFT_LINK, "name is a soft link"},
    {ERROR_OBJECT_LINKED, "name has hard links"},
    {ERROR_BAD_HUNK, "program file is corrupt"},
    {ERROR_NOT_IMPLEMENTED, "operation not available"},
    {ERROR_RECORD_NOT_LOCKED, "record was not locked"},
    {ERROR_LOCK_COLLISION, "record locked by another"},
    {ERROR_LOCK_TIMEOUT, "gave up waiting for a record lock"},
    {ERROR_UNLOCK_ERROR, "record unlock failed"},
    {ERROR_BUFFER_OVERFLOW, "data does not fit the buffer"},
    {ERROR_BREAK, "interrupted"},
    {ERROR_NOT_EXECUTABLE, "not marked executable"},
};

// As names compare: ASCII and Latin-1 letters, as the pattern matcher and
// the file systems fold them.
inline char upper(char c) {
    return static_cast<char>(detail::dos_to_upper(static_cast<u8>(c)));
}

// Compares count bytes of a with the NUL-terminated b, without regard to case.
inline bool same_name(const char* a, u32 count, const char* b) {
    for (u32 i = 0; i < count; ++i) {
        if (b[i] == '\0' || upper(a[i]) != upper(b[i])) {
            return false;
        }
    }
    return b[count] == '\0';
}

inline u32 length_of(const char* s) {
    u32 n = 0;
    while (s[n] != '\0') {
        ++n;
    }
    return n;
}

inline void copy_cstr(char* dst, const char* src, u32 capacity) {
    u32 i = 0;
    for (; i + 1 < capacity && src[i] != '\0'; ++i) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

inline u32 copy_fault_message(u32 code, char* out, u32 size) {
    if (out == nullptr || size == 0) {
        return 0;
    }
    if (code == 0) {
        out[0] = '\0';
        return 0;
    }
    const char* message = nullptr;
    for (const FaultText& f : kFaults) {
        if (f.code == code) {
            message = f.text;
        }
    }
    u32 n = 0;
    auto add = [&](char c) {
        if (n + 1 < size) {
            out[n++] = c;
        }
    };
    if (message != nullptr) {
        for (const char* p = message; *p != '\0'; ++p) {
            add(*p);
        }
    } else {
        char digits[12];
        const bool negative = (code & 0x80000000) != 0;
        format_u64(digits, sizeof digits, negative ? 0u - code : code, 10);
        for (const char* p = "Error "; *p != '\0'; ++p) {
            add(*p);
        }
        if (negative) {
            add('-');
        }
        for (const char* p = digits; *p != '\0'; ++p) {
            add(*p);
        }
    }
    out[n] = '\0';
    return n;
}

inline bool format_volume_path(const char* vol_name, const char* path, char* out, u32 size) {
    if (out == nullptr || size == 0) {
        return false;
    }
    const u32 vol_len = length_of(vol_name);
    const u32 path_len = length_of(path);
    const u32 total = vol_len + 1 + path_len;
    u32 at = 0;
    for (u32 i = 0; i < vol_len && at + 1 < size; ++i) {
        out[at++] = vol_name[i];
    }
    if (at + 1 < size) {
        out[at++] = ':';
    }
    for (u32 i = 0; i < path_len && at + 1 < size; ++i) {
        out[at++] = path[i];
    }
    out[at] = '\0';
    return total + 1 <= size;
}

inline void put_string(Bus& b, u32 at, const char* s) {
    for (u32 i = 0;; ++i) {
        b.w8(at + i, static_cast<u8>(s[i]));
        if (s[i] == '\0') {
            return;
        }
    }
}

// A BSTR at a longword-aligned address: the length byte, at most max
// characters, and a NUL after them for C code that reads it as a string.
inline void put_bstr(Bus& b, u32 at, const char* s, u32 max) {
    u32 n = 0;
    while (n < max && s[n] != '\0') {
        b.w8(at + 1 + n, static_cast<u8>(s[n]));
        ++n;
    }
    b.w8(at, n);
    b.w8(at + 1 + n, 0);
}

inline void new_list(Bus& b, u32 list) {
    b.w32(list + LH_HEAD, list + LH_TAIL);
    b.w32(list + LH_TAIL, 0);
    b.w32(list + LH_TAILPRED, list + LH_HEAD);
}

inline void remove(Bus& b, u32 node) {
    const u32 succ = b.r32(node + LN_SUCC);
    const u32 pred = b.r32(node + LN_PRED);
    b.w32(pred + LN_SUCC, succ);
    b.w32(succ + LN_PRED, pred);
}

inline u32 io_error_of(FsError error) {
    switch (error) {
    case FsError::NotFound: return ERROR_OBJECT_NOT_FOUND;
    case FsError::NotDir:
    case FsError::NotFile: return ERROR_OBJECT_WRONG_TYPE;
    case FsError::NameTooLong:
    case FsError::BadName: return ERROR_INVALID_COMPONENT_NAME;
    case FsError::ReadOnly: return ERROR_DISK_WRITE_PROTECTED;
    case FsError::Exists: return ERROR_OBJECT_EXISTS;
    case FsError::DiskFull: return ERROR_DISK_FULL;
    case FsError::NotEmpty: return ERROR_DIRECTORY_NOT_EMPTY;
    default: return ERROR_NOT_A_DOS_DISK;
    }
}

struct ArgLine;

}

// The dos natives. A member of no instance: each gets the Dos as its
// context.
struct DosOps {
    static Dos& of(void* ctx) { return *static_cast<Dos*>(ctx); }

    static void task_ended(void* ctx, u32 task, bool self) { of(ctx).process_ended(task, self); }

    // --- the Process ---------------------------------------------------------

    static void set_io_err(Dos& d, Bus& b, u32 code) { b.w32(d.cur().process + pr_Result2, code); }

    // Sets IoErr and D0 together.
    static void fail(Dos& d, Bus& b, u32 code, u32 result) {
        set_io_err(d, b, code);
        if (b.ok()) {
            native::set_result(b.machine(), result);
        }
    }

    // --- handles and locks -------------------------------------------------

    static i64 handle_slot(const Dos& d, u32 bptr);
    static i64 lock_slot(const Dos& d, u32 bptr);
    // The serial of a user lock in use, 0 for any other BPTR.
    static u32 lock_serial(const Dos& d, u32 bptr);
    static i64 assign_lock_slot(const Dos& d, u32 bptr);
    static Dos::LockSlot* find_lock_slot(Dos& d, u32 bptr);

    static u32 handle_bptr(const Dos& d, u32 slot) {
        return (d.handle_chunks_.address(slot) >> 2) |
               ((d.files_[slot].generation & dos_detail::kHandleGenerationMask)
                << dos_detail::kHandleGenerationShift);
    }
    static u32 lock_bptr(const Dos& d, u32 slot) { return d.lock_chunks_.address(slot) >> 2; }
    static u32 assign_lock_bptr(const Dos& d, u32 slot) {
        return (d.assign_locks_ + slot * fl_SIZEOF) >> 2;
    }

    static void init_handle(Dos& d, Bus& b, u32 slot, bool interactive);

    // Adds a chunk of guest structures, which lies below limit, and their
    // records to a table. False when there is no memory for either.
    template <typename Record>
    static bool grow_table(Dos& d, GuestChunks& chunks, SlotTable<Record>& records, u32 memory,
                           u64 limit) {
        const u32 count = chunks.count() + GuestChunks::kPerChunk;
        if (!chunks.reserve()) {
            return false;
        }
        const u32 bytes = chunks.chunk_bytes();
        const u32 at = d.exec_->raw_alloc(bytes, memory | MEMF_PUBLIC | MEMF_CLEAR);
        if (at == 0) {
            return false;
        }
        if (static_cast<u64>(at) + bytes > limit || !records.reserve(count - 1)) {
            d.exec_->raw_free(at, bytes);
            return false;
        }
        chunks.add(at);
        return true;
    }

    static i64 free_handle(Dos& d);

    // Fails with ERROR_NO_FREE_STORE for want of memory for one more.
    static void no_memory_for(Dos& d, Bus& b, const char* what) {
        log_no_memory_for(what);
        fail(d, b, ERROR_NO_FREE_STORE, 0);
    }

    static void log_no_memory_for(const char* what) {
        LogLine().text("dos: no memory for another ").text(what).send();
    }

    // Fails with ERROR_NO_FREE_STORE because a table of dos is full.
    static void table_full(Dos& d, Bus& b, const char* what, u32 entries) {
        LogLine().text("dos: ").text(what).text(" table full, ").dec(entries)
            .text(" entries in use").send();
        fail(d, b, ERROR_NO_FREE_STORE, 0);
    }

    static void log_bad_handle(const char* what, u32 bptr) {
        LogLine().text("dos: ").text(what).text(" a bad file handle ").hex(bptr).send();
    }

    static bool write_slot(Dos& d, Bus& b, u32 slot, const u8* data, u32 bytes);

    // Characters bound for a stream, passed on in pieces.
    struct Sink {
        Dos& d;
        Bus& b;
        u32 slot;
        u8 buffer[dos_detail::kChunk];
        u32 held;
        u32 total;
        bool failed;

        Sink(Dos& dos, Bus& bus, u32 s) : d(dos), b(bus), slot(s), held(0), total(0), failed(false) {}

        bool put(u32 c) {
            if (failed) {
                return false;
            }
            buffer[held++] = static_cast<u8>(c);
            ++total;
            return held < dos_detail::kChunk || flush();
        }

        bool text(const char* s) {
            for (; *s != '\0'; ++s) {
                if (!put(static_cast<u8>(*s))) {
                    return false;
                }
            }
            return true;
        }

        bool flush() {
            if (held != 0 && !failed && !write_slot(d, b, slot, buffer, held)) {
                failed = true;
            }
            held = 0;
            return !failed;
        }
    };

    static bool put_guest_string(Bus& b, Sink& out, u32 addr);

    // --- volume dispatch ---------------------------------------------------

    static bool is_drive(VolumeId vol) { return vol < Dos::kMaxDrives; }
    static bool is_archive(const Dos& d, VolumeId vol) { return d.archive_slot(vol) != nullptr; }

    // The name Dos::kVolRomFonts answers to while nothing else does.
    static constexpr char kRomFontsName[] = "Fonts";

    // The one directory of Dos::kVolRomFonts.
    static DirEntry rom_fonts_root() {
        DirEntry root{};
        root.is_dir = true;
        root.volume = Dos::kVolRomFonts;
        return root;
    }

    // The volume of the disk in the drive, null for RAM: or an empty drive.
    static const AdfVolume* disk_of(const Dos& d, VolumeId vol) {
        return is_drive(vol) && d.drives_[vol].has_disk ? &d.drives_[vol].volume : nullptr;
    }

    // Why a drive without a volume answers nothing: the disk in it is not a
    // DOS disk, or there is none.
    static u32 no_volume_error(const Dos& d, VolumeId vol) {
        return is_drive(vol) && d.drives_[vol].not_dos ? ERROR_NOT_A_DOS_DISK : ERROR_NO_DISK;
    }

    // Whether the drive's disk can be written: it is read through a source
    // that also writes, and is of a type the writer knows.
    static bool writable_disk(const Dos& d, VolumeId vol) {
        const AdfVolume* disk = disk_of(d, vol);
        return disk != nullptr && disk->image == nullptr && disk->source.write != nullptr &&
               disk->dos_type <= amiga_fs_write_detail::last_plain_dos_type;
    }

    // RAM: and the disks that can be written; every other volume refuses
    // changes with ERROR_DISK_WRITE_PROTECTED.
    static bool writable(const Dos& d, VolumeId vol) {
        return ram_fs_of(d, vol) != nullptr || writable_disk(d, vol);
    }

    static const char* volume_name(const Dos& d, VolumeId vol);
    // Whether an archive's volume name resolves to the archive itself; true
    // for volumes that are no archive. Its order is resolve's and the two
    // must stay the same.
    static bool archive_name_reached(const Dos& d, VolumeId vol);
    // The name before ':' in a path to the volume: its volume name, or an
    // archive's device name when its volume name is taken.
    static const char* path_volume_name(const Dos& d, VolumeId vol);

    // The volume's DosList node; 0 for an empty drive.
    static u32 volume_node(const Dos& d, VolumeId vol) {
        if (vol == Dos::kVolRam) {
            return d.ram_volume_node_;
        }
        if (const Dos::ArchiveSlot* slot = d.archive_slot(vol)) {
            return slot->volume_node;
        }
        return disk_of(d, vol) != nullptr ? d.volume_node_[vol] : 0;
    }

    static u32 port_for_volume(const Dos& d, VolumeId vol) {
        if (const Dos::ArchiveSlot* slot = d.archive_slot(vol)) {
            return slot->port;
        }
        return vol == Dos::kVolRam ? d.ram_port_ : d.port_[is_drive(vol) ? vol : 0];
    }

    static bool volume_of_port(const Dos& d, u32 port, VolumeId& vol);

    // Whether the drive has a device node: every floppy drive has one, a
    // hard disk slot only while in use.
    static bool has_device(const Dos& d, VolumeId vol) { return d.drives_[vol].info.device[0] != '\0'; }

    static bool drive_of_device(const Dos& d, const char* name, u32 len, VolumeId& vol);
    static bool drive_of_volume(const Dos& d, const char* name, u32 len, VolumeId& vol);
    // The archive volume of that volume name or device name, kNoVolume for
    // none. Several archives may share a volume name: the lowest unit wins.
    static VolumeId archive_of_volume(const Dos& d, const char* name, u32 len);
    static VolumeId archive_of_device(const Dos& d, const char* name, u32 len);
    // The drive or archive volume of that device name or volume name.
    static bool volume_of_name(const Dos& d, const char* name, u32 len, VolumeId& vol);

    // The boot priority DF0: counts as when it holds a disk.
    static constexpr i32 kFloppyBootPriority = 5;

    static constexpr i32 floppy_boot_priority(u32 drive) {
        return drive == Dos::kVolDf0 ? kFloppyBootPriority : -10 * static_cast<i32>(drive);
    }

    static u32 pick_boot_volume(const Dos& d);
    static i32 boot_list_priority(const Dos& d, u32 drive);

    // Protection bits that, when set, deny the access (FIBF_DELETE, FIBF_WRITE,
    // FIBF_READ).
    static constexpr u32 kFibfDelete = 1u << 0;
    static constexpr u32 kFibfWrite = 1u << 2;
    static constexpr u32 kFibfRead = 1u << 3;

    // The file system of a volume that lives in memory: RAM: itself. Null
    // for every volume that lives on a disk.
    static RamFs* ram_fs_of(Dos& d, VolumeId vol) {
        if (vol == Dos::kVolRam) {
            return &d.ram_;
        }
        const Dos::ArchiveSlot* slot = d.archive_slot(vol);
        return slot != nullptr ? &slot->volume->fs() : nullptr;
    }
    static const RamFs* ram_fs_of(const Dos& d, VolumeId vol) {
        if (vol == Dos::kVolRam) {
            return &d.ram_;
        }
        const Dos::ArchiveSlot* slot = d.archive_slot(vol);
        return slot != nullptr ? &slot->volume->fs() : nullptr;
    }
    // The archive a volume id names, null for any other.
    static const Dos::ArchiveSlot* archive_of(const Dos& d, VolumeId vol) {
        return d.archive_slot(vol);
    }

    static bool ram_denies(const RamFs& fs, u32 node, u32 bit) {
        return fs.valid(node) && (fs.node(node).protection & bit) != 0;
    }

    static DirEntry ram_entry(const RamFs& fs, VolumeId vol, u32 node);
    static bool is_root_entry(const Dos& d, const DirEntry& entry);

    static void retain_entry(Dos& d, const DirEntry& entry) {
        RamFs* fs = ram_fs_of(d, entry.volume);
        if (fs != nullptr && entry.header_block > 0) {
            fs->retain(entry.header_block - 1);
        }
    }

    static void release_entry(Dos& d, const DirEntry& entry) {
        RamFs* fs = ram_fs_of(d, entry.volume);
        if (fs != nullptr && entry.header_block > 0) {
            fs->release(entry.header_block - 1);
        }
    }

    static bool object_busy(const Dos& d, VolumeId vol, u32 header_block, bool want_exclusive,
                            const Dos::LockSlot* changed_lock = nullptr,
                            const Dos::FileSlot* changed_file = nullptr);

    // Whether the object is the file a mounted archive lies in: it must not
    // be deleted, written or cut short meanwhile.
    static bool archive_file_guarded(const Dos& d, VolumeId vol, u32 header_block);

    static bool ram_node_busy(const Dos& d, VolumeId vol, u32 node, bool want_exclusive) {
        return object_busy(d, vol, node + 1, want_exclusive);
    }

    static bool ram_is_at_or_below(const RamFs& ram, u32 node, u32 ancestor);
    static bool ram_node_path(const RamFs& ram, u32 node, char (&out)[Dos::kMaxPath]);
    static void split_parent_and_leaf(const char* resolved, char (&parent)[Dos::kMaxPath],
                                      const char*& leaf);

    // RAM: and every archive's write layer share the high pool with the
    // archive cache: a request the pool cannot meet makes the cache give
    // blocks back once, and then tries again. Without a pool the cache
    // lives in other memory, so trimming it would not help.
    static bool trim_for(Dos& d, u64 bytes) {
        return d.high_ != nullptr && d.archive_cache_ != nullptr &&
               d.archive_cache_->trim(bytes) != 0;
    }

    static u32 ram_alloc(void* ctx, u32 bytes) {
        Dos& d = of(ctx);
        if (d.high_ == nullptr) {
            return d.exec_->alloc_mem(bytes, MEMF_PUBLIC);
        }
        u32 handle = d.high_->create(bytes);
        if (handle == 0 && trim_for(d, bytes)) {
            handle = d.high_->create(bytes);
        }
        return handle;
    }

    static void ram_free(void* ctx, u32 addr, u32 bytes) {
        Dos& d = of(ctx);
        if (d.high_ != nullptr) {
            d.high_->destroy(addr);
        } else if (addr != 0 && d.m_ != nullptr) {
            d.exec_->free_mem(native::guest_address(*d.m_, addr), bytes);
        }
    }

    static bool ram_grow(void* ctx, u32 data, u32 bytes) {
        Dos& d = of(ctx);
        if (d.high_ == nullptr) {
            return false;
        }
        return d.high_->grow(data, bytes) ||
               (trim_for(d, bytes) && d.high_->grow(data, bytes));
    }

    static bool ram_take_table(void* ctx, void*& at, u64& id) {
        Dos& d = of(ctx);
        if (d.high_ == nullptr) {
            return false;
        }
        u64 phys = d.high_->take_table_page();
        if (phys == 0 && trim_for(d, HighStore::kPageBytes)) {
            phys = d.high_->take_table_page();
        }
        if (phys == 0) {
            return false;
        }
        at = d.high_->table_page(phys);
        id = phys;
        return true;
    }

    static void ram_give_table(void* ctx, u64 id) {
        Dos& d = of(ctx);
        if (d.high_ != nullptr) {
            d.high_->give_table_page(id);
        }
    }

    static void ram_read(void* ctx, u32 addr, u32 pos, u8* dst, u32 n);
    static void ram_write(void* ctx, u32 addr, u32 pos, const u8* src, u32 n);

    static void ram_now(void* ctx, u32& days, u32& minute, u32& tick) {
        const DosStamp s = current_stamp(of(ctx));
        days = s.days;
        minute = s.minutes;
        tick = s.ticks;
    }

    // --- built-in files ----------------------------------------------------

    static bool is_overlay_key(u32 key) { return key >= Dos::kOverlayKeyBase; }

    static const char* overlay_leaf(const char* dir_path, const char* path);
    static bool overlay_dir_is(const char* dir_path, const char* path);
    static const Dos::OverlayFile* overlay_file_at(const Dos& d, VolumeId vol, const char* path);
    static const Dos::OverlayFile* overlay_file_of(const Dos& d, const DirEntry& entry);
    static DirEntry overlay_entry(VolumeId vol, const Dos::OverlayFile& file);
    static u32 base_find(const Dos& d, VolumeId vol, const char* path, DirEntry& out);
    static const Dos::OverlayFile* overlay_file_for_change(const Dos& d, VolumeId vol,
                                                           const char* path);
    static void list_overlay(const Dos& d, VolumeId vol, const char* path, DirVisitor visitor,
                             void* ctx);
    static u32 fs_find(const Dos& d, VolumeId vol, const char* path, DirEntry& out);

    // What adf_list hands a visitor, with the entries marked as being on
    // the drive they were read from.
    struct DriveVisit {
        DirVisitor visitor;
        void* ctx;
        VolumeId vol;
    };

    static void visit_on_drive(void* at, const DirEntry& entry);
    static u32 list_drive(const Dos& d, VolumeId vol, const char* path, DirVisitor visitor, void* ctx);
    static u32 fs_list(const Dos& d, VolumeId vol, const char* path, DirVisitor visitor, void* ctx);
    static u32 fs_list_from(const Dos& d, const DirEntry& dir, const char* path, u32 after_key,
                            bool from_start, DirVisitor visitor, void* ctx);
    static u32 fs_read(const Dos& d, const DirEntry& entry, u32 pos, u8* dst, u32 n, u32& got);
    static u32 fs_size(const Dos& d, const DirEntry& entry);
    static void fs_canonical(const Dos& d, VolumeId vol, const char* resolved,
                             char (&out)[Dos::kMaxPath]);

    struct FsMeta {
        u32 type;
        u32 size;
        u32 num_blocks;
        u32 protection;
        u32 days;
        u32 minute;
        u32 tick;
        char comment[Dos::kMaxComment + 1];
        u32 comment_len;
        u32 owner;
    };

    static u32 fs_meta(const Dos& d, const DirEntry& entry, FsMeta& out);

    // --- writing disks -----------------------------------------------------

    static AmigaDate amiga_now(const Dos& d) {
        const DosStamp s = current_stamp(d);
        return AmigaDate{s.days, s.minutes, s.ticks};
    }

    static u32 finish_write(const Dos& d, VolumeId vol, FsError result);

    // Whether the object has the protection bit set that denies an access.
    static bool disk_denies(const Dos& d, const DirEntry& entry, u32 bit) {
        FsMeta meta{};
        return fs_meta(d, entry, meta) == 0 && (meta.protection & bit) != 0;
    }

    // Where a file written to a disk goes: the directory it is in, its leaf
    // name, and the file that has the name already, if any.
    struct DiskTarget {
        DirEntry dir;
        DirEntry file;
        const char* leaf;
        bool exists;
    };

    static u32 find_disk_target(Dos& d, VolumeId vol, const char* resolved, DiskTarget& t);
    static FsError start_disk_file(const Dos& d, VolumeId vol, DiskTarget& t);
    static u32 write_disk_file(Dos& d, VolumeId vol, const char* resolved, const u8* data, u32 bytes);
    static u32 delete_disk_object(Dos& d, VolumeId vol, const char* resolved, bool allow_dir);
    static u32 rename_disk_object(Dos& d, VolumeId vol, const char* old_resolved,
                                  const char* new_resolved);
    static u32 create_disk_dir(Dos& d, VolumeId vol, const char* resolved, DirEntry& entry);

    // Changes the header of the object at the path with a writer call:
    // change(disk, header block, now) returns its result. Returns the IoErr
    // code.
    template <typename Change>
    static u32 change_disk_object(Dos& d, VolumeId vol, const char* resolved, Change change) {
        if (overlay_file_for_change(d, vol, resolved) != nullptr) {
            return ERROR_WRITE_PROTECTED;
        }
        if (!writable_disk(d, vol)) {
            return ERROR_DISK_WRITE_PROTECTED;
        }
        DirEntry entry{};
        const u32 err = fs_find(d, vol, resolved, entry);
        if (err != 0) {
            return err;
        }
        return finish_write(d, vol,
                            change(d.drives_[vol].volume, entry.header_block, amiga_now(d)));
    }

    static bool finish_change(Dos& d, Bus& b, u32 err);
    static bool disk_path_of(const AdfVolume& disk, u32 header_block,
                             char (&out)[Dos::kMaxPath]);
    static void refresh_disk_paths(Dos& d, Bus& b, VolumeId vol);
    static void open_disk(Dos& d, Bus& b, i64 slot, VolumeId vol, const char* resolved, u32 mode);
    static bool write_disk(Dos& d, Bus& b, Dos::FileSlot& f, const u8* data, u32 bytes);

    // --- names and paths ---------------------------------------------------

    static bool read_name(Dos& d, Bus& b, u32 addr, char (&name)[dos_detail::kMaxName]);

    static bool is_console(const char* name) {
        return dos_detail::same_name(name, dos_detail::length_of(name), "*") ||
               dos_detail::same_name(name, dos_detail::length_of(name), "CONSOLE:");
    }

    static bool is_nil(const char* name) {
        return dos_detail::same_name(name, dos_detail::length_of(name), "NIL:") ||
               dos_detail::same_name(name, dos_detail::length_of(name), "NIL");
    }

    static bool is_volume_or_device(const Dos& d, const char* name, u32 len) {
        VolumeId vol = 0;
        return drive_of_volume(d, name, len, vol) || drive_of_device(d, name, len, vol) ||
               archive_of_volume(d, name, len) != kNoVolume ||
               archive_of_device(d, name, len) != kNoVolume ||
               dos_detail::same_name(name, len, "Ram Disk") ||
               dos_detail::same_name(name, len, "RAM");
    }

    static bool is_mounted_device(const Dos& d, const char* name, u32 colon) {
        if (colon == 0 || is_volume_or_device(d, name, colon)) {
            return true;
        }
        return find_assign(d, name, colon) != nullptr ||
               dos_detail::same_name(name, colon, kRomFontsName);
    }

    static Dos::AssignEntry* find_assign(Dos& d, const char* name, u32 count) {
        return d.assigns_.find_if([name, count](const Dos::AssignEntry& e) {
            return dos_detail::same_name(name, count, e.name);
        });
    }

    static const Dos::AssignEntry* find_assign(const Dos& d, const char* name, u32 count) {
        return d.assigns_.find_if([name, count](const Dos::AssignEntry& e) {
            return dos_detail::same_name(name, count, e.name);
        });
    }

    static void release_lock(Dos& d, u32 bptr);
    static bool alloc_assign_lock(Dos& d, Bus& b, const char* path, const DirEntry& entry,
                                  u32& out_bptr);
    static void relink_dos_list(Dos& d, Bus& b);
    static bool build_assign_node(Dos& d, Bus& b, Dos::AssignEntry& e);
    static bool add_default_assign(Dos& d, Bus& b, const char* name, const char* lock_path,
                                   const DirEntry& entry, bool& table_full_out);

    static void log_envarc_copy_failure(bool& failed, u32 err) {
        if (!failed) {
            failed = true;
            LogLine().text("dos: failed to copy ENVARC: to ENV: (error ").dec(err).text(")").send();
        }
    }

    static void copy_entry_meta(Dos& d, const DirEntry& entry, u32 dst_node);
    static bool copy_envarc_file(Dos& d, const DirEntry& entry, u32 dst_dir, bool& failed);

    struct EnvarcCopy {
        Dos* d;
        const char* src_dir;
        u32 dst_dir;
        u32 depth;
        bool failed;
    };

    static void copy_envarc_visitor(void* ctx, const DirEntry& entry);
    static void copy_envarc_dir(Dos& d, const char* src_dir, u32 dst_dir, u32 depth, bool& failed);
    static bool resolve_late_assign(Dos& d, Bus& b, Dos::AssignEntry& e, u32& error, u32 depth,
                                    u32 process = 0);
    static void file_part(void*, Machine& m);
    static void path_part(void*, Machine& m);
    static void split_name(void*, Machine& m);
    static void add_part(void* ctx, Machine& m);
    static void is_file_system(void* ctx, Machine& m);
    static bool apply_relative_path(const char* base, const char* rest,
                                    char (&out)[Dos::kMaxPath], u32& error);
    static bool resolve(Dos& d, Bus& b, const char* name, VolumeId& vol, char (&out)[Dos::kMaxPath],
                        u32& error, u32 depth = 0, u32 process = 0, bool fixed = false);
    static Dos::TargetKind find_named(Dos& d, const char* name, DirEntry& entry);
    static bool resolve_public(Dos& d, Bus& b, const char* name, VolumeId& vol,
                               char (&out)[Dos::kMaxPath], u32& error);

    // Ends a public call: true for no error, any other is kept as IoErr.
    static bool end_public(Dos& d, u32 error) {
        if (error != 0) {
            d.set_last_error(error);
        }
        return error == 0;
    }

    static bool locate(Dos& d, Bus& b, const char* name, VolumeId& vol, char (&path)[Dos::kMaxPath],
                       DirEntry& entry, u32& error, u32 process = 0);
    static bool locate_readable(Dos& d, const char* name, DirEntry& entry, u32& error);

    // --- console and files -------------------------------------------------

    static Dos::FileSlot make_file_slot(Dos::Stream stream, const DirEntry& entry,
                                          const char* path, u32 owner = 0,
                                          bool exclusive = false, u8 console = 0);

    // Gives the slot a new generation, so the BPTRs of its previous contents
    // no longer resolve.
    static void open_slot(Dos& d, u32 slot, const Dos::FileSlot& f) {
        const u8 generation = static_cast<u8>(d.files_[slot].generation + 1);
        d.files_[slot] = f;
        d.files_[slot].generation = generation;
    }

    static void close_slot(Dos& d, u32 slot);
    static bool refill_console(Dos& d);
    static u32 available_bytes(Dos& d, const Dos::FileSlot& f);
    static bool read_from_slot(Dos& d, Bus& b, u32 slot, u8* to, u32 length, u32& got);
    static void open_con(Dos& d, Bus& b, i64 slot, const char* name);
    static bool open_con_console(Dos& d, Bus& b, i64 slot);
    static void open(void* ctx, Machine& m);
    static void close_handle(Dos& d, u32 bptr);
    static bool notify_path_matches(const char* request, const char* changed);
    static void send_notification(Dos& d, Dos::NotifySlot& slot);
    static void notify_changed(Dos& d, VolumeId vol, const char* path);
    static void keep_notify_requests(void* ctx);
    static void notify_reply(void* ctx, u32 message);
    static void start_notify(void* ctx, Machine& m);
    static void end_notify(void* ctx, Machine& m);
    static void close(void* ctx, Machine& m);
    static bool read_setup(Dos& d, Bus& b, u32 fh, u32 length, u32& slot, u32& n, u32& error);
    static void read_into_private(Dos& d, Bus& b, u32 slot, u32 buffer, u32 n);

    // Overlay loaders read code over code and jump to it without a cache
    // clear.
    static void wrote_guest(Machine& m, u32 address, u32 bytes) {
        if (m.jit != nullptr) {
            m.jit->memory_written(address, bytes);
        }
    }

    static void read(void* ctx, Machine& m);
    static void write_to_fh(Dos& d, Bus& b, u32 fh, u32 buffer, u32 length, const char* what);
    static void write_from_private(Dos& d, Bus& b, u32 slot, u32 buffer, u32 n);
    static void write(void* ctx, Machine& m);
    static void write_chars(void* ctx, Machine& m);
    static bool seek_setup(Dos& d, Bus& b, u32 fh, i32 offset, u32 mode, u32& old, u32& error);
    static void seek(void* ctx, Machine& m);
    static void set_file_size(void* ctx, Machine& m);
    // Whether a record of slot is held by another handle in the same file.
    static bool record_taken(const Dos& d, u32 slot, u32 offset, u32 length, bool shared);
    static bool take_record(Dos& d, u32 fh, u32 offset, u32 length, u32 mode, u32 ticks,
                            u32& error);
    static bool drop_record(Dos& d, u32 fh, u32 offset, u32 length, u32& error);
    static void drop_records_of(Dos& d, u32 slot);
    static void wake_record_waiters(Dos& d);
    static void lock_record(void* ctx, Machine& m);
    static void lock_records(void* ctx, Machine& m);
    static void un_lock_record(void* ctx, Machine& m);
    static void un_lock_records(void* ctx, Machine& m);
    static void input(void* ctx, Machine& m);
    static void output(void* ctx, Machine& m);
    static void select(Machine& m, Dos& d, u32 field);
    static void select_input(void* ctx, Machine& m);
    static void select_output(void* ctx, Machine& m);
    static i64 output_slot(Dos& d, Bus& b, u32 fh, const char* what);
    static void put_str(void* ctx, Machine& m);
    // pr_CES of the current process, or its pr_COS while that is 0.
    static u32 error_stream(Dos& d, Bus& b);
    static void error_output(void* ctx, Machine& m);
    static void put_err_str(void* ctx, Machine& m);
    static void fput_c(void* ctx, Machine& m);
    static void fputs(void* ctx, Machine& m);
    static void printf_to(Machine& m, Dos& d, u32 fh, u32 format, u32 args, const char* what);
    static void vfprintf(void* ctx, Machine& m);
    static void vprintf(void* ctx, Machine& m);
    static void flush(void* ctx, Machine& m);
    static void set_mode(void* ctx, Machine& m);
    static void fget_c(void* ctx, Machine& m);
    static void unget_c(void* ctx, Machine& m);
    static void fgets(void* ctx, Machine& m);
    static void fread(void* ctx, Machine& m);
    static void fwrite(void* ctx, Machine& m);
    static void vfwritef(void* ctx, Machine& m);
    static void is_interactive(void* ctx, Machine& m);
    static void set_vbuf(void*, Machine& m);

    // --- errors ------------------------------------------------------------

    static void io_err(void* ctx, Machine& m);
    static void set_io_err_lvo(void* ctx, Machine& m);
    static u32 fault_text(Bus& b, u32 code, u32 header, char (&text)[dos_detail::kFaultText]);
    static void fault(void*, Machine& m);
    static void print_fault(void* ctx, Machine& m);
    static void error_report(void* ctx, Machine& m);

    // --- variables -------------------------------------------------------------

    static bool var_name(Dos& d, Bus& b, char (&name)[dos_detail::kMaxName], u32 result);
    static u32 find_var(Dos& d, Bus& b, const char* name, u32 type);
    static void free_value(Dos& d, Bus& b, u32 node);
    static void delete_var(Dos& d, Bus& b, u32 node);
    static bool copy_var(Dos& d, Bus& b, u32 process, u32 node);
    static bool copy_local_vars(Dos& d, Bus& b, u32 from, u32 to);
    static void free_local_vars(Dos& d, Bus& b, u32 process);

    // The variable's file in a directory of variables, ENV: or ENVARC:.
    static constexpr char kEnvArea[] = "ENV:";
    static constexpr char kEnvArchive[] = "ENVARC:";

    static bool resolve_env(Dos& d, Bus& b, const char* name, VolumeId& vol,
                            char (&resolved)[Dos::kMaxPath], u32& error,
                            const char* area = kEnvArea);
    static bool write_env_var(Dos& d, Bus& b, const char* name, const u8* from, u32 size,
                              const char* area = kEnvArea);
    static bool delete_env_var(Dos& d, Bus& b, const char* name, const char* area = kEnvArea);

    struct VarOut {
        Bus* b;
        u32 guest;
        u8* host;

        bool valid() const { return host != nullptr || guest != 0; }

        bool put(u32 idx, u8 ch) const {
            if (host != nullptr) {
                host[idx] = ch;
                return true;
            }
            b->w8(guest + idx, ch);
            return b->ok();
        }
    };

    static i32 read_env_var(Dos& d, Bus& b, const char* name, VarOut out, u32 size, u32 flags);
    static void archive_env_var(Dos& d, Bus& b, const char* name, const u8* from, u32 size,
                                bool has_value);
    static bool set_var_impl(Dos& d, Bus& b, const char* name, const u8* from, u32 size,
                             bool has_value, u32 flags);
    static i32 get_var_impl(Dos& d, Bus& b, const char* name, VarOut out, u32 size, u32 flags);
    static bool delete_var_impl(Dos& d, Bus& b, const char* name, u32 flags);
    static void set_var(void* ctx, Machine& m);
    static void get_var(void* ctx, Machine& m);
    static void find_var_lvo(void* ctx, Machine& m);
    static void delete_var_lvo(void* ctx, Machine& m);
    static void str_to_long(void*, Machine& m);
    static void cli(void* ctx, Machine& m);
    static void get_file_sys_task(void* ctx, Machine& m);
    static void set_file_sys_task(void* ctx, Machine& m);
    static void get_console_task(void* ctx, Machine& m);
    static void set_console_task(void* ctx, Machine& m);
    static void max_cli(void* ctx, Machine& m);
    static void find_cli_proc(void* ctx, Machine& m);
    static void find_segment(void*, Machine& m);
    static void get_arg_str(void* ctx, Machine& m);
    static void set_arg_str(void* ctx, Machine& m);
    static bool read_cli_bstr_host(Bus& b, u32 process, u32 field, char* out, u32 size);
    static void read_bstr_guest(Bus& b, u32 bptr, char* out, u32 size);
    static void set_cli_bstr(Dos& d, Bus& b, u32 field, u32 str_addr);
    static void get_cli_bstr(Dos& d, Bus& b, u32 field, u32 buf_addr, u32 len);
    static void set_current_dir_name(void* ctx, Machine& m);
    static void get_current_dir_name(void* ctx, Machine& m);
    static void set_program_name(void* ctx, Machine& m);
    static u32 program_dir_lock(Dos& d, Bus& b, const char* path, u32 process);
    static void get_program_dir(void* ctx, Machine& m);
    static void set_program_dir(void* ctx, Machine& m);
    static void get_program_name(void* ctx, Machine& m);
    static void set_prompt(void* ctx, Machine& m);
    static void get_prompt(void* ctx, Machine& m);
    static void check_signal(void* ctx, Machine& m);

    // A CLI from AllocDosObject carries its four name buffers, set name,
    // prompt, command name and command file, right after the structure.
    static constexpr u32 kCliNameBytes = 260;
    static constexpr u32 kCliNameFields[] = {cli_SetName, cli_Prompt, cli_CommandName,
                                             cli_CommandFile};

    static u32 dos_object_size(u32 type);
    static void alloc_dos_object(void* ctx, Machine& m);
    static void free_dos_object(void* ctx, Machine& m);

    // --- time ----------------------------------------------------------------

    static DosStamp current_stamp(const Dos& d);
    static void date_stamp(void* ctx, Machine& m);
    static void compare_dates(void*, Machine& m);
    static void date_to_str(void* ctx, Machine& m);
    static void str_to_date(void* ctx, Machine& m);
    static void delay(void* ctx, Machine& m);
    static void wait_for_char(void* ctx, Machine& m);

    // --- the command -----------------------------------------------------------

    static void exit(void* ctx, Machine& m);

    // --- the BCPL runtime ------------------------------------------------------

    // Builds the block of what ROM would hold and fills dl_GV, dl_A2, dl_A5
    // and dl_A6. False with no memory or no A-line ids.
    static bool bcpl_init(Dos& d, Machine& m, Exec& exec);
    // pr_GlobVec and pr_SegList of a new Process.
    static void bcpl_fill_process(const Dos& d, Bus& b, u32 process);
    // A1, A2, A5 and A6 of a command about to start; lower is the low end of
    // its stack.
    static void bcpl_entry_registers(const Dos& d, CpuState& cpu, u32 lower);
    // The command calls a global there is no code for: it ends with a message.
    static void bcpl_unimplemented(Dos& d, Machine& m, i32 global);
    static void bcpl_global(void* ctx, Machine& m);
    // True when a slot of the system global vector points into [lo, hi).
    static bool bcpl_global_within(const Dos& d, u32 lo, u32 hi);
    struct BcplQuotient {
        u32 quotient;
        u32 remainder;
    };
    static BcplQuotient bcpl_quotient(Dos& d, Machine& m, u32 dividend, u32 divisor);
    // The entries 16(A5) and 18(A5).
    // The DOS list after BCPL code, which links and unlinks nodes itself,
    // changed it: brings assigns_ and user_entries_ in line with the chain.
    static void bcpl_adopt_dos_list(Dos& d);
    // cli_CommandDir after a command that changed the chain itself, as 1.x
    // Path does: the nodes it added become dos's, with their locks, and
    // those it took out go, with theirs.
    static void bcpl_adopt_path(Dos& d, Dos::ProcContext& p);
    // Whether the machine address is a node of some process's path, or the
    // BPTR a lock of one.
    static bool bcpl_path_node(const Dos& d, u32 at);
    // Whether the command got the handle as its input or output.
    static bool bcpl_started_with(Dos& d, u32 fh);
    static bool bcpl_path_lock(const Dos& d, u32 bptr);
    // After a command ends, before its locks are cleaned up; its path only
    // when no command it runs in goes on.
    static void bcpl_command_ended(Dos& d, Dos::ProcContext& p, bool take_path);
    // adddevice: a node of the name in the list, 0 and why when there is none.
    static u32 bcpl_add_device(Dos& d, Bus& b, const char* name, u32& error);
    // Frees the node or name freevec was given when it is one of dos's; false
    // when it is none.
    static bool bcpl_free_dos_memory(Dos& d, u32 at);
    // Whether the machine address is dos's: a node taken out of the list, or
    // memory in use. Under the DOS list's locks.
    static bool bcpl_dos_holds(Dos& d, u32 at);
    // Whether an assign holds the lock, or a node adoption may make one of.
    // Under the DOS list's locks.
    static bool bcpl_assign_may_hold(Dos& d, u32 bptr);
    // made_entry_bytes of a node BCPL code may have spoilt; 0 when it has.
    static u32 bcpl_node_bytes(Dos& d, u32 node);
    // Releases a lock of an assign dos made, which UnLock does not take, and
    // refuses one an assign holds; false for any other lock.
    static bool bcpl_free_assign_lock(Dos& d, u32 bptr);
    static void bcpl_multiply(void* ctx, Machine& m);
    static void bcpl_divide(void* ctx, Machine& m);

    // --- locks -----------------------------------------------------------------

    static void init_lock_at(Dos& d, Bus& b, u32 at, VolumeId vol, u32 key, u32 access);

    static void init_lock(Dos& d, Bus& b, u32 slot, VolumeId vol, u32 key, u32 access) {
        init_lock_at(d, b, d.lock_chunks_.address(slot), vol, key, access);
    }

    static i64 free_lock(Dos& d);
    static bool alloc_user_lock(Dos& d, Bus& b, const char* path, const DirEntry& entry,
                                u32 access, u32& bptr_out, u32 owner);

    static bool alloc_user_lock(Dos& d, Bus& b, const char* path, const DirEntry& entry,
                                u32 access, u32& bptr_out) {
        return alloc_user_lock(d, b, path, entry, access, bptr_out, d.cur_owner());
    }

    static bool free_user_lock(Dos& d, u32 bptr);
    static void lock(void* ctx, Machine& m);
    static void unlock(void* ctx, Machine& m);
    static bool dup_lock_impl(Dos& d, Bus& b, u32 bptr);
    static void dup_lock(void* ctx, Machine& m);
    static void dup_lock_from_fh(void* ctx, Machine& m);
    static void open_from_lock(void* ctx, Machine& m);
    static void parent_path_of(const char* path, char (&out)[Dos::kMaxPath]);
    static bool lock_parent_of_path(Dos& d, Bus& b, VolumeId vol, const char* path);
    static bool parent_dir_impl(Dos& d, Bus& b, u32 bptr);
    static void parent_dir(void* ctx, Machine& m);
    static void parent_of_fh(void* ctx, Machine& m);
    static bool same_lock_impl(Dos& d, Bus& b, u32 lock1, u32 lock2,
                               VolumeId zero_vol = kBootVolume);
    static void same_lock(void* ctx, Machine& m);
    static bool same_device_volumes(const Dos& d, VolumeId a, VolumeId b);
    static void same_device(void* ctx, Machine& m);
    static void change_mode(void* ctx, Machine& m);
    static void write_volume_path(Dos& d, Bus& b, VolumeId vol, const char* path, u32 buffer, u32 len);
    static void name_from_lock(void* ctx, Machine& m);
    static void name_from_fh(void* ctx, Machine& m);
    static void current_dir(void* ctx, Machine& m);
    static void get_current_dir(void* ctx, Machine& m);

    // The zero_vol of a call that did not come to a drive's own port: lock 0
    // is the root of the boot volume.
    static constexpr VolumeId kBootVolume = kNoVolume;

    static VolumeId zero_volume(const Dos& d, VolumeId zero_vol) {
        return zero_vol == kBootVolume ? d.boot_vol_ : zero_vol;
    }

    static bool lock_entry(Dos& d, Bus& b, u32 bptr, DirEntry& entry, const char*& path,
                           VolumeId zero_vol = kBootVolume);

    // --- assigns and DosList -------------------------------------------------

    static u32 dos_list_semaphores(const Dos& d, u32 flags, u32 (&out)[3]);
    static u32 forbid_gate_semaphores(void* ctx, u32* out, u32 max);
    static void list_change_locks(const Dos& d, bool removes, LockSet& locks);

    // Takes them as a call of a program, which waits for them.
    static bool take_dos_list(const Dos& d, bool removes, LockSet& locks) {
        list_change_locks(d, removes, locks);
        return locks.obtain();
    }

    // The DOS list's locks shared, to read dos's records of it.
    static bool share_dos_list(const Dos& d, LockSet& locks) {
        u32 semaphores[3];
        const u32 count = dos_list_semaphores(d, LDF_ALL | LDF_ENTRY | LDF_DELETE, semaphores);
        for (u32 i = 0; i < count; ++i) {
            if (!d.exec_->may_wait() || !d.exec_->holds_semaphore(semaphores[i])) {
                locks.add(semaphores[i], true);
            }
        }
        return locks.obtain();
    }

    static bool read_assign_name(Dos& d, Bus& b, u32 addr, char (&name)[32]);
    static void assign_lock(void* ctx, Machine& m);

    static bool is_env_name(const char* name) {
        const auto upper = [](char c) { return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c; };
        return upper(name[0]) == 'E' && upper(name[1]) == 'N' && upper(name[2]) == 'V' &&
               name[3] == '\0';
    }

    static void seed_screenmode_prefs(Dos& d);
    static void assign_path_impl(Dos& d, Machine& m, u32 type);
    static void assign_late(void* ctx, Machine& m);
    static void assign_path(void* ctx, Machine& m);
    static void assign_add(void* ctx, Machine& m);
    static void rem_assign_list(void* ctx, Machine& m);
    static void free_dev_proc_ptr(Dos& d, Bus& b, u32 dvp);
    static void free_device_proc(void* ctx, Machine& m);
    static void device_proc(void* ctx, Machine& m);
    static void get_device_proc(void* ctx, Machine& m);

    static u32 dos_list_head(const Dos& d) { return d.block_ + dos_detail::kInfoAt + di_DevInfo; }

    static bool dos_type_matches(u32 type, u32 flags);
    static u32 step_dos_entry(Bus& b, u32 dlist, u32 flags);
    static void take_list_lock(void* ctx, Machine& m, bool wait);
    static void lock_dos_list(void* ctx, Machine& m);
    static void attempt_lock_dos_list(void* ctx, Machine& m);
    static void unlock_dos_list(void* ctx, Machine& m);
    static void next_dos_entry(void*, Machine& m);

    // The bytes of a node MakeDosEntry made: the DosList and its name.
    static u32 made_entry_bytes(Bus& b, u32 node) {
        const u32 bstr = b.r32(node + dol_Name) << 2;
        const u32 len = b.r8(bstr);
        return DosList_SIZEOF + dos_detail::align4(1 + len + 1);
    }

    // A DosList node of type with a copy of name as its BSTR, laid out as
    // made_entry_bytes reads it; 0 with no memory.
    static u32 new_dos_entry(Dos& d, Bus& b, const char* name, u32 type);
    static void make_dos_entry(void* ctx, Machine& m);
    static void forget_user_entry(Dos& d, Bus& b, u32 node);
    static void add_dos_entry(void* ctx, Machine& m);
    static void rem_dos_entry(void* ctx, Machine& m);
    static void free_dos_entry(void* ctx, Machine& m);
    static void add_buffers(void* ctx, Machine& m);
    static u32 format_drive(Dos& d, VolumeId drive, const char* name, u32 dos_type);
    static void format(void* ctx, Machine& m);
    static u32 relabel_drive(Dos& d, Bus& b, VolumeId drive, const char* name);
    static void relabel(void* ctx, Machine& m);
    static bool floppy_medium(const Dos& d, VolumeId drive, BlockSource& source, u32& blocks);
    static bool image_file_on(const Dos& d, VolumeId vol);
    static bool inhibit_drive(Dos& d, VolumeId drive, bool on);
    static void inhibit(void* ctx, Machine& m);
    static void find_dos_entry(void*, Machine& m);
    static void fib_to_bstrs(Bus& b, u32 fib);
    static bool fill_fib(Dos& d, Bus& b, u32 fib, const DirEntry& entry);
    static bool examine_impl(Dos& d, Bus& b, u32 lock_bptr, u32 fib,
                             VolumeId zero_vol = kBootVolume);
    static void examine(void* ctx, Machine& m);
    static void examine_fh(void* ctx, Machine& m);
    struct NextEntry;
    static bool ex_next_impl(Dos& d, Bus& b, u32 lock_bptr, u32 fib,
                             VolumeId zero_vol = kBootVolume);
    static void ex_next(void* ctx, Machine& m);
    static u32 ex_all_header_size(u32 type);

    // --- pattern matching and directory anchors --------------------------------

    static bool read_pattern_tokens(Bus& b, u32 addr,
                                    u8 (&tokens)[detail::kDosPatMaxTokens + 1]);
    static void parse_pattern_impl(Dos& d, Machine& m, bool no_case);
    static void match_pattern_impl(Dos& d, Machine& m, bool no_case);
    static void parse_pattern(void* ctx, Machine& m);
    static void match_pattern(void* ctx, Machine& m);
    static void parse_pattern_nc(void* ctx, Machine& m);
    static void match_pattern_nc(void* ctx, Machine& m);
    struct MatchVisitor;

    static Dos::AnchorSlot* find_anchor_slot(Dos& d, u32 key) {
        return d.anchors_.find_if(
            [key](const Dos::AnchorSlot& s) { return s.anchor_addr == key; });
    }

    static bool check_anchor_break(Dos& d, Bus& b, u32 anchor);
    static void join_path(const char* a, const char* b, char* out, u32 cap);
    static bool join_volume_path(const char* parent, const char* child,
                                 char (&out)[Dos::kMaxPath]);
    static bool build_match_path(const Dos::AnchorSlot& s, u32 level_idx, const char* entry_name,
                                 char* out, u32 cap);
    static bool write_anchor_match(Dos& d, Bus& b, u32 anchor, const char* full_path,
                                   const DirEntry& entry);
    static bool alloc_achain_node(Dos& d, Bus& b, u32 parent_chain, const char* dir_path,
                                  const DirEntry& dir_entry, u8 an_flags, const char* label,
                                  Dos::AnchorLevel& lvl, bool& oom);
    static void free_achain_level(Dos& d, Dos::AnchorLevel& lvl);

    static void release_anchor_slot(Dos& d, Dos::AnchorSlot& s) {
        for (u32 i = 0; i < s.depth && i < Dos::kMaxAnchorDepth; ++i) {
            free_achain_level(d, s.levels[i]);
        }
        s.depth = 0;
    }

    static void cleanup_anchor(Dos& d, Bus& b, Dos::AnchorSlot* slot, u32 anchor);
    static void fail_achain_alloc(Dos& d, Bus& b, u32 anchor, u8 flags, bool oom);
    static void match_first(void* ctx, Machine& m);
    static bool write_level_match(Dos& d, Bus& b, u32 anchor, const Dos::AnchorSlot& s,
                                  u32 level_idx, const DirEntry& entry, const char* leaf_name);
    static void match_next(void* ctx, Machine& m);
    static void match_end(void* ctx, Machine& m);
    struct ExAllCollector;
    static void ex_all(void* ctx, Machine& m);
    static void ex_all_end(void*, Machine&);
    static void volume_blocks(const Dos& d, const DirEntry& entry, u32& blocks, u32& used);
    static bool blank_writable(const Dos& d, VolumeId drive);
    static bool fill_info_data(Dos& d, Bus& b, u32 lock_bptr, u32 id,
                               VolumeId zero_vol = kBootVolume);
    static void info(void* ctx, Machine& m);
    static void log_unknown_pkt(Dos& d, u32 action);
    static bool read_bstr_arg(Dos& d, Bus& b, u32 bstr_bptr, char* out, u32 max_len,
                              u32 too_big_err, u32 fail_res, bool allow_null);
    static bool resolve_from_lock(Dos& d, Bus& b, u32 base_lock, const char* name, VolumeId& vol,
                                  char (&resolved)[Dos::kMaxPath], u32& error,
                                  VolumeId zero_vol = kBootVolume);
    static bool ram_subtree_paths_fit(const RamFs& ram, u32 root);
    static void update_renamed_paths(Dos& d, Bus& b, VolumeId vol, u32 renamed_node);
    static u32 delete_resolved(Dos& d, VolumeId vol, const char* resolved);
    static bool delete_file_impl(Dos& d, Bus& b, u32 base_lock, const char* name,
                                 VolumeId zero_vol = kBootVolume);
    static void delete_file(void* ctx, Machine& m);
    static u32 rename_resolved(Dos& d, Bus& b, VolumeId old_vol, const char* old_resolved,
                               VolumeId new_vol, const char* new_resolved);
    static bool rename_impl(Dos& d, Bus& b, u32 old_lock, const char* old_name, u32 new_lock,
                            const char* new_name, VolumeId zero_vol = kBootVolume);
    static void rename_lvo(void* ctx, Machine& m);
    static u32 create_dir_resolved(Dos& d, VolumeId vol, const char* resolved, DirEntry& entry,
                                   char (&canonical)[Dos::kMaxPath]);
    static bool create_dir_impl(Dos& d, Bus& b, u32 base_lock, const char* name,
                                VolumeId zero_vol = kBootVolume);
    static void create_dir(void* ctx, Machine& m);
    static u32 set_protection_resolved(Dos& d, VolumeId vol, const char* resolved, u32 mask);
    static bool set_protection_impl(Dos& d, Bus& b, u32 base_lock, const char* name, u32 mask,
                                    VolumeId zero_vol = kBootVolume);
    static void set_protection(void* ctx, Machine& m);
    static void set_owner(void* ctx, Machine& m);
    static u32 set_comment_resolved(Dos& d, VolumeId vol, const char* resolved, const char* comment);
    static bool set_comment_impl(Dos& d, Bus& b, u32 base_lock, const char* name,
                                 const char* comment, VolumeId zero_vol = kBootVolume);
    static void set_comment(void* ctx, Machine& m);
    static bool set_file_date_impl(Dos& d, Bus& b, u32 base_lock, const char* name, u32 ds_addr,
                                   VolumeId zero_vol = kBootVolume);
    static void set_file_date(void* ctx, Machine& m);
    static void pkt_locate_object(Dos& d, Bus& b, u32 lock_bptr, u32 name_bstr, u32 mode,
                                  VolumeId zero_vol);
    static void send_pkt(void* ctx, Machine& m);
    static void reply_pkt(void* ctx, Machine& m);
    static void abort_pkt(void*, Machine&);
    static void run_packet(Dos& d, Machine& m, u32 packet, u32 port, u32 reply);
    static bool take_message(void* ctx, u32 port, u32 message);
    static void wait_pkt(void* ctx, Machine& m);
    static bool packet_file_slot(Dos& d, Bus& b, u32 slot, u32 length, VolumeId vol, u32& found);
    static void do_pkt(void* ctx, Machine& m);

    // --- loading ---------------------------------------------------------------

    static void unload(Dos& d, u32 seglist);
    class FileImage;
    static u32 alloc_longs(Dos& d, u32 longs);
    static void free_longs(Dos& d, u32 at);
    static bool attach_overlay(Dos& d, Bus& b, u32 seglist, const HunkNode& root,
                               const u8* table, const DirEntry& entry, VolumeId vol,
                               const char* path);
    static void detach_overlay(Dos& d, u32 seglist);
    static u32 load_overlay_node(Dos& d, u32 table_bptr, u32 fh);
    static void load_seg_lvo(void* ctx, Machine& m);
    static void unload_seg(void* ctx, Machine& m);
    static bool load_segment(void* ctx, const char* path, u32& seglist);

    // --- ReadArgs --------------------------------------------------------------

    static bool console_line(Dos& d, dos_detail::ArgLine& line);
    static bool is_question(const dos_detail::ArgLine& line);
    static void read_args(void* ctx, Machine& m);
    static void free_args(void* ctx, Machine& m);
    static void end_args_of(Dos& d, u32 owner, bool release);
    static void find_arg(void* ctx, Machine& m);
    struct ItemSource;
    static void read_item(void* ctx, Machine& m);

    // --- processes ---------------------------------------------------------

    struct ProcTags;
    static bool read_proc_tags(Bus& b, u32 list, ProcTags& t);

    struct SysTags {
        u32 input = 0;
        u32 output = 0;
        bool asynch = false;
    };

    static bool read_sys_tags(Bus& b, u32 list, SysTags& t);
    static u32 run_seg(Dos& d, Bus& b, u32 seglist, const char* args, u32 length, u32 input,
                       u32 output, u32 stack_bytes = Dos::kStackBytes);
    static void create_proc(void* ctx, Machine& m);
    static void create_new_proc(void* ctx, Machine& m);
    static void run_command_native(void* ctx, Machine& m);
    static bool split_redirects(const char* args, char (&clean)[Dos::kMaxArgs + 1],
                                char (&in)[Dos::kMaxPath], char (&out)[Dos::kMaxPath],
                                bool& append);
    static bool run_command_line(Dos& d, Bus& b, u32 command, u32 input, u32 output, bool asynch,
                                 u32& rc);
    static void tell_of_command(Dos& d, Bus& b, u32 output, const FailureText& text);
    static void system_tag_list(void* ctx, Machine& m);
    static void execute_native(void* ctx, Machine& m);
    static void cleanup_command(Dos& d, u32 process, u32 saved_current_dir,
                                u32 saved_dir_serial, u32 saved_home_dir,
                                u32 saved_cis, u32 saved_cos, u32 owner);
    static void free_paths(Dos& d, Dos::ProcContext& p);
};

inline Dos::ProcContext& Dos::cur() { return procs_[cur_index()]; }

inline u32 Dos::cur_owner() const {
    const u32 i = cur_index();
    return procs_[i].running ? i + 1 : 0;
}

inline Dos::ProcContext& Dos::context_for(u32 process) {
    const i32 index = process != 0 ? proc_index_.find(process) : -1;
    return procs_[index >= 0 ? static_cast<u32>(index) : 0];
}

inline const Dos::ProcContext& Dos::context_for(u32 process) const {
    const i32 index = process != 0 ? proc_index_.find(process) : -1;
    return procs_[index >= 0 ? static_cast<u32>(index) : 0];
}

}
