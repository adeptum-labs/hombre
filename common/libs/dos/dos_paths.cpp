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

#include "../con_handler.hpp"

namespace hombre {

using namespace dos_detail;

namespace {

constexpr u32 kMaxAssignDepth = 8;

}

// --- names and paths ---------------------------------------------------

// Reads a guest name; false if it faults (b.ok() is then false) or is
// longer than dos takes, which sets IoErr.
bool DosOps::read_name(Dos& d, Bus& b, u32 addr, char (&name)[kMaxName]) {
    if (b.string(addr, name, kMaxName)) {
        return true;
    }
    if (b.ok()) {
        set_io_err(d, b, ERROR_INVALID_COMPONENT_NAME);
    }
    return false;
}

void DosOps::release_lock(Dos& d, u32 bptr) {
    if (bptr == 0) {
        return;
    }
    const i64 user = lock_slot(d, bptr);
    if (user >= 0) {
        release_entry(d, d.lock_slots_[user].entry);
        d.lock_slots_[user].used = false;
        d.lock_slots_[user].owner = 0;
        d.lock_slots_[user].exclusive = false;
        return;
    }
    const i64 assign = assign_lock_slot(d, bptr);
    if (assign >= 0) {
        release_entry(d, d.assign_lock_slots_[assign].entry);
        d.assign_lock_slots_[assign].used = false;
        d.assign_lock_slots_[assign].owner = 0;
        d.assign_lock_slots_[assign].exclusive = false;
    }
}

bool DosOps::alloc_assign_lock(Dos& d, Bus& b, const char* path, const DirEntry& entry,
                               u32& out_bptr) {
    if (ram_fs_of(d, entry.volume) != nullptr && entry.header_block > 0 &&
        ram_node_busy(d, entry.volume, entry.header_block - 1, false)) {
        return false;
    }
    for (u32 i = 0; i < Dos::kMaxAssignLocks; ++i) {
        if (!d.assign_lock_slots_[i].used) {
            Dos::LockSlot& l = d.assign_lock_slots_[i];
            l.used = true;
            l.owner = 0;
            l.exclusive = false;
            l.entry = entry;
            char canonical[Dos::kMaxPath];
            fs_canonical(d, entry.volume, path, canonical);
            copy_cstr(l.path, canonical, Dos::kMaxPath);
            retain_entry(d, entry);
            init_lock_at(d, b, d.assign_locks_ + i * fl_SIZEOF, entry.volume,
                         entry.header_block, SHARED_LOCK);
            out_bptr = assign_lock_bptr(d, i);
            return b.ok();
        }
    }
    return false;
}

// The volumes of the disks in the drives (floppy drives, then hard disk
// partitions), of the mounted archives and RAM:, the devices DF0: to DF3:
// and of the hard disk partitions, of the archives, RAM: and the assigns;
// DosInfo's list starts at the first of them.
void DosOps::relink_dos_list(Dos& d, Bus& b) {
    ++d.names_changed_;
    u32 prev = 0;
    auto link = [&](u32 node) {
        if (prev == 0) {
            b.w32(d.block_ + kInfoAt + di_DevInfo, node >> 2);
        } else {
            b.w32(prev + dol_Next, node >> 2);
        }
        prev = node;
    };
    for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
        if (d.drives_[i].has_disk) {
            link(d.volume_node_[i]);
        }
    }
    for (VolumeId v = d.next_archive_volume(kNoVolume); v != kNoVolume;
         v = d.next_archive_volume(v)) {
        link(d.archives_[v - Dos::kVolFirstArchive].volume_node);
    }
    link(d.ram_volume_node_);
    for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
        if (has_device(d, i)) {
            link(d.device_node_[i]);
        }
    }
    for (VolumeId v = d.next_archive_volume(kNoVolume); v != kNoVolume;
         v = d.next_archive_volume(v)) {
        link(d.archives_[v - Dos::kVolFirstArchive].device_node);
    }
    link(d.ram_device_node_);
    for (const Dos::AssignEntry& e : d.assigns_) {
        if (e.node != 0) {
            b.w32(prev + dol_Next, e.node >> 2);
            prev = e.node;
        }
    }
    for (const Dos::UserEntry& e : d.user_entries_) {
        b.w32(prev + dol_Next, e.node >> 2);
        prev = e.node;
    }
    b.w32(prev + dol_Next, 0);
}

bool DosOps::build_assign_node(Dos& d, Bus& b, Dos::AssignEntry& e) {
    const u32 name_len = length_of(e.name);
    const u32 bstr_bytes = align4(1 + name_len + 1);
    u32 extra_bytes = 0;
    if (e.type == DLT_LATE || e.type == DLT_NONBINDING) {
        extra_bytes = align4(length_of(e.path) + 1);
    } else if (e.type == DLT_DIRECTORY && e.dir_count > 1) {
        extra_bytes = (e.dir_count - 1) * AssignList_SIZEOF;
    }
    const u32 total = DosList_SIZEOF + bstr_bytes + extra_bytes;
    const u32 node = d.exec_->alloc_mem(total, MEMF_PUBLIC | MEMF_CLEAR);
    if (node == 0) {
        return false;
    }
    b.w32(node + dol_Next, 0);
    b.w32(node + dol_Type, e.type);
    u32 task = d.port_[0];
    if (e.type == DLT_DIRECTORY && e.dir_count > 0) {
        const Dos::LockSlot* slot = find_lock_slot(d, e.locks[0]);
        if (slot != nullptr) {
            task = port_for_volume(d, slot->entry.volume);
        }
    }
    b.w32(node + dol_Task, task);
    const u32 bstr_at = node + DosList_SIZEOF;
    put_bstr(b, bstr_at, e.name, kMaxComponent);
    b.w32(node + dol_Name, bstr_at >> 2);
    if (e.type == DLT_LATE || e.type == DLT_NONBINDING) {
        const u32 path_at = bstr_at + bstr_bytes;
        put_string(b, path_at, e.path);
        b.w32(node + dol_AssignName, path_at);
    } else {
        b.w32(node + dol_Lock, e.locks[0]);
        if (e.dir_count > 1) {
            const u32 list_at = bstr_at + bstr_bytes;
            b.w32(node + dol_List, list_at);
            for (u32 i = 1; i < e.dir_count; ++i) {
                const u32 al_at = list_at + (i - 1) * AssignList_SIZEOF;
                const u32 next_al = (i + 1 < e.dir_count) ? (al_at + AssignList_SIZEOF) : 0;
                b.w32(al_at + al_Next, next_al);
                b.w32(al_at + al_Lock, e.locks[i]);
            }
        }
    }
    if (!b.ok()) {
        d.exec_->free_mem(node, total);
        return false;
    }
    if (e.node != 0) {
        d.exec_->free_mem(e.node, e.node_bytes);
    }
    e.node = node;
    e.node_bytes = total;
    return true;
}

bool DosOps::add_default_assign(Dos& d, Bus& b, const char* name, const char* lock_path,
                                const DirEntry& entry, bool& table_full_out) {
    table_full_out = false;
    Dos::AssignEntry* e = d.assigns_.add();
    if (e == nullptr) {
        table_full_out = true;
        return false;
    }
    u32 lock_bptr = 0;
    if (!alloc_assign_lock(d, b, lock_path, entry, lock_bptr)) {
        d.assigns_.remove(e);
        return false;
    }
    e->type = DLT_DIRECTORY;
    copy_cstr(e->name, name, sizeof e->name);
    e->dir_count = 1;
    e->locks[0] = lock_bptr;
    if (!build_assign_node(d, b, *e)) {
        release_lock(d, lock_bptr);
        d.assigns_.remove(e);
        return false;
    }
    return true;
}

void DosOps::copy_entry_meta(Dos& d, const DirEntry& entry, u32 dst_node) {
    FsMeta meta{};
    if (fs_meta(d, entry, meta) != 0) {
        return;
    }
    char comment[RamFs::kMaxComment + 1];
    const u32 clen =
        meta.comment_len < RamFs::kMaxComment ? meta.comment_len : RamFs::kMaxComment;
    for (u32 i = 0; i < clen; ++i) {
        comment[i] = meta.comment[i];
    }
    comment[clen] = '\0';
    d.ram_.set_protection(dst_node, meta.protection);
    d.ram_.set_comment(dst_node, comment);
    d.ram_.set_date(dst_node, meta.days, meta.minute, meta.tick);
}

bool DosOps::copy_envarc_file(Dos& d, const DirEntry& entry, u32 dst_dir, bool& failed) {
    u32 file_node = RamFs::kNone;
    const u32 c_err = d.ram_.create_file(dst_dir, entry.name, file_node);
    if (c_err != 0) {
        log_envarc_copy_failure(failed, c_err);
        return false;
    }
    u8 buf[512];
    u32 offset = 0;
    while (offset < entry.size) {
        u32 want = entry.size - offset;
        if (want > sizeof buf) {
            want = sizeof buf;
        }
        u32 got = 0;
        const FsError r_err =
            adf_read(d.drives_[d.boot_vol_].volume, entry, offset, buf, want, got);
        if (r_err != FsError::Ok || got == 0) {
            d.ram_.remove(file_node);
            log_envarc_copy_failure(
                failed, r_err != FsError::Ok ? io_error_of(r_err) : ERROR_NOT_A_DOS_DISK);
            return false;
        }
        const u32 w_err = d.ram_.write(file_node, offset, buf, got);
        if (w_err != 0) {
            d.ram_.remove(file_node);
            log_envarc_copy_failure(failed, w_err);
            return false;
        }
        offset += got;
    }
    copy_entry_meta(d, entry, file_node);
    return true;
}

void DosOps::copy_envarc_visitor(void* ctx, const DirEntry& entry) {
    EnvarcCopy& c = *static_cast<EnvarcCopy*>(ctx);
    if (c.failed) {
        return;
    }
    if (entry.is_dir) {
        if (c.depth + 1 >= 16) {
            log_envarc_copy_failure(c.failed, ERROR_TOO_MANY_LEVELS);
            return;
        }
        char sub_path[Dos::kMaxPath];
        u32 pos = 0;
        for (u32 i = 0; c.src_dir[i] != '\0'; ++i) {
            if (pos + 2 >= Dos::kMaxPath) {
                log_envarc_copy_failure(c.failed, ERROR_INVALID_COMPONENT_NAME);
                return;
            }
            sub_path[pos++] = c.src_dir[i];
        }
        if (pos != 0) {
            sub_path[pos++] = '/';
        }
        for (u32 i = 0; entry.name[i] != '\0'; ++i) {
            if (pos + 1 >= Dos::kMaxPath) {
                log_envarc_copy_failure(c.failed, ERROR_INVALID_COMPONENT_NAME);
                return;
            }
            sub_path[pos++] = entry.name[i];
        }
        sub_path[pos] = '\0';

        u32 sub_dir = RamFs::kNone;
        const u32 d_err = c.d->ram_.create_dir(c.dst_dir, entry.name, sub_dir);
        if (d_err != 0) {
            log_envarc_copy_failure(c.failed, d_err);
            return;
        }
        copy_entry_meta(*c.d, entry, sub_dir);
        copy_envarc_dir(*c.d, sub_path, sub_dir, c.depth + 1, c.failed);
        return;
    }
    copy_envarc_file(*c.d, entry, c.dst_dir, c.failed);
}

void DosOps::copy_envarc_dir(Dos& d, const char* src_dir, u32 dst_dir, u32 depth, bool& failed) {
    EnvarcCopy ctx{&d, src_dir, dst_dir, depth, failed};
    const u32 err = list_drive(d, d.boot_vol_, src_dir, copy_envarc_visitor, &ctx);
    failed = ctx.failed;
    if (err != 0 && !failed) {
        log_envarc_copy_failure(failed, err);
    }
}

bool DosOps::resolve_late_assign(Dos& d, Bus& b, Dos::AssignEntry& e, u32& error, u32 depth,
                                 u32 process) {
    char target[Dos::kMaxPath];
    copy_cstr(target, e.path, Dos::kMaxPath);
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    if (!resolve(d, b, target, vol, resolved, error, depth, process)) {
        return false;
    }
    // Another resolution may have bound the assign while this call
    // resolved its path.
    if (e.type != DLT_LATE) {
        return true;
    }
    DirEntry entry{};
    const u32 err = fs_find(d, vol, resolved, entry);
    if (err != 0) {
        error = err;
        return false;
    }
    if (!entry.is_dir) {
        error = ERROR_OBJECT_WRONG_TYPE;
        return false;
    }
    // The assign binds only where nobody else holds the DOS list, which
    // binding changes; until then it is followed as a nonbinding one.
    LockSet locks(*d.exec_);
    u32 semaphores[3];
    const u32 count = dos_list_semaphores(d, LDF_ALL | LDF_ENTRY, semaphores);
    for (u32 i = 0; i < count; ++i) {
        locks.add(semaphores[i]);
    }
    if (!locks.attempt()) {
        return true;
    }
    u32 lock_bptr = 0;
    if (!alloc_assign_lock(d, b, resolved, entry, lock_bptr)) {
        error = (ram_fs_of(d, entry.volume) != nullptr && entry.header_block > 0 &&
                 ram_node_busy(d, entry.volume, entry.header_block - 1, false))
                    ? ERROR_OBJECT_IN_USE
                    : ERROR_NO_FREE_STORE;
        return false;
    }
    char saved_path[Dos::kMaxPath];
    copy_cstr(saved_path, e.path, Dos::kMaxPath);
    e.type = DLT_DIRECTORY;
    e.dir_count = 1;
    e.locks[0] = lock_bptr;
    e.path[0] = '\0';
    if (!build_assign_node(d, b, e)) {
        release_lock(d, lock_bptr);
        e.type = DLT_LATE;
        e.dir_count = 0;
        copy_cstr(e.path, saved_path, Dos::kMaxPath);
        error = ERROR_NO_FREE_STORE;
        return false;
    }
    relink_dos_list(d, b);
    return b.ok();
}

void DosOps::file_part(void*, Machine& m) {
    Bus b(m);
    const u32 path = m.cpu.d[1];
    if (path == 0) {
        native::set_result(m, 0);
        return;
    }
    u32 last = path;
    for (u32 i = 0; i < kMaxName * 4; ++i) {
        const u32 c = b.r8(path + i);
        if (!b.ok()) {
            return;
        }
        if (c == 0) {
            break;
        }
        if (c == '/' || c == ':') {
            last = path + i + 1;
        }
    }
    native::set_result(m, last);
}

void DosOps::path_part(void*, Machine& m) {
    Bus b(m);
    const u32 path = m.cpu.d[1];
    if (path == 0) {
        native::set_result(m, 0);
        return;
    }
    u32 last = path;
    for (u32 i = 0; i < kMaxName * 4; ++i) {
        const u32 c = b.r8(path + i);
        if (!b.ok()) {
            return;
        }
        if (c == 0) {
            break;
        }
        if (c == ':') {
            last = path + i + 1;
        } else if (c == '/') {
            last = path + i;
        }
    }
    native::set_result(m, last);
}

// The next component of name from oldpos, cut at separator, in a buffer
// of size bytes: the position after the separator, or -1 with the rest of
// the name when there is none. The buffer keeps size-1 bytes of the
// component at most.
void DosOps::split_name(void*, Machine& m) {
    Bus b(m);
    const u32 name = m.cpu.d[1];
    const u8 separator = static_cast<u8>(m.cpu.d[2]);
    const u32 buf = m.cpu.d[3];
    const i32 size = static_cast<i32>(m.cpu.d[5]);
    if (name == 0 || buf == 0 || size <= 0) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    u32 in = m.cpu.d[4];
    u32 out = 0;
    const u32 room = static_cast<u32>(size) - 1;
    u32 c = 0;
    for (;;) {
        c = b.r8(name + in);
        if (!b.ok()) {
            return;
        }
        if (c == 0 || c == separator) {
            break;
        }
        if (out < room) {
            b.w8(buf + out++, c);
        }
        ++in;
    }
    b.w8(buf + out, 0);
    if (!b.ok()) {
        return;
    }
    native::set_result(m, c == separator ? in + 1 : 0xFFFFFFFF);
}

void DosOps::add_part(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 dirname = m.cpu.d[1];
    const u32 filename = m.cpu.d[2];
    const u32 size = m.cpu.d[3];
    if (dirname == 0 || filename == 0 || size == 0 || (size & 0x80000000) != 0) {
        fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
        return;
    }
    constexpr u32 kAddPartMax = 1024;
    const u32 limit = size < kAddPartMax ? size : kAddPartMax;
    char fn[kAddPartMax];
    u32 fn_len = 0;
    bool has_colon = false;
    for (;;) {
        if (fn_len >= limit) {
            fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
            return;
        }
        const u32 c = b.r8(filename + fn_len);
        if (!b.ok()) {
            return;
        }
        fn[fn_len] = static_cast<char>(c);
        if (c == 0) {
            break;
        }
        if (c == ':') {
            has_colon = true;
        }
        ++fn_len;
    }
    if (has_colon) {
        for (u32 i = 0; i <= fn_len; ++i) {
            b.w8(dirname + i, static_cast<u8>(fn[i]));
        }
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
        return;
    }
    u32 dir_len = 0;
    u32 last_ch = 0;
    for (;;) {
        if (dir_len >= limit) {
            fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
            return;
        }
        const u32 c = b.r8(dirname + dir_len);
        if (!b.ok()) {
            return;
        }
        if (c == 0) {
            break;
        }
        last_ch = c;
        ++dir_len;
    }
    if (fn_len == 0) {
        native::set_result(m, DOSTRUE);
        return;
    }
    const bool need_slash = dir_len > 0 && last_ch != ':' && last_ch != '/';
    const u32 total = dir_len + (need_slash ? 1 : 0) + fn_len;
    if (total + 1 > size) {
        fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
        return;
    }
    u32 at = dir_len;
    if (need_slash) {
        b.w8(dirname + at++, '/');
    }
    for (u32 i = 0; i <= fn_len; ++i) {
        b.w8(dirname + at + i, static_cast<u8>(fn[i]));
    }
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

void DosOps::is_file_system(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    if (m.cpu.d[1] == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        native::set_result(m, DOSFALSE);
        return;
    }
    if (is_console(name) || is_con_name(name)) {
        native::set_result(m, DOSFALSE);
        return;
    }
    u32 colon = 0;
    while (name[colon] != '\0' && name[colon] != ':') {
        ++colon;
    }
    if (name[colon] != ':') {
        native::set_result(m, DOSTRUE);
        return;
    }
    if (is_mounted_device(d, name, colon)) {
        native::set_result(m, DOSTRUE);
        return;
    }
    // PROGDIR: is a device for a process whose program has a home
    // directory, unless an assign of that name is what it means.
    const u32 home = b.r32(d.cur().process + pr_HomeDir);
    if (b.ok() && home != 0 && find_assign(d, name, colon) == nullptr &&
        same_name(name, colon, "PROGDIR")) {
        native::set_result(m, DOSTRUE);
        return;
    }
    fail(d, b, ERROR_DEVICE_NOT_MOUNTED, DOSFALSE);
}

bool DosOps::apply_relative_path(const char* base, const char* rest,
                                 char (&out)[Dos::kMaxPath], u32& error) {
    u32 at = 0;
    for (; base[at] != '\0'; ++at) {
        if (at + 1 >= Dos::kMaxPath) {
            error = ERROR_INVALID_COMPONENT_NAME;
            return false;
        }
        out[at] = base[at];
    }
    // Each '/' that does not end a name goes up one level.
    u32 i = 0;
    while (rest[i] != '\0') {
        if (rest[i] == '/') {
            if (at == 0) {
                error = ERROR_OBJECT_NOT_FOUND;  // nothing above the root
                return false;
            }
            while (at > 0 && out[at - 1] != '/') {
                --at;
            }
            if (at > 0) {
                --at;  // the separator before the name dropped
            }
            ++i;
            continue;
        }
        u32 length = 0;
        while (rest[i + length] != '\0' && rest[i + length] != '/') {
            if (rest[i + length] == ':') {
                error = ERROR_INVALID_COMPONENT_NAME;
                return false;
            }
            ++length;
        }
        if (length > kMaxComponent || at + 1 + length + 1 > Dos::kMaxPath) {
            error = ERROR_INVALID_COMPONENT_NAME;
            return false;
        }
        if (at != 0) {
            out[at++] = '/';
        }
        for (u32 k = 0; k < length; ++k) {
            out[at++] = rest[i + k];
        }
        i += length;
        if (rest[i] == '/') {
            ++i;  // the separator after a name
        }
    }
    out[at] = '\0';
    return true;
}

// Turns an AmigaDOS name into a volume and a path from that volume's root,
// its components separated by '/'. A name with a device starts where the
// volume, device or assign points; one without starts at the current
// directory. The order in which it reads a device name must stay the same
// as archive_name_reached.
//
// With fixed, as the built-in files' directories are looked up, nothing
// changes on the way and the answer is the same for every process: a
// late assign is followed without being bound, and a name that starts
// at a current directory, here or in an assign, is not found.
bool DosOps::resolve(Dos& d, Bus& b, const char* name, VolumeId& vol, char (&out)[Dos::kMaxPath],
                     u32& error, u32 depth, u32 process, bool fixed) {
    if (!fixed) {
        d.refresh_overlays(b);
    }
    Dos::ProcContext& p = process != 0 ? d.context_for(process) : d.cur();
    if (depth >= kMaxAssignDepth) {
        error = ERROR_TOO_MANY_LEVELS;
        return false;
    }
    u32 colon = 0;
    while (name[colon] != '\0' && name[colon] != ':') {
        ++colon;
    }
    if (fixed && (name[colon] != ':' || colon == 0)) {
        error = ERROR_OBJECT_NOT_FOUND;
        return false;
    }
    // A window is no directory: CON: and RAW: take no locks.
    if (name[colon] == ':' && is_con_name(name)) {
        error = ERROR_ACTION_NOT_KNOWN;
        return false;
    }
    if (name[colon] == ':') {
        const char* rest = name + colon + 1;
        if (colon == 0) {
            const u32 current = b.r32(p.process + pr_CurrentDir);
            if (!b.ok()) {
                return false;
            }
            vol = d.boot_vol_;
            if (current != 0) {
                const Dos::LockSlot* slot = find_lock_slot(d, current);
                if (slot == nullptr) {
                    error = ERROR_INVALID_LOCK;
                    return false;
                }
                vol = slot->entry.volume;
            }
            return apply_relative_path("", rest, out, error);
        }
        VolumeId drive = 0;
        const auto on_drive = [&]() {
            if (!d.drives_[drive].has_disk) {
                error = no_volume_error(d, drive);
                return false;
            }
            vol = drive;
            return apply_relative_path("", rest, out, error);
        };
        if (drive_of_volume(d, name, colon, drive)) {
            return on_drive();
        }
        if (drive_of_device(d, name, colon, drive)) {
            return on_drive();
        }
        // Devices and assigns answer before the name of an archive's volume,
        // so an archive called Libs does not take LIBS: from the system.
        const VolumeId device_archive = archive_of_device(d, name, colon);
        if (device_archive != kNoVolume) {
            vol = device_archive;
            return apply_relative_path("", rest, out, error);
        }
        if (same_name(name, colon, "Ram Disk") || same_name(name, colon, "RAM")) {
            vol = Dos::kVolRam;
            return apply_relative_path("", rest, out, error);
        }
        Dos::AssignEntry* assign = find_assign(d, name, colon);
        if (assign == nullptr && same_name(name, colon, kRomFontsName)) {
            vol = Dos::kVolRomFonts;
            return apply_relative_path("", rest, out, error);
        }
        // PROGDIR: is the directory of the program pr_HomeDir holds.
        if (assign == nullptr && same_name(name, colon, "PROGDIR")) {
            const u32 home = b.r32(p.process + pr_HomeDir);
            if (!b.ok()) {
                return false;
            }
            if (home == 0) {
                error = ERROR_DEVICE_NOT_MOUNTED;
                return false;
            }
            const Dos::LockSlot* slot = find_lock_slot(d, home);
            if (slot == nullptr) {
                error = ERROR_INVALID_LOCK;
                return false;
            }
            vol = slot->entry.volume;
            return apply_relative_path(slot->path, rest, out, error);
        }
        if (assign == nullptr) {
            const VolumeId named_archive = archive_of_volume(d, name, colon);
            if (named_archive != kNoVolume) {
                vol = named_archive;
                return apply_relative_path("", rest, out, error);
            }
            error = ERROR_DEVICE_NOT_MOUNTED;
            return false;
        }
        Dos::AssignEntry& e = *assign;
        if (e.type == DLT_LATE && !fixed &&
            !resolve_late_assign(d, b, e, error, depth + 1, process)) {
            return false;
        }
        if (e.type == DLT_NONBINDING || e.type == DLT_LATE) {
            VolumeId base_vol = Dos::kVolDf0;
            char base[Dos::kMaxPath];
            if (!resolve(d, b, e.path, base_vol, base, error, depth + 1, process, fixed)) {
                return false;
            }
            vol = base_vol;
            return apply_relative_path(base, rest, out, error);
        }
        if (e.dir_count == 0) {
            error = ERROR_DEVICE_NOT_MOUNTED;
            return false;
        }
        if (e.dir_count == 1) {
            const Dos::LockSlot* slot = find_lock_slot(d, e.locks[0]);
            if (slot == nullptr) {
                error = ERROR_INVALID_LOCK;
                return false;
            }
            vol = slot->entry.volume;
            return apply_relative_path(slot->path, rest, out, error);
        }
        for (u32 i = 0; i < e.dir_count; ++i) {
            const Dos::LockSlot* slot = find_lock_slot(d, e.locks[i]);
            if (slot == nullptr) {
                continue;
            }
            char cand[Dos::kMaxPath];
            u32 cand_err = 0;
            if (!apply_relative_path(slot->path, rest, cand, cand_err)) {
                if (cand_err == ERROR_INVALID_COMPONENT_NAME) {
                    error = cand_err;
                    return false;
                }
                continue;
            }
            DirEntry tmp{};
            if (fs_find(d, slot->entry.volume, cand, tmp) == 0) {
                vol = slot->entry.volume;
                copy_cstr(out, cand, Dos::kMaxPath);
                return true;
            }
        }
        const Dos::LockSlot* slot0 = find_lock_slot(d, e.locks[0]);
        if (slot0 == nullptr) {
            error = ERROR_INVALID_LOCK;
            return false;
        }
        vol = slot0->entry.volume;
        return apply_relative_path(slot0->path, rest, out, error);
    }
    const u32 current = b.r32(p.process + pr_CurrentDir);
    if (!b.ok()) {
        return false;
    }
    vol = d.boot_vol_;
    const char* base = "";
    if (current != 0) {
        const Dos::LockSlot* slot = find_lock_slot(d, current);
        if (slot == nullptr) {
            error = ERROR_INVALID_LOCK;
            return false;
        }
        vol = slot->entry.volume;
        base = slot->path;
    }
    return apply_relative_path(base, name, out, error);
}

// What name stands for, with its entry for a file or drawer; Missing,
// kept as IoErr, when there is nothing by that name.
Dos::TargetKind DosOps::find_named(Dos& d, const char* name, DirEntry& entry) {
    if (d.m_ == nullptr || name == nullptr) {
        return Dos::TargetKind::Missing;
    }
    Bus b(*d.m_);
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve_public(d, b, name, vol, resolved, error)) {
        return Dos::TargetKind::Missing;
    }
    if (resolved[0] == '\0') {
        return Dos::TargetKind::VolumeRoot;
    }
    const u32 err = fs_find(d, vol, resolved, entry);
    if (err != 0) {
        if (b.ok()) {
            d.set_last_error(err);
        }
        return Dos::TargetKind::Missing;
    }
    return entry.is_dir ? Dos::TargetKind::Dir : Dos::TargetKind::File;
}

// Resolves a name for a public call, keeping a failure as IoErr.
bool DosOps::resolve_public(Dos& d, Bus& b, const char* name, VolumeId& vol,
                            char (&out)[Dos::kMaxPath], u32& error) {
    if (resolve(d, b, name, vol, out, error)) {
        return true;
    }
    if (b.ok()) {
        d.set_last_error(error);
    }
    return false;
}

// Resolves a name and looks it up on the volume.
bool DosOps::locate(Dos& d, Bus& b, const char* name, VolumeId& vol, char (&path)[Dos::kMaxPath],
                    DirEntry& entry, u32& error, u32 process) {
    if (!resolve(d, b, name, vol, path, error, 0, process)) {
        return false;
    }
    const u32 err = fs_find(d, vol, path, entry);
    if (err != 0) {
        error = err;
        return false;
    }
    char canonical[Dos::kMaxPath];
    fs_canonical(d, vol, path, canonical);
    copy_cstr(path, canonical, Dos::kMaxPath);
    return true;
}

// The entry of a file that may be read; sets error and IoErr when name
// is none.
bool DosOps::locate_readable(Dos& d, const char* name, DirEntry& entry, u32& error) {
    Bus b(*d.m_);
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    if (!locate(d, b, name, vol, resolved, entry, error)) {
        if (b.ok()) {
            d.set_last_error(error);
        }
        return false;
    }
    if (entry.is_dir) {
        error = ERROR_OBJECT_WRONG_TYPE;
    } else if (const RamFs* fs = ram_fs_of(d, entry.volume);
               fs != nullptr && entry.header_block > 0 &&
               ram_denies(*fs, entry.header_block - 1, kFibfRead)) {
        error = ERROR_READ_PROTECTED;
    } else {
        return true;
    }
    d.set_last_error(error);
    return false;
}

}
