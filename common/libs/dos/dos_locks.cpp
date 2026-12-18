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

#include "dos_internal.hpp"

namespace hombre {

using namespace dos_detail;

// --- locks -----------------------------------------------------------------

void DosOps::init_lock_at(Dos& d, Bus& b, u32 at, VolumeId vol, u32 key, u32 access) {
    b.w32(at + fl_Link, 0);
    b.w32(at + fl_Key, key);
    b.w32(at + fl_Access, access == EXCLUSIVE_LOCK ? EXCLUSIVE_LOCK : SHARED_LOCK);
    b.w32(at + fl_Task, port_for_volume(d, vol));
    b.w32(at + fl_Volume, volume_node(d, vol) >> 2);
}

// The lowest user lock not in use, the table grown for it when all are;
// -1 when it cannot grow.
i64 DosOps::free_lock(Dos& d) {
    u32 slot = 0;
    while (slot < d.lock_chunks_.count() && d.lock_slots_[slot].used) {
        ++slot;
    }
    if (slot == d.lock_chunks_.count() &&
        !grow_table(d, d.lock_chunks_, d.lock_slots_, 0, u64{1} << 32)) {
        return -1;
    }
    return slot;
}

bool DosOps::alloc_user_lock(Dos& d, Bus& b, const char* path, const DirEntry& entry,
                             u32 access, u32& bptr_out, u32 owner) {
    const bool exclusive = access == EXCLUSIVE_LOCK;
    if (writable(d, entry.volume) && entry.header_block > 0 &&
        object_busy(d, entry.volume, entry.header_block, exclusive)) {
        fail(d, b, ERROR_OBJECT_IN_USE, 0);
        return false;
    }
    const i64 slot = free_lock(d);
    if (slot < 0) {
        no_memory_for(d, b, "lock");
        return false;
    }
    Dos::LockSlot& l = d.lock_slots_[slot];
    l.used = true;
    l.serial = ++d.lock_serial_;
    l.owner = owner;
    l.exclusive = exclusive;
    l.entry = entry;
    char canonical[Dos::kMaxPath];
    fs_canonical(d, entry.volume, path, canonical);
    copy_cstr(l.path, canonical, Dos::kMaxPath);
    retain_entry(d, entry);
    init_lock(d, b, static_cast<u32>(slot), entry.volume, l.entry.header_block, access);
    bptr_out = lock_bptr(d, static_cast<u32>(slot));
    return b.ok();
}

bool DosOps::free_user_lock(Dos& d, u32 bptr) {
    if (bptr == 0) {
        return true;
    }
    const i64 slot = lock_slot(d, bptr);
    if (slot < 0) {
        return false;
    }
    release_entry(d, d.lock_slots_[slot].entry);
    d.lock_slots_[slot].used = false;
    d.lock_slots_[slot].owner = 0;
    d.lock_slots_[slot].exclusive = false;
    return true;
}

void DosOps::lock(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        native::set_result(m, 0);
        return;
    }
    VolumeId vol = Dos::kVolDf0;
    char path[Dos::kMaxPath];
    DirEntry entry{};
    u32 error = 0;
    if (!locate(d, b, name, vol, path, entry, error)) {
        if (b.ok()) {
            fail(d, b, error, 0);
        }
        return;
    }
    u32 bptr = 0;
    if (alloc_user_lock(d, b, path, entry, m.cpu.d[2], bptr)) {
        native::set_result(m, bptr);
    }
}

void DosOps::unlock(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    const u32 bptr = m.cpu.d[1];
    if (!free_user_lock(d, bptr)) {
        LogLine().text("dos: UnLock of a bad lock ").hex(bptr).send();
    }
}

bool DosOps::dup_lock_impl(Dos& d, Bus& b, u32 bptr) {
    if (bptr == 0) {
        native::set_result(b.machine(), 0);
        return true;
    }
    const Dos::LockSlot* from = find_lock_slot(d, bptr);
    if (from == nullptr) {
        fail(d, b, ERROR_INVALID_LOCK, 0);
        return false;
    }
    u32 copy_bptr = 0;
    if (alloc_user_lock(d, b, from->path, from->entry, SHARED_LOCK, copy_bptr)) {
        native::set_result(b.machine(), copy_bptr);
        return true;
    }
    return false;
}

void DosOps::dup_lock(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    dup_lock_impl(d, b, m.cpu.d[1]);
}

void DosOps::dup_lock_from_fh(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const i64 fslot = handle_slot(d, m.cpu.d[1]);
    if (fslot < 0) {
        fail(d, b, ERROR_INVALID_LOCK, 0);
        return;
    }
    const Dos::FileSlot& f = d.files_[fslot];
    if (f.stream != Dos::Stream::File) {
        fail(d, b, ERROR_ACTION_NOT_KNOWN, 0);
        return;
    }
    u32 bptr = 0;
    if (alloc_user_lock(d, b, f.path, f.entry, SHARED_LOCK, bptr)) {
        native::set_result(m, bptr);
    }
}

void DosOps::open_from_lock(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const i64 lslot = lock_slot(d, m.cpu.d[1]);
    if (lslot < 0) {
        fail(d, b, ERROR_INVALID_LOCK, 0);
        return;
    }
    Dos::LockSlot& l = d.lock_slots_[lslot];
    if (l.entry.is_dir) {
        fail(d, b, ERROR_OBJECT_WRONG_TYPE, 0);
        return;
    }
    const i64 fslot = free_handle(d);
    if (fslot < 0) {
        no_memory_for(d, b, "file handle");
        return;
    }
    open_slot(d, static_cast<u32>(fslot),
              make_file_slot(Dos::Stream::File, l.entry, l.path, d.cur_owner(),
                             l.exclusive));
    init_handle(d, b, static_cast<u32>(fslot), false);
    l.used = false;
    l.owner = 0;
    l.exclusive = false;
    native::set_result(m, handle_bptr(d, static_cast<u32>(fslot)));
}

void DosOps::parent_path_of(const char* path, char (&out)[Dos::kMaxPath]) {
    u32 slash = 0;
    bool has_slash = false;
    for (u32 i = 0; path[i] != '\0'; ++i) {
        if (path[i] == '/') {
            slash = i;
            has_slash = true;
        }
    }
    if (has_slash) {
        for (u32 i = 0; i < slash && i + 1 < Dos::kMaxPath; ++i) {
            out[i] = path[i];
        }
        out[slash < Dos::kMaxPath ? slash : Dos::kMaxPath - 1] = '\0';
    } else {
        out[0] = '\0';
    }
}

bool DosOps::lock_parent_of_path(Dos& d, Bus& b, VolumeId vol, const char* path) {
    char parent[Dos::kMaxPath];
    parent_path_of(path, parent);
    DirEntry entry{};
    const u32 err = fs_find(d, vol, parent, entry);
    if (err != 0) {
        fail(d, b, err, 0);
        return false;
    }
    u32 bptr = 0;
    if (alloc_user_lock(d, b, parent, entry, SHARED_LOCK, bptr)) {
        native::set_result(b.machine(), bptr);
        return true;
    }
    return false;
}

bool DosOps::parent_dir_impl(Dos& d, Bus& b, u32 bptr) {
    if (bptr == 0) {
        set_io_err(d, b, 0);
        native::set_result(b.machine(), 0);
        return true;
    }
    const Dos::LockSlot* from = find_lock_slot(d, bptr);
    if (from == nullptr) {
        fail(d, b, ERROR_INVALID_LOCK, 0);
        return false;
    }
    if (from->path[0] == '\0') {
        set_io_err(d, b, 0);
        native::set_result(b.machine(), 0);
        return true;
    }
    return lock_parent_of_path(d, b, from->entry.volume, from->path);
}

void DosOps::parent_dir(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    parent_dir_impl(d, b, m.cpu.d[1]);
}

void DosOps::parent_of_fh(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const i64 fslot = handle_slot(d, m.cpu.d[1]);
    if (fslot < 0) {
        fail(d, b, ERROR_INVALID_LOCK, 0);
        return;
    }
    const Dos::FileSlot& f = d.files_[fslot];
    if (f.stream != Dos::Stream::File) {
        fail(d, b, ERROR_ACTION_NOT_KNOWN, 0);
        return;
    }
    if (f.path[0] == '\0') {
        set_io_err(d, b, 0);
        native::set_result(m, 0);
        return;
    }
    lock_parent_of_path(d, b, f.entry.volume, f.path);
}

bool DosOps::same_lock_impl(Dos& d, Bus& b, u32 lock1, u32 lock2,
                            VolumeId zero_vol) {
    DirEntry e1{};
    DirEntry e2{};
    const char* p1 = nullptr;
    const char* p2 = nullptr;
    if (!lock_entry(d, b, lock1, e1, p1, zero_vol) ||
        !lock_entry(d, b, lock2, e2, p2, zero_vol)) {
        native::set_result(b.machine(), LOCK_DIFFERENT);
        return false;
    }
    u32 res = LOCK_DIFFERENT;
    if (e1.volume == e2.volume) {
        res = e1.header_block == e2.header_block ? LOCK_SAME : LOCK_SAME_VOLUME;
    }
    native::set_result(b.machine(), res);
    return true;
}

void DosOps::same_lock(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    same_lock_impl(d, b, m.cpu.d[1], m.cpu.d[2]);
}

// The volumes share a handler, or are partitions of one device unit.
bool DosOps::same_device_volumes(const Dos& d, VolumeId a, VolumeId b) {
    if (a == b) {
        return true;
    }
    if (!is_drive(a) || !is_drive(b)) {
        return false;
    }
    const u32 unit = d.drives_[a].info.unit;
    return unit != ~0u && unit == d.drives_[b].info.unit;
}

void DosOps::same_device(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    DirEntry e1{};
    DirEntry e2{};
    const char* p1 = nullptr;
    const char* p2 = nullptr;
    if (!lock_entry(d, b, m.cpu.d[1], e1, p1) ||
        !lock_entry(d, b, m.cpu.d[2], e2, p2)) {
        native::set_result(m, DOSFALSE);
        return;
    }
    native::set_result(m, same_device_volumes(d, e1.volume, e2.volume) ? DOSTRUE : DOSFALSE);
}

// Turns a lock or a file handle from shared to exclusive, or back: an
// exclusive use cannot be granted while another lock or file holds the
// object.
void DosOps::change_mode(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 type = m.cpu.d[1];
    const u32 object = m.cpu.d[2];
    const u32 newmode = m.cpu.d[3];
    if (newmode != SHARED_LOCK && newmode != EXCLUSIVE_LOCK) {
        fail(d, b, ERROR_BAD_NUMBER, DOSFALSE);
        return;
    }
    const bool exclusive = newmode == EXCLUSIVE_LOCK;
    if (type == CHANGE_LOCK) {
        const i64 slot = lock_slot(d, object);
        if (slot < 0) {
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            return;
        }
        Dos::LockSlot& l = d.lock_slots_[slot];
        if (exclusive &&
            object_busy(d, l.entry.volume, l.entry.header_block, true, &l)) {
            fail(d, b, ERROR_OBJECT_IN_USE, DOSFALSE);
            return;
        }
        l.exclusive = exclusive;
        native::set_result(m, DOSTRUE);
        return;
    }
    if (type == CHANGE_FH) {
        const i64 slot = handle_slot(d, object);
        if (slot < 0) {
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            return;
        }
        Dos::FileSlot& f = d.files_[slot];
        if (f.stream != Dos::Stream::File) {
            fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
            return;
        }
        if (exclusive &&
            object_busy(d, f.entry.volume, f.entry.header_block, true, nullptr, &f)) {
            fail(d, b, ERROR_OBJECT_IN_USE, DOSFALSE);
            return;
        }
        f.exclusive = exclusive;
        native::set_result(m, DOSTRUE);
        return;
    }
    fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
}

void DosOps::write_volume_path(Dos& d, Bus& b, VolumeId vol, const char* path, u32 buffer, u32 len) {
    if (buffer == 0 || len == 0 || (len & 0x80000000) != 0) {
        fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
        return;
    }
    const char* vname = path_volume_name(d, vol);
    const u32 vol_len = length_of(vname);
    const u32 path_len = length_of(path);
    const u32 total = vol_len + 1 + path_len;
    if (total + 1 > len) {
        fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
        return;
    }
    u32 at = 0;
    for (u32 i = 0; i < vol_len; ++i) {
        b.w8(buffer + at++, static_cast<u8>(vname[i]));
    }
    b.w8(buffer + at++, ':');
    for (u32 i = 0; i < path_len; ++i) {
        b.w8(buffer + at++, static_cast<u8>(path[i]));
    }
    b.w8(buffer + at, 0);
    if (b.ok()) {
        native::set_result(b.machine(), DOSTRUE);
    }
}

void DosOps::name_from_lock(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    DirEntry entry{};
    const char* path = nullptr;
    if (!lock_entry(d, b, m.cpu.d[1], entry, path)) {
        native::set_result(m, DOSFALSE);
        return;
    }
    write_volume_path(d, b, entry.volume, path, m.cpu.d[2], m.cpu.d[3]);
}

void DosOps::name_from_fh(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const i64 slot = handle_slot(d, m.cpu.d[1]);
    if (slot < 0) {
        fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
        return;
    }
    const Dos::FileSlot& f = d.files_[slot];
    if (f.stream != Dos::Stream::File) {
        fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
        return;
    }
    write_volume_path(d, b, f.entry.volume, f.path, m.cpu.d[2], m.cpu.d[3]);
}

void DosOps::current_dir(void* ctx, Machine& m) { select(m, of(ctx), pr_CurrentDir); }

// GetCurrentDir: the process's current directory lock itself, not a copy;
// 0 is the root of the boot volume, and no error.
void DosOps::get_current_dir(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 lock = b.r32(d.cur().process + pr_CurrentDir);
    if (b.ok()) {
        native::set_result(m, lock);
    }
}

// The entry and path of a lock; 0 is the root of zero_vol. False with IoErr
// set if it is not a lock.
bool DosOps::lock_entry(Dos& d, Bus& b, u32 bptr, DirEntry& entry, const char*& path,
                        VolumeId zero_vol) {
    d.refresh_overlays(b);
    if (bptr == 0) {
        path = "";
        const u32 err = fs_find(d, zero_volume(d, zero_vol), "", entry);
        if (err != 0) {
            set_io_err(d, b, err);
            return false;
        }
        return true;
    }
    const Dos::LockSlot* slot = find_lock_slot(d, bptr);
    if (slot == nullptr) {
        set_io_err(d, b, ERROR_INVALID_LOCK);
        return false;
    }
    entry = slot->entry;
    path = slot->path;
    return true;
}

// Fills a FileInfoBlock from an entry and its metadata.
// A filesystem answers an examine packet with BCPL strings: the name
// and comment in the FileInfoBlock get their length in front.
void DosOps::fib_to_bstrs(Bus& b, u32 fib) {
    const u32 fields[] = {fib_FileName, fib_Comment};
    const u32 room[] = {107, 79};
    for (u32 f = 0; f < 2; ++f) {
        const u32 at = fib + fields[f];
        u32 length = 0;
        while (length < room[f] && b.r8(at + length) != 0) {
            ++length;
        }
        for (u32 i = length; i > 0; --i) {
            b.w8(at + i, b.r8(at + i - 1));
        }
        b.w8(at, length);
    }
}

bool DosOps::fill_fib(Dos& d, Bus& b, u32 fib, const DirEntry& entry) {
    FsMeta meta{};
    const u32 err = fs_meta(d, entry, meta);
    if (err != 0) {
        set_io_err(d, b, err);
        return false;
    }
    b.w32(fib + fib_DiskKey, entry.header_block);
    b.w32(fib + fib_DirEntryType, meta.type);
    u32 i = 0;
    for (; entry.name[i] != '\0' && i < 107; ++i) {
        b.w8(fib + fib_FileName + i, static_cast<u8>(entry.name[i]));
    }
    b.w8(fib + fib_FileName + i, 0);
    b.w32(fib + fib_Protection, meta.protection);
    b.w32(fib + fib_EntryType, meta.type);
    b.w32(fib + fib_Size, meta.size);
    b.w32(fib + fib_NumBlocks, meta.num_blocks);
    b.w32(fib + fib_DateStamp + ds_Days, meta.days);
    b.w32(fib + fib_DateStamp + ds_Minute, meta.minute);
    b.w32(fib + fib_DateStamp + ds_Tick, meta.tick);
    for (u32 k = 0; k < meta.comment_len; ++k) {
        b.w8(fib + fib_Comment + k, static_cast<u8>(meta.comment[k]));
    }
    b.w8(fib + fib_Comment + meta.comment_len, 0);
    b.w16(fib + fib_OwnerUID, meta.owner >> 16);
    b.w16(fib + fib_OwnerGID, meta.owner & 0xFFFF);
    return b.ok();
}

bool DosOps::examine_impl(Dos& d, Bus& b, u32 lock_bptr, u32 fib,
                          VolumeId zero_vol) {
    DirEntry entry{};
    const char* path = nullptr;
    if (!lock_entry(d, b, lock_bptr, entry, path, zero_vol)) {
        native::set_result(b.machine(), DOSFALSE);
        return false;
    }
    const bool ok = fill_fib(d, b, fib, entry);
    native::set_result(b.machine(), ok ? DOSTRUE : DOSFALSE);
    return ok;
}

void DosOps::examine(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    examine_impl(d, b, m.cpu.d[1], m.cpu.d[2]);
}

void DosOps::examine_fh(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const i64 slot = handle_slot(d, m.cpu.d[1]);
    if (slot < 0) {
        fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
        return;
    }
    const Dos::FileSlot& f = d.files_[slot];
    if (f.stream != Dos::Stream::File) {
        fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
        return;
    }
    const bool ok = fill_fib(d, b, m.cpu.d[2], f.entry);
    native::set_result(m, ok ? DOSTRUE : DOSFALSE);
}

// Finds the entry after the one with header block `after` in listing
// order, or the first when `after` is the directory itself.
struct DosOps::NextEntry {
    u32 after;
    bool first;
    bool seen;
    bool found;
    DirEntry entry;

    static void visit(void* ctx, const DirEntry& e) {
        NextEntry& n = *static_cast<NextEntry*>(ctx);
        if (n.found) {
            return;
        }
        if (n.first || n.seen) {
            n.entry = e;
            n.found = true;
            return;
        }
        n.seen = e.header_block == n.after;
    }
};

bool DosOps::ex_next_impl(Dos& d, Bus& b, u32 lock_bptr, u32 fib,
                          VolumeId zero_vol) {
    DirEntry dir{};
    const char* path = nullptr;
    if (!lock_entry(d, b, lock_bptr, dir, path, zero_vol)) {
        native::set_result(b.machine(), DOSFALSE);
        return false;
    }
    const u32 after = b.r32(fib + fib_DiskKey);
    if (!b.ok()) {
        return false;
    }
    if (!dir.is_dir) {
        fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
        return false;
    }
    const bool first = after == dir.header_block ||
                       (ram_fs_of(d, dir.volume) != nullptr && !is_overlay_key(after));
    NextEntry next{after, first, false, false, DirEntry{}};
    const u32 err = fs_list_from(d, dir, path, after,
                                 after == dir.header_block || after == 0,
                                 NextEntry::visit, &next);
    if (err != 0) {
        fail(d, b, err, DOSFALSE);
        return false;
    }
    if (!next.found) {
        fail(d, b, ERROR_NO_MORE_ENTRIES, DOSFALSE);
        return false;
    }
    const bool ok = fill_fib(d, b, fib, next.entry);
    native::set_result(b.machine(), ok ? DOSTRUE : DOSFALSE);
    return ok;
}

void DosOps::ex_next(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    ex_next_impl(d, b, m.cpu.d[1], m.cpu.d[2]);
}

}
