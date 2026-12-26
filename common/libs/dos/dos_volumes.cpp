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

const char* DosOps::volume_name(const Dos& d, VolumeId vol) {
    if (vol == Dos::kVolRam) {
        return "Ram Disk";
    }
    if (vol == Dos::kVolRomFonts) {
        return kRomFontsName;
    }
    if (const Dos::ArchiveSlot* slot = d.archive_slot(vol)) {
        return slot->volume->fs().node(0).name;
    }
    const AdfVolume* disk = disk_of(d, vol);
    return disk != nullptr ? disk->name : "";
}

// The volume a file system port serves; false for no port of dos's.
bool DosOps::volume_of_port(const Dos& d, u32 port, VolumeId& vol) {
    if (port != 0 && port == d.ram_port_) {
        vol = Dos::kVolRam;
        return true;
    }
    for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
        if (port != 0 && port == d.port_[i]) {
            vol = i;
            return true;
        }
    }
    for (u32 i = 0; i < d.archives_.size(); ++i) {
        const Dos::ArchiveSlot& slot = d.archives_[i];
        if (slot.used && port != 0 && port == slot.port) {
            vol = Dos::kVolFirstArchive + i;
            return true;
        }
    }
    return false;
}

// The drive whose device name, "DF0" to "DF3" or a partition's, is the
// name; false for any other name.
bool DosOps::drive_of_device(const Dos& d, const char* name, u32 len, VolumeId& vol) {
    for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
        if (has_device(d, i) && same_name(name, len, d.drives_[i].info.device)) {
            vol = i;
            return true;
        }
    }
    return false;
}

// The drive whose disk carries the volume name, DF0: first when two
// disks share a name; false when no disk does.
bool DosOps::drive_of_volume(const Dos& d, const char* name, u32 len, VolumeId& vol) {
    for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
        if (d.drives_[i].has_disk && same_name(name, len, d.drives_[i].volume.name)) {
            vol = i;
            return true;
        }
    }
    return false;
}

VolumeId DosOps::archive_of_volume(const Dos& d, const char* name, u32 len) {
    for (VolumeId v = d.next_archive_volume(kNoVolume); v != kNoVolume;
         v = d.next_archive_volume(v)) {
        if (same_name(name, len, volume_name(d, v))) {
            return v;
        }
    }
    return kNoVolume;
}

VolumeId DosOps::archive_of_device(const Dos& d, const char* name, u32 len) {
    for (VolumeId v = d.next_archive_volume(kNoVolume); v != kNoVolume;
         v = d.next_archive_volume(v)) {
        if (same_name(name, len, d.archive_slot(v)->device)) {
            return v;
        }
    }
    return kNoVolume;
}

bool DosOps::volume_of_name(const Dos& d, const char* name, u32 len, VolumeId& vol) {
    if (drive_of_volume(d, name, len, vol) || drive_of_device(d, name, len, vol)) {
        return true;
    }
    vol = archive_of_device(d, name, len);
    if (vol == kNoVolume) {
        vol = archive_of_volume(d, name, len);
    }
    return vol != kNoVolume;
}

// Whether an archive's volume name resolves to the archive itself; true for
// any volume that is no archive. The checks follow resolve's order; the two
// orders must stay the same.
bool DosOps::archive_name_reached(const Dos& d, VolumeId vol) {
    if (!is_archive(d, vol)) {
        return true;
    }
    const char* name = volume_name(d, vol);
    const u32 len = length_of(name);
    VolumeId drive = 0;
    if (drive_of_volume(d, name, len, drive) || drive_of_device(d, name, len, drive)) {
        return false;
    }
    const VolumeId device = archive_of_device(d, name, len);
    if (device != kNoVolume && device != vol) {
        return false;
    }
    if (same_name(name, len, "Ram Disk") || same_name(name, len, "RAM") ||
        find_assign(d, name, len) != nullptr || same_name(name, len, kRomFontsName) ||
        same_name(name, len, "PROGDIR")) {
        return false;
    }
    return archive_of_volume(d, name, len) == vol;
}

const char* DosOps::path_volume_name(const Dos& d, VolumeId vol) {
    return archive_name_reached(d, vol) ? volume_name(d, vol) : d.archive_slot(vol)->device;
}

const char* Dos::path_volume_name(VolumeId vol) const {
    return DosOps::path_volume_name(*this, vol);
}

// The drive the system boots from: of the drives with a disk, DF0: and
// the bootable hard disk partitions, the highest boot priority, the
// lowest drive among equals. With none of them DF0: stays the boot
// drive, empty, as an Amiga's is when its disk is taken out.
u32 DosOps::pick_boot_volume(const Dos& d) {
    u32 boot = Dos::kVolDf0;
    bool found = false;
    i32 best = 0;
    for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
        const Dos::Drive& drive = d.drives_[i];
        const bool boots = i == Dos::kVolDf0 || (i >= kFloppyDrives && drive.info.bootable);
        const i32 priority = i == Dos::kVolDf0 ? kFloppyBootPriority : drive.info.boot_pri;
        if (drive.has_disk && boots && (!found || priority > best)) {
            boot = i;
            best = priority;
            found = true;
        }
    }
    return boot;
}

i32 DosOps::boot_list_priority(const Dos& d, u32 drive) {
    if (drive < kFloppyDrives) {
        return floppy_boot_priority(drive);
    }
    const DriveInfo& info = d.drives_[drive].info;
    return info.bootable ? info.boot_pri : Dos::kNoBoot;
}

bool Dos::boot_list_device(u32 n, u32& device_node, i32& priority) const {
    bool taken[kMaxDrives]{};
    u32 drive = boot_vol_;
    for (u32 at = 0;; ++at) {
        if (drive == kMaxDrives) {
            return false;
        }
        if (at == n) {
            break;
        }
        taken[drive] = true;
        drive = kMaxDrives;
        for (u32 i = 0; i < kMaxDrives; ++i) {
            if (!taken[i] && DosOps::has_device(*this, i) &&
                (drive == kMaxDrives || DosOps::boot_list_priority(*this, i) >
                                            DosOps::boot_list_priority(*this, drive))) {
                drive = i;
            }
        }
    }
    device_node = device_node_[drive];
    priority = DosOps::boot_list_priority(*this, drive);
    return device_node != 0;
}

DirEntry DosOps::ram_entry(const RamFs& fs, VolumeId vol, u32 node) {
    const RamFs::Node& n = fs.node(node);
    DirEntry e{};
    copy_cstr(e.name, n.name, sizeof e.name);
    e.is_dir = n.is_dir;
    e.size = n.is_dir ? 0 : n.size;
    e.header_block = node + 1;
    e.volume = vol;
    return e;
}

bool DosOps::is_root_entry(const Dos& d, const DirEntry& entry) {
    if (ram_fs_of(d, entry.volume) != nullptr) {
        return entry.header_block == 1;
    }
    const AdfVolume* disk = disk_of(d, entry.volume);
    return disk != nullptr && entry.header_block == disk->root_block;
}

bool DosOps::archive_file_guarded(const Dos& d, VolumeId vol, u32 header_block) {
    for (u32 i = 0; i < d.archives_.size(); ++i) {
        const Dos::ArchiveSlot& slot = d.archives_[i];
        if (slot.used && slot.source_vol == vol && slot.source_header == header_block) {
            return true;
        }
    }
    return false;
}

// Whether a lock or an open file holds the object at header_block of the
// volume: any of them with want_exclusive, otherwise only an exclusive one,
// or a floppy drive's image is saved to it. A holder passed in is the one
// being changed and does not count.
bool DosOps::object_busy(const Dos& d, VolumeId vol, u32 header_block, bool want_exclusive,
                         const Dos::LockSlot* changed_lock,
                         const Dos::FileSlot* changed_file) {
    // A floppy drive saves its image to this file: nothing else may have it.
    for (const ImageFile& f : d.image_files_) {
        if (f.used && f.volume == vol && f.header_block == header_block) {
            return true;
        }
    }
    for (u32 i = 0; i < d.lock_slots_.size(); ++i) {
        const Dos::LockSlot& l = d.lock_slots_[i];
        if (&l != changed_lock && l.used && l.entry.volume == vol &&
            l.entry.header_block == header_block && (want_exclusive || l.exclusive)) {
            return true;
        }
    }
    for (const Dos::LockSlot& l : d.assign_lock_slots_) {
        if (&l != changed_lock && l.used && l.entry.volume == vol &&
            l.entry.header_block == header_block && (want_exclusive || l.exclusive)) {
            return true;
        }
    }
    for (u32 i = kConsoleOut + 1; i < d.files_.size(); ++i) {
        const Dos::FileSlot& f = d.files_[i];
        if (&f != changed_file && f.stream == Dos::Stream::File &&
            f.entry.volume == vol && f.entry.header_block == header_block &&
            (want_exclusive || f.exclusive)) {
            return true;
        }
    }
    return false;
}

bool DosOps::ram_is_at_or_below(const RamFs& ram, u32 node, u32 ancestor) {
    for (u32 cur = node; cur != RamFs::kNone && ram.valid(cur); cur = ram.parent(cur)) {
        if (cur == ancestor) {
            return true;
        }
    }
    return false;
}

bool DosOps::ram_node_path(const RamFs& ram, u32 node, char (&out)[Dos::kMaxPath]) {
    if (!ram.valid(node)) {
        return false;
    }
    if (node == 0) {
        out[0] = '\0';
        return true;
    }
    // Every component takes at least two bytes with its '/', so a path
    // that fits has fewer than kMaxPath / 2 of them.
    constexpr u32 kMaxDepth = Dos::kMaxPath / 2;
    u32 chain[kMaxDepth];
    u32 depth = 0;
    for (u32 cur = node; cur != 0 && cur != RamFs::kNone; cur = ram.parent(cur)) {
        if (depth >= kMaxDepth) {
            out[0] = '\0';
            return false;
        }
        chain[depth++] = cur;
    }
    u32 pos = 0;
    for (u32 i = depth; i-- > 0;) {
        const char* name = ram.node(chain[i]).name;
        if (pos != 0) {
            if (pos + 1 >= Dos::kMaxPath) {
                out[pos] = '\0';
                return false;
            }
            out[pos++] = '/';
        }
        for (u32 k = 0; name[k] != '\0'; ++k) {
            if (pos + 1 >= Dos::kMaxPath) {
                out[pos] = '\0';
                return false;
            }
            out[pos++] = name[k];
        }
    }
    out[pos] = '\0';
    return true;
}

void DosOps::split_parent_and_leaf(const char* resolved, char (&parent)[Dos::kMaxPath],
                                   const char*& leaf) {
    u32 slash = 0;
    bool has_slash = false;
    for (u32 i = 0; resolved[i] != '\0'; ++i) {
        if (resolved[i] == '/') {
            slash = i;
            has_slash = true;
        }
    }
    if (has_slash) {
        for (u32 i = 0; i < slash && i + 1 < Dos::kMaxPath; ++i) {
            parent[i] = resolved[i];
        }
        parent[slash < Dos::kMaxPath ? slash : Dos::kMaxPath - 1] = '\0';
        leaf = resolved + slash + 1;
    } else {
        parent[0] = '\0';
        leaf = resolved;
    }
}

void DosOps::ram_read(void* ctx, u32 addr, u32 pos, u8* dst, u32 n) {
    Dos& d = of(ctx);
    if (n == 0 || d.m_ == nullptr) {
        return;
    }
    if (d.high_ != nullptr) {
        d.high_->read(addr, pos, dst, n);
        return;
    }
    Bus b(*d.m_);
    const u8* src = b.bytes_at(addr + pos, n);
    if (src != nullptr) {
        for (u32 i = 0; i < n; ++i) {
            dst[i] = src[i];
        }
    }
}

void DosOps::ram_write(void* ctx, u32 addr, u32 pos, const u8* src, u32 n) {
    Dos& d = of(ctx);
    if (n == 0 || d.m_ == nullptr) {
        return;
    }
    if (d.high_ != nullptr) {
        d.high_->write(addr, pos, src, n);
        return;
    }
    Bus b(*d.m_);
    u8* dst = b.bytes_at(addr + pos, n);
    if (dst != nullptr) {
        for (u32 i = 0; i < n; ++i) {
            dst[i] = src[i];
        }
    }
}

// The leaf of path when it names an entry of the overlay directory
// dir_path; null otherwise. Names compare without regard to case.
const char* DosOps::overlay_leaf(const char* dir_path, const char* path) {
    u32 i = 0;
    for (; dir_path[i] != '\0'; ++i) {
        if (upper(dir_path[i]) != upper(path[i])) {
            return nullptr;
        }
    }
    if (dir_path[0] != '\0') {
        if (path[i] != '/') {
            return nullptr;
        }
        ++i;
    }
    const char* leaf = path + i;
    if (leaf[0] == '\0') {
        return nullptr;
    }
    for (const char* c = leaf; *c != '\0'; ++c) {
        if (*c == '/') {
            return nullptr;
        }
    }
    return leaf;
}

bool DosOps::overlay_dir_is(const char* dir_path, const char* path) {
    u32 i = 0;
    for (; dir_path[i] != '\0'; ++i) {
        if (upper(dir_path[i]) != upper(path[i])) {
            return false;
        }
    }
    return path[i] == '\0';
}

const Dos::OverlayFile* DosOps::overlay_file_at(const Dos& d, VolumeId vol, const char* path) {
    for (u32 i = 0; i < d.overlay_count_; ++i) {
        const Dos::Overlay& o = d.overlays_[i];
        if (!o.present || o.volume != vol) {
            continue;
        }
        const char* leaf = overlay_leaf(o.path, path);
        if (leaf == nullptr) {
            continue;
        }
        const u32 length = length_of(leaf);
        for (u32 f = 0; f < o.count; ++f) {
            if (same_name(leaf, length, o.files[f].name)) {
                return &o.files[f];
            }
        }
    }
    return nullptr;
}

const Dos::OverlayFile* DosOps::overlay_file_of(const Dos& d, const DirEntry& entry) {
    if (!is_overlay_key(entry.header_block)) {
        return nullptr;
    }
    const u32 key = entry.header_block - Dos::kOverlayKeyBase;
    const u32 overlay = key / Dos::kMaxOverlayFiles;
    const u32 file = key % Dos::kMaxOverlayFiles;
    if (overlay >= d.overlay_count_ || file >= d.overlays_[overlay].count) {
        return nullptr;
    }
    return &d.overlays_[overlay].files[file];
}

DirEntry DosOps::overlay_entry(VolumeId vol, const Dos::OverlayFile& file) {
    DirEntry entry{};
    copy_cstr(entry.name, file.name, sizeof entry.name);
    entry.size = file.size;
    entry.header_block = file.key;
    entry.volume = vol;
    return entry;
}

// The volume's own lookup, without the built-in files.
u32 DosOps::base_find(const Dos& d, VolumeId vol, const char* path, DirEntry& out) {
    if (const RamFs* fs = ram_fs_of(d, vol)) {
        u32 node = RamFs::kNone;
        const u32 err = fs->find_path(path, node);
        if (err != 0) {
            return err;
        }
        out = ram_entry(*fs, vol, node);
        return 0;
    }
    if (vol == Dos::kVolRomFonts) {
        if (path[0] != '\0') {
            return ERROR_OBJECT_NOT_FOUND;
        }
        out = rom_fonts_root();
        return 0;
    }
    const AdfVolume* disk = disk_of(d, vol);
    if (disk == nullptr) {
        return no_volume_error(d, vol);
    }
    const FsError err = adf_find(*disk, path, out);
    out.volume = vol;
    return err == FsError::Ok ? 0 : io_error_of(err);
}

// A built-in file that no file or directory of the volume hides.
const Dos::OverlayFile* DosOps::overlay_file_for_change(const Dos& d, VolumeId vol,
                                                        const char* path) {
    const Dos::OverlayFile* file = overlay_file_at(d, vol, path);
    if (file == nullptr) {
        return nullptr;
    }
    DirEntry entry{};
    return base_find(d, vol, path, entry) == 0 ? nullptr : file;
}

// The built-in files of the directory path, after its own entries; one
// that the directory hides is not among them.
void DosOps::list_overlay(const Dos& d, VolumeId vol, const char* path, DirVisitor visitor,
                          void* ctx) {
    if (visitor == nullptr) {
        return;
    }
    for (u32 i = 0; i < d.overlay_count_; ++i) {
        const Dos::Overlay& o = d.overlays_[i];
        if (!o.present || o.volume != vol || !overlay_dir_is(o.path, path)) {
            continue;
        }
        for (u32 f = 0; f < o.count; ++f) {
            char full[Dos::kMaxPath];
            DirEntry hidden{};
            if (!join_volume_path(path, o.files[f].name, full) ||
                base_find(d, vol, full, hidden) == 0) {
                continue;
            }
            visitor(ctx, overlay_entry(vol, o.files[f]));
        }
    }
}

u32 DosOps::fs_find(const Dos& d, VolumeId vol, const char* path, DirEntry& out) {
    const u32 err = base_find(d, vol, path, out);
    if (err != ERROR_OBJECT_NOT_FOUND) {
        return err;
    }
    const Dos::OverlayFile* file = overlay_file_at(d, vol, path);
    if (file == nullptr) {
        return err;
    }
    out = overlay_entry(vol, *file);
    return 0;
}

void DosOps::visit_on_drive(void* at, const DirEntry& entry) {
    const DriveVisit& v = *static_cast<const DriveVisit*>(at);
    if (v.visitor == nullptr) {
        return;
    }
    DirEntry on_drive = entry;
    on_drive.volume = v.vol;
    v.visitor(v.ctx, on_drive);
}

u32 DosOps::list_drive(const Dos& d, VolumeId vol, const char* path, DirVisitor visitor, void* ctx) {
    if (vol == Dos::kVolRomFonts) {
        if (path[0] != '\0') {
            return ERROR_OBJECT_NOT_FOUND;
        }
        list_overlay(d, vol, path, visitor, ctx);
        return 0;
    }
    const AdfVolume* disk = disk_of(d, vol);
    if (disk == nullptr) {
        return no_volume_error(d, vol);
    }
    DriveVisit v{visitor, ctx, vol};
    const FsError err = adf_list(*disk, path, visit_on_drive, &v);
    if (err != FsError::Ok) {
        return io_error_of(err);
    }
    list_overlay(d, vol, path, visitor, ctx);
    return 0;
}

u32 DosOps::fs_list(const Dos& d, VolumeId vol, const char* path, DirVisitor visitor, void* ctx) {
    if (const RamFs* fs = ram_fs_of(d, vol)) {
        u32 dir = RamFs::kNone;
        const u32 err = fs->find_path(path, dir);
        if (err != 0) {
            return err;
        }
        if (!fs->node(dir).is_dir) {
            return ERROR_OBJECT_WRONG_TYPE;
        }
        for (u32 child = fs->next_child(dir, RamFs::kNone); child != RamFs::kNone;
             child = fs->next_child(dir, child)) {
            if (visitor != nullptr) {
                visitor(ctx, ram_entry(*fs, vol, child));
            }
        }
        list_overlay(d, vol, path, visitor, ctx);
        return 0;
    }
    return list_drive(d, vol, path, visitor, ctx);
}

u32 DosOps::fs_list_from(const Dos& d, const DirEntry& dir, const char* path, u32 after_key,
                         bool from_start, DirVisitor visitor, void* ctx) {
    if (const RamFs* fs = ram_fs_of(d, dir.volume)) {
        if (dir.header_block == 0) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        const u32 dir_node = dir.header_block - 1;
        if (!fs->valid(dir_node)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        if (!fs->node(dir_node).is_dir) {
            return ERROR_OBJECT_WRONG_TYPE;
        }
        const u32 start = (from_start || after_key == 0) ? RamFs::kNone : (after_key - 1);
        for (u32 child = fs->next_child(dir_node, start); child != RamFs::kNone;
             child = fs->next_child(dir_node, child)) {
            if (visitor != nullptr) {
                visitor(ctx, ram_entry(*fs, dir.volume, child));
            }
        }
        list_overlay(d, dir.volume, path, visitor, ctx);
        return 0;
    }
    return list_drive(d, dir.volume, path, visitor, ctx);
}

u32 DosOps::fs_read(const Dos& d, const DirEntry& entry, u32 pos, u8* dst, u32 n, u32& got) {
    if (const Dos::OverlayFile* file = overlay_file_of(d, entry)) {
        const u32 left = pos < file->size ? file->size - pos : 0;
        const u32 count = n < left ? n : left;
        for (u32 i = 0; i < count; ++i) {
            dst[i] = file->data[pos + i];
        }
        got = count;
        return 0;
    }
    if (const RamFs* fs = ram_fs_of(d, entry.volume)) {
        if (entry.header_block == 0) {
            got = 0;
            return ERROR_OBJECT_NOT_FOUND;
        }
        return fs->read(entry.header_block - 1, pos, dst, n, got);
    }
    const AdfVolume* disk = disk_of(d, entry.volume);
    if (disk == nullptr) {
        got = 0;
        return no_volume_error(d, entry.volume);
    }
    const FsError err = adf_read(*disk, entry, pos, dst, n, got);
    return err == FsError::Ok ? 0 : io_error_of(err);
}

u32 DosOps::fs_size(const Dos& d, const DirEntry& entry) {
    if (const Dos::OverlayFile* file = overlay_file_of(d, entry)) {
        return file->size;
    }
    if (const RamFs* fs = ram_fs_of(d, entry.volume)) {
        if (entry.header_block == 0) {
            return 0;
        }
        const u32 node = entry.header_block - 1;
        if (!fs->valid(node) || fs->node(node).is_dir) {
            return 0;
        }
        return fs->node(node).size;
    }
    // A disk that can be written is asked, as another handle may have changed the file.
    if (!entry.is_dir && writable_disk(d, entry.volume)) {
        u8 header_buf[amiga_fs_detail::block_bytes];
        FsError error = FsError::Ok;
        const u8* header =
            amiga_fs_detail::load_header(d.drives_[entry.volume].volume, entry.header_block,
                                         header_buf, error);
        return header != nullptr ? amiga_fs_detail::long_at(header, amiga_fs_detail::l_size)
                                 : entry.size;
    }
    return entry.size;
}

void DosOps::fs_canonical(const Dos& d, VolumeId vol, const char* resolved,
                          char (&out)[Dos::kMaxPath]) {
    if (resolved[0] == '\0') {
        out[0] = '\0';
        return;
    }
    char probe[Dos::kMaxPath];
    u32 out_pos = 0;
    u32 i = 0;
    while (resolved[i] != '\0') {
        u32 comp_len = 0;
        while (resolved[i + comp_len] != '\0' && resolved[i + comp_len] != '/') {
            ++comp_len;
        }
        if (out_pos != 0 && out_pos + 1 < Dos::kMaxPath) {
            probe[out_pos] = '/';
            out[out_pos] = '/';
            ++out_pos;
        }
        u32 p_pos = out_pos;
        for (u32 k = 0; k < comp_len && p_pos + 1 < Dos::kMaxPath; ++k) {
            probe[p_pos++] = resolved[i + k];
        }
        probe[p_pos] = '\0';
        DirEntry e{};
        const char* name = probe + out_pos;
        if (fs_find(d, vol, probe, e) == 0 && e.name[0] != '\0') {
            name = e.name;
        }
        for (u32 k = 0; name[k] != '\0' && out_pos + 1 < Dos::kMaxPath; ++k) {
            out[out_pos] = name[k];
            probe[out_pos] = name[k];
            ++out_pos;
        }
        i += comp_len;
        if (resolved[i] == '/') {
            ++i;
        }
    }
    out[out_pos] = '\0';
}

u32 DosOps::fs_meta(const Dos& d, const DirEntry& entry, FsMeta& out) {
    if (const Dos::OverlayFile* file = overlay_file_of(d, entry)) {
        out = FsMeta{};
        out.type = ST_FILE;
        out.size = file->size;
        out.num_blocks = file->size == 0 ? 0 : (file->size - 1) / 512 + 1;
        out.protection = kFibfWrite | kFibfDelete;
        return 0;
    }
    if (const RamFs* fs = ram_fs_of(d, entry.volume)) {
        if (entry.header_block == 0) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        const u32 node = entry.header_block - 1;
        if (!fs->valid(node)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        const RamFs::Node& n = fs->node(node);
        out.type = node == 0 ? ST_ROOT : (n.is_dir ? ST_USERDIR : ST_FILE);
        out.size = n.is_dir ? 0 : n.size;
        out.num_blocks = n.is_dir || n.size == 0 ? 0 : (n.size - 1) / 512 + 1;
        out.protection = n.protection;
        out.days = n.date.days;
        out.minute = n.date.minute;
        out.tick = n.date.tick;
        const u32 clen = length_of(n.comment);
        out.comment_len = clen < Dos::kMaxComment ? clen : Dos::kMaxComment;
        for (u32 i = 0; i < out.comment_len; ++i) {
            out.comment[i] = n.comment[i];
        }
        out.comment[out.comment_len] = '\0';
        out.owner = n.owner;
        return 0;
    }
    if (entry.volume == Dos::kVolRomFonts) {
        out = FsMeta{};
        out.type = ST_ROOT;
        return 0;
    }
    using namespace amiga_fs_detail;
    FsError error = FsError::Ok;
    const AdfVolume* disk = disk_of(d, entry.volume);
    if (disk == nullptr) {
        return no_volume_error(d, entry.volume);
    }
    u8 header_buf[block_bytes];
    const u8* header = load_header(*disk, entry.header_block, header_buf, error);
    if (header == nullptr) {
        return io_error_of(error);
    }
    const u32 payload = disk->ffs ? block_bytes : block_bytes - ofs_header_bytes;
    // The size is the header's own, which a write to the disk may have changed.
    const u32 size = entry.is_dir ? 0 : long_at(header, l_size);
    out.type = long_at(header, l_sec_type);
    out.size = size;
    out.num_blocks = entry.is_dir ? 0 : (size + payload - 1) / payload;
    out.protection = long_at(header, block_longs - 48);
    out.days = long_at(header, block_longs - 23);
    out.minute = long_at(header, block_longs - 22);
    out.tick = long_at(header, block_longs - 21);
    const u8* comment = header + (block_longs - 46) * 4;
    out.comment_len = comment[0] < Dos::kMaxComment ? comment[0] : Dos::kMaxComment;
    for (u32 i = 0; i < out.comment_len; ++i) {
        out.comment[i] = static_cast<char>(comment[1 + i]);
    }
    out.comment[out.comment_len] = '\0';
    out.owner = 0;
    return 0;
}

// The IoErr code a call that used the writer ends with, 0 for success.
// The disk is flushed once, whatever the result, unless the writer
// refused before it wrote anything. A change that is written but cannot
// be flushed fails too.
u32 DosOps::finish_write(const Dos& d, VolumeId vol, FsError result) {
    const BlockSource& source = d.drives_[vol].volume.source;
    const bool flushed =
        result == FsError::ReadOnly || source.flush == nullptr || source.flush(source.ctx);
    if (result != FsError::Ok) {
        return io_error_of(result);
    }
    return flushed ? 0 : ERROR_NOT_A_DOS_DISK;
}

// Finds the target for the file at the path, to be made or written anew.
// Fails when the disk cannot be written, the path is the root, its
// directory is not there, or the name is a directory or a file that is
// write protected or in use. Returns the IoErr code.
u32 DosOps::find_disk_target(Dos& d, VolumeId vol, const char* resolved, DiskTarget& t) {
    if (!writable_disk(d, vol)) {
        return ERROR_DISK_WRITE_PROTECTED;
    }
    if (resolved[0] == '\0') {
        return ERROR_OBJECT_WRONG_TYPE;
    }
    char parent[Dos::kMaxPath];
    split_parent_and_leaf(resolved, parent, t.leaf);
    u32 err = fs_find(d, vol, parent, t.dir);
    if (err != 0) {
        return err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : err;
    }
    if (!t.dir.is_dir) {
        return ERROR_DIR_NOT_FOUND;
    }
    // A built-in file of the name is not there to replace: the new
    // file hides it.
    err = base_find(d, vol, resolved, t.file);
    t.exists = err == 0;
    if (!t.exists) {
        return err == ERROR_OBJECT_NOT_FOUND ? 0 : err;
    }
    if (t.file.is_dir) {
        return ERROR_OBJECT_EXISTS;
    }
    if (disk_denies(d, t.file, kFibfWrite)) {
        return ERROR_WRITE_PROTECTED;
    }
    return object_busy(d, vol, t.file.header_block, true) ||
                   archive_file_guarded(d, vol, t.file.header_block)
               ? ERROR_OBJECT_IN_USE
               : 0;
}

// Makes the target's file, or empties the one that is there.
FsError DosOps::start_disk_file(const Dos& d, VolumeId vol, DiskTarget& t) {
    const AdfVolume& disk = d.drives_[vol].volume;
    if (t.exists) {
        t.file.size = 0;
        return adf_set_size(disk, t.file.header_block, 0, amiga_now(d));
    }
    const FsError error =
        adf_create_file(disk, t.dir.header_block, t.leaf, amiga_now(d), t.file);
    t.file.volume = vol;
    return error;
}

// Writes a whole file to a disk, made or emptied first; one that cannot be
// written to the end is not left behind. Returns the IoErr code.
u32 DosOps::write_disk_file(Dos& d, VolumeId vol, const char* resolved, const u8* data, u32 bytes) {
    DiskTarget t{};
    const u32 err = find_disk_target(d, vol, resolved, t);
    if (err != 0) {
        return err;
    }
    const AdfVolume& disk = d.drives_[vol].volume;
    FsError result = start_disk_file(d, vol, t);
    if (result == FsError::Ok) {
        u32 written = 0;
        result = adf_write(disk, t.file.header_block, 0, data, bytes, amiga_now(d), written);
        if (result != FsError::Ok) {
            adf_delete(disk, t.file.header_block, amiga_now(d));
        }
    }
    return finish_write(d, vol, result);
}

// Deletes the file at the path, or with allow_dir an empty directory
// too. Returns the IoErr code.
u32 DosOps::delete_disk_object(Dos& d, VolumeId vol, const char* resolved, bool allow_dir) {
    if (overlay_file_for_change(d, vol, resolved) != nullptr) {
        return ERROR_WRITE_PROTECTED;
    }
    if (!writable_disk(d, vol)) {
        return ERROR_DISK_WRITE_PROTECTED;
    }
    if (resolved[0] == '\0') {
        return ERROR_OBJECT_WRONG_TYPE;
    }
    DirEntry entry{};
    const u32 err = fs_find(d, vol, resolved, entry);
    if (err != 0) {
        return err;
    }
    if (entry.is_dir && !allow_dir) {
        return ERROR_OBJECT_WRONG_TYPE;
    }
    if (object_busy(d, vol, entry.header_block, true) ||
        archive_file_guarded(d, vol, entry.header_block)) {
        return ERROR_OBJECT_IN_USE;
    }
    if (disk_denies(d, entry, kFibfDelete)) {
        return ERROR_DELETE_PROTECTED;
    }
    if (entry.is_dir) {
        ++d.names_changed_;
    }
    return finish_write(d, vol,
                        adf_delete(d.drives_[vol].volume, entry.header_block, amiga_now(d)));
}

// Moves the object at old_resolved to new_resolved on one disk. Returns
// the IoErr code.
u32 DosOps::rename_disk_object(Dos& d, VolumeId vol, const char* old_resolved,
                               const char* new_resolved) {
    if (overlay_file_for_change(d, vol, old_resolved) != nullptr) {
        return ERROR_WRITE_PROTECTED;
    }
    if (!writable_disk(d, vol)) {
        return ERROR_DISK_WRITE_PROTECTED;
    }
    DirEntry object{};
    u32 err = fs_find(d, vol, old_resolved, object);
    if (err != 0) {
        return err;
    }
    if (is_root_entry(d, object)) {
        return ERROR_OBJECT_IN_USE;
    }
    if (new_resolved[0] == '\0') {
        return ERROR_OBJECT_EXISTS;
    }
    char parent[Dos::kMaxPath];
    const char* leaf = nullptr;
    split_parent_and_leaf(new_resolved, parent, leaf);
    DirEntry dir{};
    err = fs_find(d, vol, parent, dir);
    if (err != 0) {
        return err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : err;
    }
    if (!dir.is_dir) {
        return ERROR_DIR_NOT_FOUND;
    }
    if (object.is_dir) {
        ++d.names_changed_;
    }
    const FsError result = adf_rename(d.drives_[vol].volume, object.header_block,
                                      dir.header_block, leaf, amiga_now(d));
    const u32 code = finish_write(d, vol, result);
    // A directory moved into itself or below.
    return result == FsError::Loop ? ERROR_OBJECT_IN_USE : code;
}

// Makes the directory at the path. Returns the IoErr code.
u32 DosOps::create_disk_dir(Dos& d, VolumeId vol, const char* resolved, DirEntry& entry) {
    if (!writable_disk(d, vol)) {
        return ERROR_DISK_WRITE_PROTECTED;
    }
    if (resolved[0] == '\0') {
        return ERROR_OBJECT_EXISTS;
    }
    char parent[Dos::kMaxPath];
    const char* leaf = nullptr;
    split_parent_and_leaf(resolved, parent, leaf);
    DirEntry dir{};
    const u32 err = fs_find(d, vol, parent, dir);
    if (err != 0) {
        return err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : err;
    }
    if (!dir.is_dir) {
        return ERROR_DIR_NOT_FOUND;
    }
    ++d.names_changed_;
    const FsError result =
        adf_create_dir(d.drives_[vol].volume, dir.header_block, leaf, amiga_now(d), entry);
    entry.volume = vol;
    return finish_write(d, vol, result);
}

// Ends a call that changed an object of a disk: D0 is DOSTRUE, or the
// error is the IoErr code.
bool DosOps::finish_change(Dos& d, Bus& b, u32 err) {
    if (err != 0) {
        fail(d, b, err, DOSFALSE);
        return false;
    }
    native::set_result(b.machine(), DOSTRUE);
    return true;
}

// The path of the object at header_block from the root, which its
// headers give on the way up, put together from the end of a buffer.
// False when a header cannot be read or the path does not fit.
bool DosOps::disk_path_of(const AdfVolume& disk, u32 header_block,
                          char (&out)[Dos::kMaxPath]) {
    using namespace amiga_fs_detail;
    char tmp[Dos::kMaxPath];
    u32 at = Dos::kMaxPath - 1;
    tmp[at] = '\0';
    u8 buf[block_bytes];
    FsError error = FsError::Ok;
    u32 block = header_block;
    for (u32 step = 0; block != disk.root_block; ++step) {
        const u8* header = load_header(disk, block, buf, error);
        const u32 length = header != nullptr ? header[l_name * 4] : 0;
        if (header == nullptr || step >= Dos::kMaxPath / 2 || length > name_max ||
            length + 1 > at) {
            return false;
        }
        if (at != Dos::kMaxPath - 1) {
            tmp[--at] = '/';
        }
        at -= length;
        __builtin_memcpy(tmp + at, header + l_name * 4 + 1, length);
        block = long_at(header, l_parent);
    }
    copy_cstr(out, tmp + at, Dos::kMaxPath);
    return true;
}

// After a rename, the locks and files on the disk, and the CLIs' current
// directory names, have the paths their headers give now.
void DosOps::refresh_disk_paths(Dos& d, Bus& b, VolumeId vol) {
    const AdfVolume& disk = d.drives_[vol].volume;
    const auto refresh = [&](DirEntry& entry, char (&path)[Dos::kMaxPath]) {
        char fresh[Dos::kMaxPath];
        if (entry.header_block == disk.root_block ||
            !disk_path_of(disk, entry.header_block, fresh)) {
            return;
        }
        copy_cstr(path, fresh, sizeof path);
        const char* leaf = fresh;
        for (const char* c = fresh; *c != '\0'; ++c) {
            leaf = *c == '/' ? c + 1 : leaf;
        }
        copy_cstr(entry.name, leaf, sizeof entry.name);
    };
    for (u32 i = 0; i < d.lock_slots_.size(); ++i) {
        Dos::LockSlot& l = d.lock_slots_[i];
        if (l.used && l.entry.volume == vol) {
            refresh(l.entry, l.path);
        }
    }
    for (Dos::LockSlot& l : d.assign_lock_slots_) {
        if (l.used && l.entry.volume == vol) {
            refresh(l.entry, l.path);
        }
    }
    for (u32 i = kConsoleOut + 1; i < d.files_.size(); ++i) {
        Dos::FileSlot& f = d.files_[i];
        if (f.stream == Dos::Stream::File && f.entry.volume == vol) {
            refresh(f.entry, f.path);
        }
    }
    for (u32 i = 0; i < d.procs_.size(); ++i) {
        Dos::ProcContext& p = d.procs_[i];
        const u32 cur = p.used && p.cli != 0 ? b.r32(p.process + pr_CurrentDir) : 0;
        const Dos::LockSlot* slot = b.ok() && cur != 0 ? find_lock_slot(d, cur) : nullptr;
        if (slot != nullptr && slot->entry.volume == vol) {
            char full_name[kMaxName];
            format_volume_path(path_volume_name(d, vol), slot->path, full_name,
                               sizeof full_name);
            put_bstr(b, p.set_name, full_name, 255);
            b.w32(p.cli + cli_SetName, p.set_name >> 2);
        }
    }
}

// Open for a file on a disk: found, or made or emptied when the mode asks
// for it and the disk can be written. Disks that can be written keep the
// protection and exclusive-use rules RAM: has.
void DosOps::open_disk(Dos& d, Bus& b, i64 slot, VolumeId vol, const char* resolved, u32 mode) {
    const bool tracked = writable_disk(d, vol);
    if (mode != MODE_OLDFILE && !tracked) {
        fail(d, b, ERROR_DISK_WRITE_PROTECTED, 0);
        return;
    }
    DirEntry entry{};
    bool exclusive = false;
    u32 err = fs_find(d, vol, resolved, entry);
    if (mode == MODE_NEWFILE || (mode == MODE_READWRITE && err == ERROR_OBJECT_NOT_FOUND)) {
        if (slot < 0) {
            no_memory_for(d, b, "file handle");
            return;
        }
        DiskTarget target{};
        err = find_disk_target(d, vol, resolved, target);
        if (err == 0) {
            err = finish_write(d, vol, start_disk_file(d, vol, target));
        }
        entry = target.file;
        exclusive = mode == MODE_NEWFILE;
    } else if (err == 0) {
        const u32 needs = mode == MODE_READWRITE ? kFibfWrite : kFibfRead;
        if (entry.is_dir) {
            err = ERROR_OBJECT_WRONG_TYPE;
        } else if (tracked && disk_denies(d, entry, needs)) {
            err = needs == kFibfWrite ? ERROR_WRITE_PROTECTED : ERROR_READ_PROTECTED;
        } else if (tracked && object_busy(d, vol, entry.header_block, false)) {
            err = ERROR_OBJECT_IN_USE;
        } else if (mode == MODE_READWRITE && archive_file_guarded(d, vol, entry.header_block)) {
            err = ERROR_OBJECT_IN_USE;
        } else if (slot < 0) {
            no_memory_for(d, b, "file handle");
            return;
        }
    }
    if (err != 0) {
        fail(d, b, err, 0);
        return;
    }
    char canonical[Dos::kMaxPath];
    fs_canonical(d, vol, resolved, canonical);
    open_slot(d, static_cast<u32>(slot),
              make_file_slot(Dos::Stream::File, entry, canonical, d.cur_owner(), exclusive));
    init_handle(d, b, static_cast<u32>(slot), false);
    native::set_result(b.machine(), handle_bptr(d, static_cast<u32>(slot)));
}

// Writes bytes at the position of a handle on a disk; false, with IoErr
// set, if they cannot all be stored. A disk that fills up keeps what fitted.
bool DosOps::write_disk(Dos& d, Bus& b, Dos::FileSlot& f, const u8* data, u32 bytes) {
    const VolumeId vol = f.entry.volume;
    if (!writable_disk(d, vol)) {
        set_io_err(d, b, ERROR_DISK_WRITE_PROTECTED);
        return false;
    }
    f.has_unget = false;
    f.has_last = false;
    if (bytes == 0) {
        return true;
    }
    if (disk_denies(d, f.entry, kFibfWrite)) {
        set_io_err(d, b, ERROR_WRITE_PROTECTED);
        return false;
    }
    // A handle opened for reading cannot write a file a mounted archive reads.
    if (archive_file_guarded(d, vol, f.entry.header_block)) {
        set_io_err(d, b, ERROR_OBJECT_IN_USE);
        return false;
    }
    u32 written = 0;
    const FsError result = adf_write(d.drives_[vol].volume, f.entry.header_block, f.pos, data,
                                     bytes, amiga_now(d), written);
    // The data is flushed when the handle closes: a flush for every
    // Write would reach the medium once per buffered chunk.
    const u32 err = result == FsError::Ok ? 0 : finish_write(d, vol, result);
    f.pos += written;
    f.entry.size = fs_size(d, f.entry);
    if (err != 0) {
        set_io_err(d, b, err);
        return false;
    }
    return true;
}

bool Dos::refresh_overlays(Bus& b) {
    if (overlays_resolving_ || overlay_count_ == 0 ||
        (overlays_current_ && overlays_names_seen_ == names_changed_ &&
         overlays_ram_seen_ == ram_.dir_changes())) {
        return b.ok();
    }
    overlays_resolving_ = true;
    bool resolved_all = true;
    for (u32 i = 0; i < overlay_count_; ++i) {
        overlays_[i].present = false;
    }
    for (u32 i = 0; i < overlay_count_; ++i) {
        Overlay& o = overlays_[i];
        VolumeId vol = kVolDf0;
        char resolved[kMaxPath];
        u32 error = 0;
        if (!DosOps::resolve(*this, b, o.dir, vol, resolved, error, 0, 0, true)) {
            // Only a name that resolved is kept: a failure may have a cause
            // the counts do not follow.
            resolved_all = false;
            continue;
        }
        DirEntry entry{};
        if (DosOps::fs_find(*this, vol, resolved, entry) == 0 && entry.is_dir) {
            o.present = true;
            o.volume = vol;
            copy_cstr(o.path, resolved, kMaxPath);
        }
    }
    overlays_resolving_ = false;
    overlays_current_ = resolved_all && b.ok();
    overlays_names_seen_ = names_changed_;
    overlays_ram_seen_ = ram_.dir_changes();
    return b.ok();
}

bool Dos::add_rom_overlay(const char* dir, const RomFile* files, u32 count) {
    if (dir == nullptr || files == nullptr || overlay_count_ >= kMaxOverlays ||
        count > kMaxOverlayFiles || length_of(dir) >= kMaxPath) {
        return false;
    }
    for (u32 i = 0; i < count; ++i) {
        if (files[i].name == nullptr || files[i].name[0] == '\0' ||
            length_of(files[i].name) > kMaxComponent ||
            (files[i].data == nullptr && files[i].size != 0)) {
            return false;
        }
    }
    Overlay& o = overlays_[overlay_count_];
    o = Overlay{};
    copy_cstr(o.dir, dir, kMaxPath);
    o.count = count;
    for (u32 i = 0; i < count; ++i) {
        copy_cstr(o.files[i].name, files[i].name, sizeof o.files[i].name);
        o.files[i].data = files[i].data;
        o.files[i].size = files[i].size;
        o.files[i].key = kOverlayKeyBase + overlay_count_ * kMaxOverlayFiles + i;
    }
    ++overlay_count_;
    overlays_current_ = false;
    if (m_ == nullptr) {
        return true;
    }
    Bus b(*m_);
    return refresh_overlays(b);
}

}
