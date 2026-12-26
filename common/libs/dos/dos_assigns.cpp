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

#include "con_handler.hpp"

namespace hombre {

using namespace dos_detail;

namespace {

constexpr u32 kMaxDosEntries = 256;

}

// --- assigns and DosList -------------------------------------------------

// The semaphores of DosInfo that LockDosList takes for the flags, as on
// AmigaOS: the device lock for the list's entries, and the entry and
// delete locks when asked for. The number of them in out.
u32 DosOps::dos_list_semaphores(const Dos& d, u32 flags, u32 (&out)[3]) {
    const u32 info = d.block_ + kInfoAt;
    u32 count = 0;
    if ((flags & LDF_ALL) != 0 || (flags & (LDF_ENTRY | LDF_DELETE)) == 0) {
        out[count++] = info + di_DevLock;
    }
    if ((flags & LDF_ENTRY) != 0) {
        out[count++] = info + di_EntryLock;
    }
    if ((flags & LDF_DELETE) != 0) {
        out[count++] = info + di_DeleteLock;
    }
    return count;
}

// The semaphores a task's own Forbid waits for while another task holds
// one of them for writing (see Exec::add_forbid_gate): every one of
// DosInfo's that LockDosList takes. No other lock delays the Forbid.
u32 DosOps::forbid_gate_semaphores(void* ctx, u32* out, u32 max) {
    const Dos& d = of(ctx);
    if (d.m_ == nullptr || d.block_ == 0) {
        return 0;
    }
    u32 semaphores[3];
    const u32 count =
        std::min(dos_list_semaphores(d, LDF_ALL | LDF_ENTRY | LDF_DELETE, semaphores), max);
    for (u32 i = 0; i < count; ++i) {
        out[i] = semaphores[i];
    }
    return count;
}

// The locks a change of the list takes, one that takes nodes away the
// delete lock too. A program's call leaves out those its task holds
// already, as one that locked the list to change it does. Code that
// cannot wait runs as the task it interrupts, whose hold keeps it out.
void DosOps::list_change_locks(const Dos& d, bool removes, LockSet& locks) {
    const bool own = d.exec_->may_wait();
    u32 semaphores[3];
    const u32 count = dos_list_semaphores(
        d, LDF_ALL | LDF_ENTRY | (removes ? LDF_DELETE : 0), semaphores);
    for (u32 i = 0; i < count; ++i) {
        if (!own || !d.exec_->holds_semaphore(semaphores[i])) {
            locks.add(semaphores[i]);
        }
    }
}

bool DosOps::read_assign_name(Dos& d, Bus& b, u32 addr, char (&name)[32]) {
    if (addr == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return false;
    }
    char buf[kMaxName];
    if (!read_name(d, b, addr, buf)) {
        if (b.ok()) {
            native::set_result(b.machine(), DOSFALSE);
        }
        return false;
    }
    const u32 len = length_of(buf);
    if (len == 0 || len > kMaxComponent) {
        fail(d, b, ERROR_INVALID_COMPONENT_NAME, DOSFALSE);
        return false;
    }
    for (u32 i = 0; i < len; ++i) {
        if (buf[i] == ':' || buf[i] == '/') {
            fail(d, b, ERROR_INVALID_COMPONENT_NAME, DOSFALSE);
            return false;
        }
    }
    copy_cstr(name, buf, sizeof name);
    return true;
}

void DosOps::assign_lock(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char name[32];
    if (!read_assign_name(d, b, m.cpu.d[1], name)) {
        return;
    }
    const u32 lock_bptr = m.cpu.d[2];
    const u32 name_len = length_of(name);
    LockSet locks(*d.exec_);
    if (!take_dos_list(d, true, locks)) {
        return;
    }
    Dos::AssignEntry* existing = find_assign(d, name, name_len);
    if (lock_bptr == 0) {
        if (existing != nullptr) {
            for (u32 i = 0; i < existing->dir_count; ++i) {
                release_lock(d, existing->locks[i]);
            }
            if (existing->node != 0) {
                d.exec_->free_mem(existing->node, existing->node_bytes);
            }
            d.assigns_.remove(existing);
            relink_dos_list(d, b);
        }
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
        return;
    }
    if (is_volume_or_device(d, name, name_len)) {
        fail(d, b, ERROR_OBJECT_EXISTS, DOSFALSE);
        return;
    }
    const Dos::LockSlot* slot = find_lock_slot(d, lock_bptr);
    if (slot == nullptr) {
        fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
        return;
    }
    if (!slot->entry.is_dir) {
        fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
        return;
    }
    Dos::AssignEntry* target = existing;
    if (target == nullptr) {
        target = d.assigns_.add();
        if (target == nullptr) {
            table_full(d, b, "assign", Dos::kMaxAssigns);
            return;
        }
    }
    Dos::AssignEntry& e = *target;
    const Dos::AssignEntry saved = e;
    e.type = DLT_DIRECTORY;
    copy_cstr(e.name, name, sizeof e.name);
    e.dir_count = 1;
    e.locks[0] = lock_bptr;
    e.path[0] = '\0';
    if (!build_assign_node(d, b, e)) {
        if (existing != nullptr) {
            e = saved;
        } else {
            d.assigns_.remove(&e);
        }
        fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
        return;
    }
    const i64 user_lock = lock_slot(d, lock_bptr);
    if (user_lock >= 0) {
        d.lock_slots_[user_lock].owner = 0;
    }
    if (existing != nullptr) {
        for (u32 i = 0; i < saved.dir_count; ++i) {
            if (saved.locks[i] != lock_bptr) {
                release_lock(d, saved.locks[i]);
            }
        }
    }
    relink_dos_list(d, b);
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
    locks.release();
    if (b.ok() && is_env_name(name)) {
        seed_screenmode_prefs(d);
    }
}

// The Workbench screen opens in PAL High Res Laced with 256 colours,
// not in the High Res, four colours ScreenMode prefs assumes when no
// screenmode.prefs exists. Once ENV: is assigned, and if no saved
// prefs were copied there, a screenmode.prefs describing the screen as
// it is goes in, so ScreenMode and IPrefs see the real mode.
void DosOps::seed_screenmode_prefs(Dos& d) {
    constexpr char kPath[] = "ENV:Sys/screenmode.prefs";
    const u32 saved_error = d.last_error();
    if (d.examine(kPath).kind != Dos::TargetKind::Missing) {
        d.set_last_error(saved_error);
        return;
    }
    // FORM PREF: a PRHD header and a SCRM chunk (struct
    // ScreenModePrefs: four reserved longs, DisplayID, Width, Height,
    // Depth, Control). Width and Height ~0 are the mode's standard size.
    constexpr u32 kDisplayId = 0x00029004;
    constexpr u16 kStandard = 0xFFFF;
    constexpr u16 kDepth = 8;
    constexpr u16 kAutoScroll = 1;
    u8 data[4 + 4 + 4 + 8 + 6 + 8 + 28] = {};
    u32 at = 0;
    const auto put8 = [&](u32 v) { data[at++] = static_cast<u8>(v); };
    const auto put16 = [&](u32 v) {
        put8(v >> 8);
        put8(v);
    };
    const auto put32 = [&](u32 v) {
        put16(v >> 16);
        put16(v & 0xFFFF);
    };
    const auto id = [&](const char* four) {
        for (u32 i = 0; i < 4; ++i) {
            put8(static_cast<u8>(four[i]));
        }
    };
    id("FORM");
    put32(sizeof data - 8);
    id("PREF");
    id("PRHD");
    put32(6);
    at += 6;
    id("SCRM");
    put32(28);
    at += 16;
    put32(kDisplayId);
    put16(kStandard);
    put16(kStandard);
    put16(kDepth);
    put16(kAutoScroll);
    u32 error = 0;
    if (!d.write_file(kPath, data, sizeof data, error) && error == ERROR_DIR_NOT_FOUND) {
        // ENV: without a Sys drawer: make it, as the Startup-Sequence would.
        Bus b(*d.m_);
        VolumeId vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 parent_node = RamFs::kNone;
        u32 sys_node = RamFs::kNone;
        char parent[Dos::kMaxPath];
        const char* leaf = nullptr;
        if (resolve(d, b, "ENV:Sys", vol, resolved, error) && vol == Dos::kVolRam) {
            split_parent_and_leaf(resolved, parent, leaf);
            if (d.ram_.find_path(parent, parent_node) == 0 &&
                d.ram_.create_dir(parent_node, leaf, sys_node) == 0) {
                d.write_file(kPath, data, sizeof data, error);
            }
        }
    }
    d.set_last_error(saved_error);
}

void DosOps::assign_path_impl(Dos& d, Machine& m, u32 type) {
    Bus b(m);
    char name[32];
    if (!read_assign_name(d, b, m.cpu.d[1], name)) {
        return;
    }
    const u32 path_addr = m.cpu.d[2];
    if (path_addr == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    char path[Dos::kMaxPath];
    if (!b.string(path_addr, path, sizeof path)) {
        if (b.ok()) {
            fail(d, b, ERROR_INVALID_COMPONENT_NAME, DOSFALSE);
        }
        return;
    }
    const u32 name_len = length_of(name);
    LockSet locks(*d.exec_);
    if (!take_dos_list(d, true, locks)) {
        return;
    }
    if (is_volume_or_device(d, name, name_len)) {
        fail(d, b, ERROR_OBJECT_EXISTS, DOSFALSE);
        return;
    }
    Dos::AssignEntry* existing = find_assign(d, name, name_len);
    Dos::AssignEntry* target = existing;
    if (target == nullptr) {
        target = d.assigns_.add();
        if (target == nullptr) {
            table_full(d, b, "assign", Dos::kMaxAssigns);
            return;
        }
    }
    Dos::AssignEntry& e = *target;
    const Dos::AssignEntry saved = e;
    e.type = type;
    copy_cstr(e.name, name, sizeof e.name);
    e.dir_count = 0;
    copy_cstr(e.path, path, sizeof e.path);
    if (!build_assign_node(d, b, e)) {
        if (existing != nullptr) {
            e = saved;
        } else {
            d.assigns_.remove(&e);
        }
        fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
        return;
    }
    if (existing != nullptr) {
        for (u32 i = 0; i < saved.dir_count; ++i) {
            release_lock(d, saved.locks[i]);
        }
    }
    relink_dos_list(d, b);
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

void DosOps::assign_late(void* ctx, Machine& m) {
    assign_path_impl(of(ctx), m, DLT_LATE);
}

void DosOps::assign_path(void* ctx, Machine& m) {
    assign_path_impl(of(ctx), m, DLT_NONBINDING);
}

void DosOps::assign_add(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char name[32];
    if (!read_assign_name(d, b, m.cpu.d[1], name)) {
        return;
    }
    const u32 lock_bptr = m.cpu.d[2];
    LockSet locks(*d.exec_);
    if (!take_dos_list(d, false, locks)) {
        return;
    }
    const Dos::LockSlot* slot = find_lock_slot(d, lock_bptr);
    if (slot == nullptr) {
        fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
        return;
    }
    if (!slot->entry.is_dir) {
        fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
        return;
    }
    Dos::AssignEntry* found = find_assign(d, name, length_of(name));
    if (found == nullptr) {
        fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
        return;
    }
    Dos::AssignEntry& e = *found;
    if (e.type == DLT_LATE) {
        u32 error = 0;
        if (!resolve_late_assign(d, b, e, error, 1)) {
            if (b.ok()) {
                fail(d, b, error, DOSFALSE);
            }
            return;
        }
    }
    if (e.type != DLT_DIRECTORY) {
        fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
        return;
    }
    for (u32 i = 0; i < e.dir_count; ++i) {
        if (e.locks[i] == lock_bptr) {
            native::set_result(m, DOSTRUE);
            return;
        }
    }
    if (e.dir_count >= Dos::kMaxAssignDirs) {
        table_full(d, b, "assign directory", Dos::kMaxAssignDirs);
        return;
    }
    e.locks[e.dir_count++] = lock_bptr;
    if (!build_assign_node(d, b, e)) {
        --e.dir_count;
        fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
        return;
    }
    const i64 user_lock = lock_slot(d, lock_bptr);
    if (user_lock >= 0) {
        d.lock_slots_[user_lock].owner = 0;
    }
    relink_dos_list(d, b);
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

void DosOps::rem_assign_list(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char name[32];
    if (!read_assign_name(d, b, m.cpu.d[1], name)) {
        return;
    }
    LockSet locks(*d.exec_);
    if (!take_dos_list(d, true, locks)) {
        return;
    }
    const Dos::LockSlot* target = find_lock_slot(d, m.cpu.d[2]);
    if (target == nullptr) {
        fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
        return;
    }
    const u32 target_key = target->entry.header_block;
    const VolumeId target_vol = target->entry.volume;
    Dos::AssignEntry* found = find_assign(d, name, length_of(name));
    if (found == nullptr) {
        fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
        return;
    }
    Dos::AssignEntry& e = *found;
    if (e.type != DLT_DIRECTORY) {
        fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
        return;
    }
    i64 match = -1;
    for (u32 i = 0; i < e.dir_count; ++i) {
        const Dos::LockSlot* s = find_lock_slot(d, e.locks[i]);
        if (s != nullptr && s->entry.volume == target_vol &&
            s->entry.header_block == target_key) {
            match = static_cast<i64>(i);
            break;
        }
    }
    if (match < 0) {
        fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
        return;
    }
    const u32 removed_lock = e.locks[match];
    if (e.dir_count == 1) {
        release_lock(d, removed_lock);
        if (e.node != 0) {
            d.exec_->free_mem(e.node, e.node_bytes);
        }
        d.assigns_.remove(&e);
        relink_dos_list(d, b);
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
        return;
    }
    const Dos::AssignEntry saved = e;
    for (u32 i = static_cast<u32>(match); i + 1 < e.dir_count; ++i) {
        e.locks[i] = e.locks[i + 1];
    }
    --e.dir_count;
    if (!build_assign_node(d, b, e)) {
        e = saved;
        fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
        return;
    }
    release_lock(d, removed_lock);
    relink_dos_list(d, b);
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

void DosOps::free_dev_proc_ptr(Dos& d, Bus& b, u32 dvp) {
    if (dvp == 0) {
        return;
    }
    const u32 flags = b.r32(dvp + dvp_Flags);
    const u32 lock = b.r32(dvp + dvp_Lock);
    if (!b.ok()) {
        return;
    }
    if ((flags & DVPF_UNLOCK) != 0 && lock != 0) {
        release_lock(d, lock);
    }
    d.exec_->free_mem(native::guest_address(b.machine(), dvp), DevProc_SIZEOF);
}

void DosOps::free_device_proc(void* ctx, Machine& m) {
    Bus b(m);
    free_dev_proc_ptr(of(ctx), b, m.cpu.d[1]);
}

// DeviceProc(name D1): the old call. The port of the handler for the
// name, 0 for none; for a name in an assign IoErr is the assign's lock,
// else 0. D2 goes back as the caller had it once GetDeviceProc has
// taken it as no previous entry.
void DosOps::device_proc(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 saved_d2 = m.cpu.d[2];
    m.cpu.d[2] = 0;
    get_device_proc(ctx, m);
    m.cpu.d[2] = saved_d2;
    const u32 dvp = m.cpu.d[0];
    if (dvp == 0 || !b.ok()) {
        native::set_result(m, 0);
        return;
    }
    const u32 port = b.r32(dvp + dvp_Port);
    const u32 flags = b.r32(dvp + dvp_Flags);
    const u32 lock = b.r32(dvp + dvp_Lock);
    const bool keep_lock = (flags & DVPF_ASSIGN) != 0 && (flags & DVPF_UNLOCK) == 0;
    free_dev_proc_ptr(d, b, dvp);
    if (!b.ok()) {
        return;
    }
    set_io_err(d, b, keep_lock ? lock : 0);
    native::set_result(m, port);
}

void DosOps::get_device_proc(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    Dos::ProcContext& p = d.cur();
    const u32 last = m.cpu.d[2];
    if (last != 0) {
        const u32 flags = b.r32(last + dvp_Flags);
        const u32 lock = b.r32(last + dvp_Lock);
        const u32 dev_node = b.r32(last + dvp_DevNode);
        if (!b.ok()) {
            return;
        }
        if ((flags & DVPF_ASSIGN) != 0) {
            for (const Dos::AssignEntry& e : d.assigns_) {
                if (e.node != dev_node || e.type != DLT_DIRECTORY) {
                    continue;
                }
                for (u32 k = 0; k + 1 < e.dir_count; ++k) {
                    if (e.locks[k] == lock) {
                        const Dos::LockSlot* next_slot = find_lock_slot(d, e.locks[k + 1]);
                        const VolumeId next_vol =
                            next_slot != nullptr ? next_slot->entry.volume : Dos::kVolDf0;
                        b.w32(last + dvp_Port, port_for_volume(d, next_vol));
                        b.w32(last + dvp_Lock, e.locks[k + 1]);
                        if (b.ok()) {
                            native::set_result(m, last);
                        }
                        return;
                    }
                }
                break;
            }
        }
        free_dev_proc_ptr(d, b, last);
        if (b.ok()) {
            fail(d, b, ERROR_NO_MORE_ENTRIES, 0);
        }
        return;
    }
    if (m.cpu.d[1] == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, 0);
        return;
    }
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        if (b.ok()) {
            native::set_result(m, 0);
        }
        return;
    }
    u32 colon = 0;
    while (name[colon] != '\0' && name[colon] != ':') {
        ++colon;
    }
    u32 dvp_port = d.port_[0];
    u32 dvp_lock = 0;
    u32 dvp_flags = 0;
    u32 dvp_node = 0;
    if (name[colon] != ':') {
        const u32 current = b.r32(p.process + pr_CurrentDir);
        if (!b.ok()) {
            return;
        }
        VolumeId cur_vol = d.boot_vol_;
        if (current != 0) {
            const Dos::LockSlot* slot = find_lock_slot(d, current);
            if (slot == nullptr) {
                fail(d, b, ERROR_INVALID_LOCK, 0);
                return;
            }
            cur_vol = slot->entry.volume;
        }
        dvp_port = port_for_volume(d, cur_vol);
        dvp_lock = current;
        dvp_node = volume_node(d, cur_vol);
    } else if (is_console(name)) {
        fail(d, b, ERROR_DEVICE_NOT_MOUNTED, 0);
        return;
    } else if (is_con_name(name)) {
        fail(d, b, ERROR_ACTION_NOT_KNOWN, 0);
        return;
    } else if (colon == 0) {
        const u32 current = b.r32(p.process + pr_CurrentDir);
        if (!b.ok()) {
            return;
        }
        VolumeId cur_vol = d.boot_vol_;
        if (current != 0) {
            const Dos::LockSlot* slot = find_lock_slot(d, current);
            if (slot == nullptr) {
                fail(d, b, ERROR_INVALID_LOCK, 0);
                return;
            }
            cur_vol = slot->entry.volume;
        }
        dvp_port = port_for_volume(d, cur_vol);
        dvp_node = volume_node(d, cur_vol);
    } else if (VolumeId drive = 0; drive_of_volume(d, name, colon, drive)) {
        dvp_port = d.port_[drive];
        dvp_node = d.volume_node_[drive];
    } else if (drive_of_device(d, name, colon, drive)) {
        dvp_port = d.port_[drive];
        dvp_node = d.device_node_[drive];
    } else if (const VolumeId archive_device = archive_of_device(d, name, colon);
               archive_device != kNoVolume) {
        dvp_port = port_for_volume(d, archive_device);
        dvp_node = d.archive_slot(archive_device)->device_node;
    } else if (same_name(name, colon, "Ram Disk")) {
        dvp_port = d.ram_port_;
        dvp_node = d.ram_volume_node_;
    } else if (same_name(name, colon, "RAM")) {
        dvp_port = d.ram_port_;
        dvp_node = d.ram_device_node_;
    } else if (find_assign(d, name, colon) == nullptr && same_name(name, colon, kRomFontsName)) {
        // No file system port serves the ROM's FONTS:, so the lock on
        // its directory tells whoever sends packets where they go.
        if (!alloc_assign_lock(d, b, "", rom_fonts_root(), dvp_lock)) {
            fail(d, b, ERROR_NO_FREE_STORE, 0);
            return;
        }
        dvp_port = port_for_volume(d, Dos::kVolRomFonts);
        dvp_flags = DVPF_UNLOCK;
    } else if (find_assign(d, name, colon) == nullptr) {
        const VolumeId archive = archive_of_volume(d, name, colon);
        if (archive == kNoVolume) {
            fail(d, b, ERROR_DEVICE_NOT_MOUNTED, 0);
            return;
        }
        dvp_port = port_for_volume(d, archive);
        dvp_node = volume_node(d, archive);
    } else {
        Dos::AssignEntry& e = *find_assign(d, name, colon);
        if (e.type == DLT_LATE) {
            u32 error = 0;
            if (!resolve_late_assign(d, b, e, error, 1)) {
                if (b.ok()) {
                    fail(d, b, error, 0);
                }
                return;
            }
        }
        // A late assign that could not bind is followed as nonbinding.
        if (e.type == DLT_NONBINDING || e.type == DLT_LATE) {
            VolumeId vol = Dos::kVolDf0;
            char resolved[Dos::kMaxPath];
            u32 error = 0;
            if (!resolve(d, b, e.path, vol, resolved, error, 1)) {
                if (b.ok()) {
                    fail(d, b, error, 0);
                }
                return;
            }
            DirEntry entry{};
            const u32 err = fs_find(d, vol, resolved, entry);
            if (err != 0) {
                fail(d, b, err, 0);
                return;
            }
            if (!entry.is_dir) {
                fail(d, b, ERROR_OBJECT_WRONG_TYPE, 0);
                return;
            }
            if (!alloc_assign_lock(d, b, resolved, entry, dvp_lock)) {
                const u32 lock_err = (ram_fs_of(d, entry.volume) != nullptr &&
                                      entry.header_block > 0 &&
                                      ram_node_busy(d, entry.volume, entry.header_block - 1, false))
                                         ? ERROR_OBJECT_IN_USE
                                         : ERROR_NO_FREE_STORE;
                fail(d, b, lock_err, 0);
                return;
            }
            dvp_port = port_for_volume(d, vol);
            dvp_flags = DVPF_ASSIGN | DVPF_UNLOCK;
            dvp_node = e.node;
        } else {
            dvp_lock = e.locks[0];
            const Dos::LockSlot* slot = find_lock_slot(d, dvp_lock);
            dvp_port = port_for_volume(d, slot != nullptr ? slot->entry.volume : Dos::kVolDf0);
            dvp_flags = DVPF_ASSIGN;
            dvp_node = e.node;
        }
    }
    const u32 dvp = d.exec_->alloc_mem(DevProc_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
    if (dvp == 0) {
        if ((dvp_flags & DVPF_UNLOCK) != 0) {
            release_lock(d, dvp_lock);
        }
        fail(d, b, ERROR_NO_FREE_STORE, 0);
        return;
    }
    b.w32(dvp + dvp_Port, dvp_port);
    b.w32(dvp + dvp_Lock, dvp_lock);
    b.w32(dvp + dvp_Flags, dvp_flags);
    b.w32(dvp + dvp_DevNode, dvp_node);
    if (!b.ok()) {
        if ((dvp_flags & DVPF_UNLOCK) != 0) {
            release_lock(d, dvp_lock);
        }
        d.exec_->free_mem(dvp, DevProc_SIZEOF);
        return;
    }
    native::set_result(m, dvp);
}

bool DosOps::dos_type_matches(u32 type, u32 flags) {
    switch (type) {
    case DLT_DEVICE: return (flags & LDF_DEVICES) != 0;
    case DLT_VOLUME: return (flags & LDF_VOLUMES) != 0;
    case DLT_DIRECTORY:
    case DLT_LATE:
    case DLT_NONBINDING: return (flags & LDF_ASSIGNS) != 0;
    default: return false;
    }
}

u32 DosOps::step_dos_entry(Bus& b, u32 dlist, u32 flags) {
    if (dlist == 0) {
        return 0;
    }
    u32 cur = dlist;
    for (u32 n = 0; n < kMaxDosEntries; ++n) {
        const u32 next_bptr = b.r32(cur + dol_Next);
        if (!b.ok() || next_bptr == 0) {
            return 0;
        }
        cur = next_bptr << 2;
        const u32 type = b.r32(cur + dol_Type);
        if (!b.ok()) {
            return 0;
        }
        if (dos_type_matches(type, flags)) {
            return cur;
        }
    }
    LogLine().text("dos: DosList has no end").send();
    return 0;
}

// LockDosList(flags D1) and AttemptLockDosList(flags D1): the list's
// semaphores, all of them or none, shared unless the flags ask to write;
// the list's head for NextDosEntry, or 0.
void DosOps::take_list_lock(void* ctx, Machine& m, bool wait) {
    Dos& d = of(ctx);
    const u32 flags = m.cpu.d[1];
    u32 semaphores[3];
    const u32 count = dos_list_semaphores(d, flags, semaphores);
    LockSet locks(*d.exec_);
    for (u32 i = 0; i < count; ++i) {
        locks.add(semaphores[i], (flags & LDF_WRITE) == 0);
    }
    if (!(wait ? locks.obtain() : locks.attempt())) {
        native::set_result(m, 0);
        return;
    }
    locks.keep();
    native::set_result(m, dos_list_head(d));
}

void DosOps::lock_dos_list(void* ctx, Machine& m) { take_list_lock(ctx, m, true); }

void DosOps::attempt_lock_dos_list(void* ctx, Machine& m) { take_list_lock(ctx, m, false); }

// UnLockDosList(flags D1): what the caller holds of the flags' locks.
void DosOps::unlock_dos_list(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    u32 semaphores[3];
    const u32 count = dos_list_semaphores(d, m.cpu.d[1], semaphores);
    for (u32 i = 0; i < count; ++i) {
        d.exec_->release_semaphore(semaphores[i]);
    }
}

void DosOps::next_dos_entry(void*, Machine& m) {
    Bus b(m);
    const u32 next = step_dos_entry(b, m.cpu.d[1], m.cpu.d[2]);
    if (b.ok()) {
        native::set_result(m, next);
    }
}

u32 DosOps::new_dos_entry(Dos& d, Bus& b, const char* name, u32 type) {
    const u32 len = length_of(name);
    const u32 total = DosList_SIZEOF + align4(1 + len + 1);
    const u32 node = d.exec_->alloc_mem(total, MEMF_PUBLIC | MEMF_CLEAR);
    if (node == 0) {
        return 0;
    }
    put_bstr(b, node + DosList_SIZEOF, name, kMaxName);
    b.w32(node + dol_Type, type);
    b.w32(node + dol_Name, (node + DosList_SIZEOF) >> 2);
    return node;
}

// MakeDosEntry(name D1, type D2): a DosList node of the type with a
// copy of the name as its BSTR; 0 with no memory.
void DosOps::make_dos_entry(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char name[kMaxName];
    if (m.cpu.d[1] == 0 || !b.string(m.cpu.d[1], name, sizeof name)) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, 0);
        return;
    }
    const u32 node = new_dos_entry(d, b, name, m.cpu.d[2]);
    if (node == 0) {
        fail(d, b, ERROR_NO_FREE_STORE, 0);
        return;
    }
    if (b.ok()) {
        native::set_result(m, node);
    }
}

void DosOps::forget_user_entry(Dos& d, Bus& b, u32 node) {
    Dos::UserEntry* e =
        d.user_entries_.find_if([node](const Dos::UserEntry& u) { return u.node == node; });
    if (e != nullptr) {
        d.user_entries_.remove(e);
        relink_dos_list(d, b);
    }
}

// AddDosEntry(dlist D1): puts the node in the list.
void DosOps::add_dos_entry(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 node = native::guest_address(m, m.cpu.d[1]);
    if (node == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    LockSet locks(*d.exec_);
    if (!take_dos_list(d, false, locks)) {
        return;
    }
    if (d.user_entries_.find_if([node](const Dos::UserEntry& u) { return u.node == node; }) !=
        nullptr) {
        fail(d, b, ERROR_OBJECT_EXISTS, DOSFALSE);
        return;
    }
    Dos::UserEntry* e = d.user_entries_.add();
    if (e == nullptr) {
        fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
        return;
    }
    e->node = node;
    e->dos_made = false;
    b.w32(node + dol_Next, 0);
    relink_dos_list(d, b);
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

// RemDosEntry(dlist D1): takes a node AddDosEntry put in out again.
void DosOps::rem_dos_entry(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 node = native::guest_address(m, m.cpu.d[1]);
    LockSet locks(*d.exec_);
    if (!take_dos_list(d, true, locks)) {
        return;
    }
    if (d.user_entries_.find_if([node](const Dos::UserEntry& u) { return u.node == node; }) ==
        nullptr) {
        fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
        return;
    }
    forget_user_entry(d, b, node);
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

// FreeDosEntry(dlist D1): gives a MakeDosEntry node back.
void DosOps::free_dos_entry(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 node = native::guest_address(m, m.cpu.d[1]);
    if (node == 0) {
        return;
    }
    LockSet locks(*d.exec_);
    if (d.user_entries_.find_if([node](const Dos::UserEntry& u) { return u.node == node; }) !=
            nullptr &&
        !take_dos_list(d, true, locks)) {
        return;
    }
    forget_user_entry(d, b, node);
    const u32 bytes = made_entry_bytes(b, node);
    if (b.ok()) {
        d.exec_->free_mem(node, bytes);
    }
}

// AddBuffers(name D1, number D2): changes the cache of the drive the
// name tells by number buffers, never below one; the new total is in
// IoErr.
void DosOps::add_buffers(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    u32 colon = 0;
    while (name[colon] != '\0' && name[colon] != ':') {
        ++colon;
    }
    VolumeId drive = 0;
    if (name[colon] != ':' || (!drive_of_device(d, name, colon, drive) &&
                               !drive_of_volume(d, name, colon, drive))) {
        fail(d, b, ERROR_DEVICE_NOT_MOUNTED, DOSFALSE);
        return;
    }
    const i32 total = static_cast<i32>(d.buffers_[drive]) + static_cast<i32>(m.cpu.d[2]);
    d.buffers_[drive] = total < 1 ? 1u : static_cast<u32>(total);
    set_io_err(d, b, d.buffers_[drive]);
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

// Writes an empty volume of the type on the disk of an inhibited drive: the boot blocks say DOS and the type, as Format without Install
// leaves them. Returns the IoErr code.
u32 DosOps::format_drive(Dos& d, VolumeId drive, const char* name, u32 dos_type) {
    if (is_archive(d, drive)) {
        return ERROR_DISK_WRITE_PROTECTED;  // an archive is never written
    }
    if (!is_drive(drive)) {
        return ERROR_ACTION_NOT_KNOWN;
    }
    if (!d.drives_[drive].inhibited) {
        return ERROR_OBJECT_IN_USE;
    }
    if ((dos_type & 0xFFFFFF00u) != ID_DOS_DISK ||
        (dos_type & 0xFFu) > amiga_fs_write_detail::last_plain_dos_type) {
        return ERROR_OBJECT_WRONG_TYPE;
    }
    const u32 len = length_of(name);
    if (len == 0 || len > amiga_fs_detail::name_max) {
        return ERROR_INVALID_COMPONENT_NAME;
    }
    for (u32 i = 0; i < len; ++i) {
        if (name[i] == ':' || name[i] == '/') {
            return ERROR_INVALID_COMPONENT_NAME;
        }
    }
    BlockSource source{};
    u32 first = 0;
    u32 blocks = 0;
    u32 reserved = 2;
    if (drive >= kFloppyDrives) {
        const AdfVolume& partition = d.drives_[drive].held;
        source = partition.source;
        first = partition.first_block;
        blocks = partition.block_count;
        reserved = partition.reserved;
    } else if (!floppy_medium(d, drive, source, blocks)) {
        return ERROR_NO_DISK;
    }
    FsError result = adf_format(source, first, blocks, reserved, static_cast<u8>(dos_type), name,
                                amiga_now(d));
    if (result == FsError::Ok && source.flush != nullptr && !source.flush(source.ctx)) {
        result = FsError::Io;
    }
    return result == FsError::Ok ? 0 : io_error_of(result);
}

// Format(filesystem D1, volumename D2, dostype D3): the device name with
// its colon, the volume's name without one.
void DosOps::format(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char device[kMaxName];
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], device) || !read_name(d, b, m.cpu.d[2], name)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    u32 colon = 0;
    while (device[colon] != '\0' && device[colon] != ':') {
        ++colon;
    }
    VolumeId drive = 0;
    if (device[colon] != ':' ||
        (!drive_of_device(d, device, colon, drive) &&
         (drive = archive_of_device(d, device, colon)) == kNoVolume)) {
        fail(d, b, ERROR_DEVICE_NOT_MOUNTED, DOSFALSE);
        return;
    }
    const u32 err = format_drive(d, drive, name, m.cpu.d[3]);
    if (err != 0) {
        fail(d, b, err, DOSFALSE);
        return;
    }
    set_io_err(d, b, 0);
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

// Gives the volume of a drive a new name, on the disk and in the list;
// the caller holds the list's locks. Returns the IoErr code. Another
// volume or device with the name refuses it, the case of its own name
// alone may change.
u32 DosOps::relabel_drive(Dos& d, Bus& b, VolumeId drive, const char* name) {
    const Dos::ArchiveSlot* archive = archive_of(d, drive);
    if (archive == nullptr && (!is_drive(drive) || !writable_disk(d, drive))) {
        return ERROR_DISK_WRITE_PROTECTED;
    }
    const u32 len = length_of(name);
    for (u32 i = 0; i < len; ++i) {
        if (name[i] == ':' || name[i] == '/') {
            return ERROR_INVALID_COMPONENT_NAME;
        }
    }
    if (len == 0 || len > amiga_fs_detail::name_max) {
        return ERROR_INVALID_COMPONENT_NAME;
    }
    if (archive != nullptr) {
        // The name lives in memory only and goes at unmount.
        if (!same_name(name, len, volume_name(d, drive)) && is_volume_or_device(d, name, len)) {
            return ERROR_OBJECT_EXISTS;
        }
        archive->volume->fs().set_root_name(name);
        put_bstr(b, archive->volume_node + DosList_SIZEOF, name, 30);
        ++d.names_changed_;
        return 0;
    }
    if (!same_name(name, len, d.drives_[drive].volume.name) &&
        is_volume_or_device(d, name, len)) {
        return ERROR_OBJECT_EXISTS;
    }
    const FsError result = adf_relabel(d.drives_[drive].volume, name, amiga_now(d));
    const u32 code = finish_write(d, drive, result);
    if (result != FsError::Ok) {
        return code;
    }
    for (u32 i = 0; i <= len; ++i) {
        d.drives_[drive].volume.name[i] = name[i];
    }
    d.write_volume_node(b, drive);
    ++d.names_changed_;
    return code;
}

// Relabel(drive D1, new name D2): the volume the drive's device or
// volume name tells is renamed, the name given without its colon.
void DosOps::relabel(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char drive_name[kMaxName];
    char new_name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], drive_name) || !read_name(d, b, m.cpu.d[2], new_name)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    u32 colon = 0;
    while (drive_name[colon] != '\0' && drive_name[colon] != ':') {
        ++colon;
    }
    LockSet locks(*d.exec_);
    if (!take_dos_list(d, true, locks)) {
        return;
    }
    VolumeId drive = 0;
    if (drive_name[colon] != ':' || !volume_of_name(d, drive_name, colon, drive)) {
        fail(d, b, ERROR_DEVICE_NOT_MOUNTED, DOSFALSE);
        return;
    }
    const u32 err = relabel_drive(d, b, drive, new_name);
    if (err != 0) {
        fail(d, b, err, DOSFALSE);
        return;
    }
    set_io_err(d, b, 0);
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

bool DosOps::floppy_medium(const Dos& d, VolumeId drive, BlockSource& source, u32& blocks) {
    const FloppyMedium& medium = d.floppy_medium_;
    return medium.get != nullptr && medium.get(medium.ctx, drive, source, blocks);
}

bool DosOps::image_file_on(const Dos& d, VolumeId vol) {
    for (const ImageFile& f : d.image_files_) {
        if (f.used && f.volume == vol) {
            return true;
        }
    }
    return false;
}

// Holds the disk of a drive out of use, so that it reads as no disk, or
// takes it in again: a disk tool may have made anything of it meanwhile,
// so it is read from the start. A disk that is no DOS disk then reads
// as one. A floppy is held even without a volume, and read from its medium,
// so that one a tool formats appears. False when the disk could not be
// changed.
bool DosOps::inhibit_drive(Dos& d, VolumeId drive, bool on) {
    Dos::Drive& held = d.drives_[drive];
    if (on == held.inhibited) {
        return true;
    }
    const bool has_medium = drive < kFloppyDrives && d.floppy_medium_.get != nullptr;
    if (on) {
        if (drive >= kFloppyDrives && image_file_on(d, drive)) {
            return false;  // a floppy drive's image is saved to a file of it
        }
        const bool blank = drive >= kFloppyDrives && held.not_dos;
        if (!held.has_disk && !has_medium && !blank) {
            return true;
        }
        const AdfVolume kept = blank ? held.held : held.volume;
        if (!d.swap_disk(drive, nullptr, false)) {
            return false;
        }
        held.held = kept;
        held.inhibited = true;
        return true;
    }
    AdfVolume fresh{};
    bool present = true;
    FsError result = FsError::NotDos;
    if (has_medium) {
        BlockSource source{};
        u32 blocks = 0;
        present = floppy_medium(d, drive, source, blocks);
        if (present) {
            result = adf_mount_floppy(source, blocks, fresh);
        }
    } else {
        const AdfVolume was = held.held;
        if (was.source.usage != nullptr) {
            // A disk tool may have written to it meanwhile.
            was.source.usage->known = false;
        }
        result = was.image != nullptr
                     ? adf_mount(was.image, static_cast<usize>(was.block_count) * 512, fresh)
                     : adf_mount_partition(was.source, was.first_block, was.block_count,
                                           was.reserved, fresh);
    }
    const bool mounted = result == FsError::Ok;
    if (!d.swap_disk(drive, mounted ? &fresh : nullptr, present && !mounted)) {
        return false;
    }
    if (mounted || drive < kFloppyDrives) {
        held.held = AdfVolume{};
    }
    return true;
}

// Inhibit(name D1, state D2): the drive the device or volume name tells
// is held out of use for TRUE and taken in again for FALSE.
void DosOps::inhibit(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    u32 colon = 0;
    while (name[colon] != '\0' && name[colon] != ':') {
        ++colon;
    }
    VolumeId drive = 0;
    if (name[colon] != ':' || !volume_of_name(d, name, colon, drive)) {
        fail(d, b, ERROR_DEVICE_NOT_MOUNTED, DOSFALSE);
        return;
    }
    if (!is_drive(drive) || !inhibit_drive(d, drive, m.cpu.d[2] != 0)) {
        fail(d, b, ERROR_OBJECT_IN_USE, DOSFALSE);
        return;
    }
    set_io_err(d, b, 0);
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

void DosOps::find_dos_entry(void*, Machine& m) {
    Bus b(m);
    u32 cur = m.cpu.d[1];
    const u32 name_addr = m.cpu.d[2];
    const u32 flags = m.cpu.d[3];
    if (cur == 0 || name_addr == 0) {
        native::set_result(m, 0);
        return;
    }
    char target[kMaxName];
    if (!b.string(name_addr, target, sizeof target)) {
        if (b.ok()) {
            native::set_result(m, 0);
        }
        return;
    }
    for (u32 n = 0; n < kMaxDosEntries; ++n) {
        cur = step_dos_entry(b, cur, flags);
        if (!b.ok() || cur == 0) {
            break;
        }
        const u32 bstr_bptr = b.r32(cur + dol_Name);
        if (!b.ok()) {
            return;
        }
        if (bstr_bptr == 0) {
            continue;
        }
        const u32 bstr = bstr_bptr << 2;
        const u32 len = b.r8(bstr);
        if (!b.ok()) {
            return;
        }
        if (len >= kMaxName) {
            continue;
        }
        char entry_name[kMaxName];
        for (u32 i = 0; i < len; ++i) {
            entry_name[i] = static_cast<char>(b.r8(bstr + 1 + i));
        }
        if (!b.ok()) {
            return;
        }
        if (same_name(entry_name, len, target)) {
            native::set_result(m, cur);
            return;
        }
    }
    if (b.ok()) {
        native::set_result(m, 0);
    }
}

}
