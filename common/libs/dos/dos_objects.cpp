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

// The blocks of the volume an entry is on and how many are used, as
// Info reports them.
void DosOps::volume_blocks(const Dos& d, const DirEntry& entry, u32& blocks, u32& used) {
    if (const RamFs* fs = ram_fs_of(d, entry.volume)) {
        // What a archive still holds in its source counts as used too.
        const u64 blocks_used =
            (fs->bytes_used() + fs->backed_bytes() + 511u) / 512u + fs->used_nodes();
        const u32 total =
            blocks_used > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<u32>(blocks_used);
        blocks = total > 1u ? total : 1u;
        used = blocks;
    } else if (entry.volume == Dos::kVolRomFonts) {
        blocks = 0;
        used = 0;
    } else {
        const AdfVolume& disk = d.drives_[entry.volume].volume;
        blocks = disk.block_count - disk.reserved;  // the bootblock is not counted
        used = adf_used_blocks(disk);
    }
}

// Whether a drive that shows no volume, blank or held, has a disk in it that
// can be written.
bool DosOps::blank_writable(const Dos& d, VolumeId drive) {
    if (drive >= kFloppyDrives) {
        return d.drives_[drive].held.source.write != nullptr;
    }
    BlockSource source{};
    u32 blocks = 0;
    return floppy_medium(d, drive, source, blocks) && source.write != nullptr;
}

bool DosOps::fill_info_data(Dos& d, Bus& b, u32 lock_bptr, u32 id,
                            VolumeId zero_vol) {
    zero_vol = zero_volume(d, zero_vol);
    if (lock_bptr == 0 && is_drive(zero_vol) && !d.drives_[zero_vol].has_disk) {
        // A drive with no volume in it.
        b.w32(id + id_NumSoftErrors, 0);
        b.w32(id + id_UnitNumber, zero_vol);
        b.w32(id + id_DiskState,
              blank_writable(d, zero_vol) ? ID_VALIDATED : ID_WRITE_PROTECTED);
        b.w32(id + id_NumBlocks, 0);
        b.w32(id + id_NumBlocksUsed, 0);
        b.w32(id + id_BytesPerBlock, 0);
        b.w32(id + id_DiskType,
              d.drives_[zero_vol].not_dos ? ID_NOT_REALLY_DOS : ID_NO_DISK_PRESENT);
        b.w32(id + id_VolumeNode, 0);
        b.w32(id + id_InUse, 0);
        if (b.ok()) {
            native::set_result(b.machine(), DOSTRUE);
            return true;
        }
        return false;
    }
    DirEntry entry{};
    const char* path = nullptr;
    if (!lock_entry(d, b, lock_bptr, entry, path, zero_vol)) {
        native::set_result(b.machine(), DOSFALSE);
        return false;
    }
    b.w32(id + id_NumSoftErrors, 0);
    const Dos::ArchiveSlot* archive = archive_of(d, entry.volume);
    b.w32(id + id_UnitNumber, is_drive(entry.volume) ? entry.volume
                              : archive != nullptr    ? archive->unit
                                                      : 0);
    u32 blocks = 0;
    u32 used = 0;
    volume_blocks(d, entry, blocks, used);
    if (ram_fs_of(d, entry.volume) != nullptr) {
        b.w32(id + id_DiskState, ID_VALIDATED);
        b.w32(id + id_NumBlocks, blocks);
        b.w32(id + id_NumBlocksUsed, used);
        b.w32(id + id_BytesPerBlock, 512);
        b.w32(id + id_DiskType, ID_DOS_DISK);
        b.w32(id + id_VolumeNode, volume_node(d, entry.volume) >> 2);
    } else if (entry.volume == Dos::kVolRomFonts) {
        b.w32(id + id_DiskState, ID_WRITE_PROTECTED);
        b.w32(id + id_NumBlocks, blocks);
        b.w32(id + id_NumBlocksUsed, used);
        b.w32(id + id_BytesPerBlock, 512);
        b.w32(id + id_DiskType, ID_DOS_DISK);
        b.w32(id + id_VolumeNode, 0);
    } else {
        const AdfVolume& disk = d.drives_[entry.volume].volume;
        b.w32(id + id_DiskState,
              writable_disk(d, entry.volume) ? ID_VALIDATED : ID_WRITE_PROTECTED);
        b.w32(id + id_NumBlocks, blocks);
        b.w32(id + id_NumBlocksUsed, used);
        b.w32(id + id_BytesPerBlock, disk.ffs ? 512 : 488);
        b.w32(id + id_DiskType, ID_DOS_DISK | disk.dos_type);
        b.w32(id + id_VolumeNode, d.volume_node_[entry.volume] >> 2);
    }
    b.w32(id + id_InUse,
          archive != nullptr && d.archive_busy(entry.volume).any() ? DOSTRUE : 0);
    if (b.ok()) {
        native::set_result(b.machine(), DOSTRUE);
        return true;
    }
    return false;
}

void DosOps::info(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    fill_info_data(d, b, m.cpu.d[1], m.cpu.d[2]);
}

bool DosOps::read_bstr_arg(Dos& d, Bus& b, u32 bstr_bptr, char* out, u32 max_len,
                           u32 too_big_err, u32 fail_res, bool allow_null) {
    if (bstr_bptr == 0) {
        if (allow_null) {
            out[0] = '\0';
            return true;
        }
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, fail_res);
        return false;
    }
    const u32 bstr = bstr_bptr << 2;
    const u32 len = b.r8(bstr);
    if (!b.ok()) {
        return false;
    }
    if (len > max_len) {
        fail(d, b, too_big_err, fail_res);
        return false;
    }
    for (u32 i = 0; i < len; ++i) {
        out[i] = static_cast<char>(b.r8(bstr + 1 + i));
    }
    out[len] = '\0';
    return b.ok();
}

bool DosOps::resolve_from_lock(Dos& d, Bus& b, u32 base_lock, const char* name, VolumeId& vol,
                               char (&resolved)[Dos::kMaxPath], u32& error,
                               VolumeId zero_vol) {
    DirEntry base_entry{};
    const char* base_path = nullptr;
    if (!lock_entry(d, b, base_lock, base_entry, base_path, zero_vol)) {
        error = b.ok() ? b.r32(d.cur().process + pr_Result2) : 0;
        return false;
    }
    u32 colon = 0;
    while (name[colon] != '\0' && name[colon] != ':') {
        ++colon;
    }
    if (name[colon] == ':') {
        if (colon == 0) {
            vol = base_entry.volume;
            return apply_relative_path("", name + 1, resolved, error);
        }
        return resolve(d, b, name, vol, resolved, error);
    }
    vol = base_entry.volume;
    return apply_relative_path(base_path, name, resolved, error);
}

// True if the path of root and of everything below it fits in kMaxPath.
bool DosOps::ram_subtree_paths_fit(const RamFs& ram, u32 root) {
    if (!ram.valid(root)) {
        return true;
    }
    // Walks the subtree in pre-order with one path buffer, by first child,
    // next sibling and parent, so a deep tree takes no stack.
    char path[Dos::kMaxPath];
    u32 cur = root;
    for (;;) {
        if (!ram_node_path(ram, cur, path)) {
            return false;
        }
        u32 next = RamFs::kNone;
        if (ram.node(cur).is_dir) {
            next = ram.next_child(cur, RamFs::kNone);
        }
        while (next == RamFs::kNone) {
            if (cur == root) {
                return true;
            }
            const u32 parent = ram.node(cur).parent;
            next = ram.next_child(parent, cur);
            cur = parent;
        }
        cur = next;
    }
}

void DosOps::update_renamed_paths(Dos& d, Bus& b, VolumeId vol, u32 renamed_node) {
    RamFs& fs = *ram_fs_of(d, vol);
    auto update_lock_slot = [&](Dos::LockSlot& l) {
        if (l.used && l.entry.volume == vol && l.entry.header_block > 0) {
            const u32 node = l.entry.header_block - 1;
            if (ram_is_at_or_below(fs, node, renamed_node)) {
                ram_node_path(fs, node, l.path);
                if (node == renamed_node) {
                    copy_cstr(l.entry.name, fs.node(node).name, sizeof l.entry.name);
                }
            }
        }
    };
    for (u32 i = 0; i < d.lock_slots_.size(); ++i) {
        update_lock_slot(d.lock_slots_[i]);
    }
    for (Dos::LockSlot& l : d.assign_lock_slots_) {
        update_lock_slot(l);
    }
    for (u32 i = kConsoleOut + 1; i < d.files_.size(); ++i) {
        Dos::FileSlot& f = d.files_[i];
        if (f.stream == Dos::Stream::File && f.entry.volume == vol &&
            f.entry.header_block > 0) {
            const u32 node = f.entry.header_block - 1;
            if (ram_is_at_or_below(fs, node, renamed_node)) {
                ram_node_path(fs, node, f.path);
                if (node == renamed_node) {
                    copy_cstr(f.entry.name, fs.node(node).name, sizeof f.entry.name);
                }
            }
        }
    }
    for (Dos::AnchorSlot& a : d.anchors_) {
        for (u32 i = 0; i < a.depth && i < Dos::kMaxAnchorDepth; ++i) {
            Dos::AnchorLevel& lvl = a.levels[i];
            if (lvl.dir.volume == vol && lvl.dir.header_block > 0) {
                const u32 node = lvl.dir.header_block - 1;
                if (ram_is_at_or_below(fs, node, renamed_node)) {
                    ram_node_path(fs, node, lvl.dir_path);
                    if (node == renamed_node) {
                        copy_cstr(lvl.dir.name, fs.node(node).name, sizeof lvl.dir.name);
                        copy_cstr(lvl.dir_label, fs.node(node).name, sizeof lvl.dir_label);
                    }
                }
            }
        }
    }
    for (u32 i = 0; i < d.procs_.size(); ++i) {
        Dos::ProcContext& p = d.procs_[i];
        if (!p.used || p.cli == 0) {
            continue;
        }
        const u32 cur = b.r32(p.process + pr_CurrentDir);
        if (!b.ok() || cur == 0) {
            continue;
        }
        const Dos::LockSlot* cur_slot = find_lock_slot(d, cur);
        if (cur_slot == nullptr || cur_slot->entry.volume != vol ||
            cur_slot->entry.header_block == 0 ||
            !ram_is_at_or_below(fs, cur_slot->entry.header_block - 1, renamed_node)) {
            continue;
        }
        char full_name[kMaxName];
        format_volume_path(path_volume_name(d, vol), cur_slot->path, full_name,
                           sizeof full_name);
        put_bstr(b, p.set_name, full_name, 255);
        b.w32(p.cli + cli_SetName, p.set_name >> 2);
    }
}

// Deletes the file or empty drawer at the resolved path and tells the
// notifications on it. Returns the IoErr code.
u32 DosOps::delete_resolved(Dos& d, VolumeId vol, const char* resolved) {
    if (overlay_file_for_change(d, vol, resolved) != nullptr) {
        return ERROR_WRITE_PROTECTED;
    }
    u32 err = 0;
    RamFs* fs = ram_fs_of(d, vol);
    if (fs == nullptr) {
        err = delete_disk_object(d, vol, resolved, true);
    } else if (resolved[0] == '\0') {
        err = ERROR_OBJECT_WRONG_TYPE;
    } else {
        u32 node = RamFs::kNone;
        err = fs->find_path(resolved, node);
        if (err == 0) {
            err = node == 0 ? ERROR_OBJECT_WRONG_TYPE : fs->remove(node);
        }
    }
    if (err == 0) {
        notify_changed(d, vol, resolved);
    }
    return err;
}

bool DosOps::delete_file_impl(Dos& d, Bus& b, u32 base_lock, const char* name,
                              VolumeId zero_vol) {
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve_from_lock(d, b, base_lock, name, vol, resolved, error, zero_vol)) {
        if (b.ok()) {
            fail(d, b, error, DOSFALSE);
        }
        return false;
    }
    return finish_change(d, b, delete_resolved(d, vol, resolved));
}

void DosOps::delete_file(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    if (m.cpu.d[1] == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
    if (b.ok()) {
        delete_file_impl(d, b, cur, name);
    }
}

// Moves the object at old_resolved to new_resolved on one volume, with the
// locks and notifications a rename changes. Returns the IoErr code.
u32 DosOps::rename_resolved(Dos& d, Bus& b, VolumeId old_vol, const char* old_resolved,
                            VolumeId new_vol, const char* new_resolved) {
    // A built-in file cannot move, but a file renamed onto its name
    // hides it.
    if (overlay_file_for_change(d, old_vol, old_resolved) != nullptr) {
        return ERROR_WRITE_PROTECTED;
    }
    if (old_vol != new_vol) {
        return ERROR_RENAME_ACROSS_DEVICES;
    }
    RamFs* fs = ram_fs_of(d, old_vol);
    if (fs == nullptr) {
        const u32 disk_err = rename_disk_object(d, old_vol, old_resolved, new_resolved);
        if (disk_err == 0) {
            refresh_disk_paths(d, b, old_vol);
            notify_changed(d, old_vol, old_resolved);
            notify_changed(d, new_vol, new_resolved);
        }
        return disk_err;
    }
    u32 old_node = RamFs::kNone;
    const u32 find_err = fs->find_path(old_resolved, old_node);
    if (find_err != 0) {
        return find_err;
    }
    if (old_node == 0) {
        return ERROR_OBJECT_IN_USE;
    }
    if (new_resolved[0] == '\0') {
        return ERROR_OBJECT_EXISTS;
    }
    char new_parent_path[Dos::kMaxPath];
    const char* new_leaf = nullptr;
    split_parent_and_leaf(new_resolved, new_parent_path, new_leaf);
    u32 new_parent = RamFs::kNone;
    const u32 p_err = fs->find_path(new_parent_path, new_parent);
    if (p_err != 0) {
        return p_err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : p_err;
    }
    if (!fs->node(new_parent).is_dir) {
        return ERROR_DIR_NOT_FOUND;
    }
    const u32 old_parent = fs->parent(old_node);
    char prev_name[RamFs::kMaxName + 1];
    copy_cstr(prev_name, fs->node(old_node).name, sizeof prev_name);
    const u32 err = fs->rename(old_node, new_parent, new_leaf);
    if (err != 0) {
        return err;
    }
    if (!ram_subtree_paths_fit((*fs), old_node)) {
        fs->rename(old_node, old_parent, prev_name);
        return ERROR_INVALID_COMPONENT_NAME;
    }
    update_renamed_paths(d, b, old_vol, old_node);
    if (b.ok()) {
        notify_changed(d, old_vol, old_resolved);
        notify_changed(d, new_vol, new_resolved);
    }
    return 0;
}

bool DosOps::rename_impl(Dos& d, Bus& b, u32 old_lock, const char* old_name, u32 new_lock,
                         const char* new_name, VolumeId zero_vol) {
    VolumeId old_vol = Dos::kVolDf0;
    char old_resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve_from_lock(d, b, old_lock, old_name, old_vol, old_resolved, error, zero_vol)) {
        if (b.ok()) {
            fail(d, b, error, DOSFALSE);
        }
        return false;
    }
    VolumeId new_vol = Dos::kVolDf0;
    char new_resolved[Dos::kMaxPath];
    if (!resolve_from_lock(d, b, new_lock, new_name, new_vol, new_resolved, error, zero_vol)) {
        if (b.ok()) {
            fail(d, b, error, DOSFALSE);
        }
        return false;
    }
    const u32 err = rename_resolved(d, b, old_vol, old_resolved, new_vol, new_resolved);
    if (err != 0) {
        return finish_change(d, b, err);
    }
    if (!b.ok()) {
        return false;
    }
    native::set_result(b.machine(), DOSTRUE);
    return true;
}

void DosOps::rename_lvo(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    if (m.cpu.d[1] == 0 || m.cpu.d[2] == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    char old_name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], old_name)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    char new_name[kMaxName];
    if (!read_name(d, b, m.cpu.d[2], new_name)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
    if (b.ok()) {
        rename_impl(d, b, cur, old_name, cur, new_name);
    }
}

// Makes the directory at the resolved path, tells notifications and fills
// entry and canonical with what a lock on it needs. Returns the IoErr code.
u32 DosOps::create_dir_resolved(Dos& d, VolumeId vol, const char* resolved, DirEntry& entry,
                                char (&canonical)[Dos::kMaxPath]) {
    RamFs* fs = ram_fs_of(d, vol);
    if (fs == nullptr) {
        const u32 err = create_disk_dir(d, vol, resolved, entry);
        if (err == 0) {
            copy_cstr(canonical, resolved, Dos::kMaxPath);
            notify_changed(d, vol, canonical);
        }
        return err;
    }
    if (resolved[0] == '\0') {
        return ERROR_OBJECT_EXISTS;
    }
    char parent_path[Dos::kMaxPath];
    const char* leaf = nullptr;
    split_parent_and_leaf(resolved, parent_path, leaf);
    u32 parent_node = RamFs::kNone;
    const u32 p_err = fs->find_path(parent_path, parent_node);
    if (p_err != 0) {
        return p_err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : p_err;
    }
    if (!fs->node(parent_node).is_dir) {
        return ERROR_DIR_NOT_FOUND;
    }
    u32 new_node = RamFs::kNone;
    const u32 err = fs->create_dir(parent_node, leaf, new_node);
    if (err != 0) {
        return err;
    }
    entry = ram_entry(*fs, vol, new_node);
    ram_node_path(*fs, new_node, canonical);
    notify_changed(d, vol, canonical);
    return 0;
}

bool DosOps::create_dir_impl(Dos& d, Bus& b, u32 base_lock, const char* name,
                             VolumeId zero_vol) {
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve_from_lock(d, b, base_lock, name, vol, resolved, error, zero_vol)) {
        if (b.ok()) {
            fail(d, b, error, 0);
        }
        return false;
    }
    if (writable(d, vol) && free_lock(d) < 0) {
        no_memory_for(d, b, "lock");
        return false;
    }
    DirEntry entry{};
    char canonical[Dos::kMaxPath];
    const u32 err = create_dir_resolved(d, vol, resolved, entry, canonical);
    if (err != 0) {
        fail(d, b, err, 0);
        return false;
    }
    u32 bptr = 0;
    if (!alloc_user_lock(d, b, canonical, entry, EXCLUSIVE_LOCK, bptr)) {
        return false;
    }
    native::set_result(b.machine(), bptr);
    return true;
}

void DosOps::create_dir(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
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
    const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
    if (b.ok()) {
        create_dir_impl(d, b, cur, name);
    }
}

// Sets the protection of the object at the resolved path. Returns the IoErr
// code.
u32 DosOps::set_protection_resolved(Dos& d, VolumeId vol, const char* resolved, u32 mask) {
    if (overlay_file_for_change(d, vol, resolved) != nullptr) {
        return ERROR_WRITE_PROTECTED;
    }
    RamFs* fs = ram_fs_of(d, vol);
    if (fs == nullptr) {
        return change_disk_object(
            d, vol, resolved,
            [mask](const AdfVolume& v, u32 block, const AmigaDate& now) {
                return adf_set_protection(v, block, mask, now);
            });
    }
    u32 node = RamFs::kNone;
    const u32 find_err = fs->find_path(resolved, node);
    if (find_err != 0) {
        return find_err;
    }
    return fs->set_protection(node, mask);
}

bool DosOps::set_protection_impl(Dos& d, Bus& b, u32 base_lock, const char* name, u32 mask,
                                 VolumeId zero_vol) {
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve_from_lock(d, b, base_lock, name, vol, resolved, error, zero_vol)) {
        if (b.ok()) {
            fail(d, b, error, DOSFALSE);
        }
        return false;
    }
    return finish_change(d, b, set_protection_resolved(d, vol, resolved, mask));
}

void DosOps::set_protection(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    if (m.cpu.d[1] == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
    if (b.ok()) {
        set_protection_impl(d, b, cur, name, m.cpu.d[2]);
    }
}

// SetOwner(name D1, owner_info D2): the owner UID (high word) and GID
// (low word) of a file or drawer. RAM: keeps it; a disk that can be
// written accepts it and keeps nothing.
void DosOps::set_owner(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    if (m.cpu.d[1] == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!b.ok() || !resolve_from_lock(d, b, cur, name, vol, resolved, error)) {
        if (b.ok()) {
            fail(d, b, error, DOSFALSE);
        }
        return;
    }
    RamFs* fs = ram_fs_of(d, vol);
    if (fs == nullptr) {
        DirEntry entry{};
        finish_change(d, b,
                      writable_disk(d, vol) ? fs_find(d, vol, resolved, entry)
                                            : ERROR_DISK_WRITE_PROTECTED);
        return;
    }
    u32 node = RamFs::kNone;
    u32 err = fs->find_path(resolved, node);
    if (err == 0) {
        err = fs->set_owner(node, m.cpu.d[2]);
    }
    if (err != 0) {
        fail(d, b, err, DOSFALSE);
        return;
    }
    native::set_result(m, DOSTRUE);
}

// Sets the comment of the object at the resolved path. Returns the IoErr
// code.
u32 DosOps::set_comment_resolved(Dos& d, VolumeId vol, const char* resolved, const char* comment) {
    if (overlay_file_for_change(d, vol, resolved) != nullptr) {
        return ERROR_WRITE_PROTECTED;
    }
    RamFs* fs = ram_fs_of(d, vol);
    if (fs == nullptr) {
        return change_disk_object(
            d, vol, resolved,
            [comment](const AdfVolume& v, u32 block, const AmigaDate& now) {
                return adf_set_comment(v, block, comment, now);
            });
    }
    u32 node = RamFs::kNone;
    const u32 find_err = fs->find_path(resolved, node);
    if (find_err != 0) {
        return find_err;
    }
    return fs->set_comment(node, comment);
}

bool DosOps::set_comment_impl(Dos& d, Bus& b, u32 base_lock, const char* name,
                              const char* comment, VolumeId zero_vol) {
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve_from_lock(d, b, base_lock, name, vol, resolved, error, zero_vol)) {
        if (b.ok()) {
            fail(d, b, error, DOSFALSE);
        }
        return false;
    }
    return finish_change(d, b, set_comment_resolved(d, vol, resolved, comment));
}

void DosOps::set_comment(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    if (m.cpu.d[1] == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    char comment[RamFs::kMaxComment + 2]{};
    if (m.cpu.d[2] != 0 && !b.string(m.cpu.d[2], comment, sizeof comment)) {
        if (b.ok()) {
            fail(d, b, ERROR_COMMENT_TOO_BIG, DOSFALSE);
        }
        return;
    }
    const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
    if (b.ok()) {
        set_comment_impl(d, b, cur, name, comment);
    }
}

bool DosOps::set_file_date_impl(Dos& d, Bus& b, u32 base_lock, const char* name, u32 ds_addr,
                                VolumeId zero_vol) {
    if (ds_addr == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return false;
    }
    const u32 days = b.r32(ds_addr + ds_Days);
    const u32 minute = b.r32(ds_addr + ds_Minute);
    const u32 tick = b.r32(ds_addr + ds_Tick);
    if (!b.ok()) {
        return false;
    }
    VolumeId vol = Dos::kVolDf0;
    char resolved[Dos::kMaxPath];
    u32 error = 0;
    if (!resolve_from_lock(d, b, base_lock, name, vol, resolved, error, zero_vol)) {
        if (b.ok()) {
            fail(d, b, error, DOSFALSE);
        }
        return false;
    }
    if (overlay_file_for_change(d, vol, resolved) != nullptr) {
        return finish_change(d, b, ERROR_WRITE_PROTECTED);
    }
    RamFs* fs = ram_fs_of(d, vol);
    if (fs == nullptr) {
        const AmigaDate date{days, minute, tick};
        return finish_change(
            d, b,
            change_disk_object(d, vol, resolved,
                               [date](const AdfVolume& v, u32 block, const AmigaDate& now) {
                                   return adf_set_date(v, block, date, now);
                               }));
    }
    u32 node = RamFs::kNone;
    const u32 find_err = fs->find_path(resolved, node);
    if (find_err != 0) {
        fail(d, b, find_err, DOSFALSE);
        return false;
    }
    const u32 err = fs->set_date(node, days, minute, tick);
    if (err != 0) {
        fail(d, b, err, DOSFALSE);
        return false;
    }
    native::set_result(b.machine(), DOSTRUE);
    return true;
}

void DosOps::set_file_date(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    if (m.cpu.d[1] == 0) {
        fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
        return;
    }
    char name[kMaxName];
    if (!read_name(d, b, m.cpu.d[1], name)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
    if (b.ok()) {
        set_file_date_impl(d, b, cur, name, m.cpu.d[2]);
    }
}

}
