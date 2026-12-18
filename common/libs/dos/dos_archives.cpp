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

#include "../../archive/archive_sniff.hpp"
#include "dos_internal.hpp"

#include <new>

namespace hombre {

using namespace dos_detail;

namespace {

// A device name "LH3" or "LZ12": the kind letter and the number.
void write_device_name(char (&out)[8], char kind, u32 unit) {
    out[0] = 'L';
    out[1] = kind;
    char digits[8];
    u32 n = 0;
    do {
        digits[n++] = static_cast<char>('0' + unit % 10);
        unit /= 10;
    } while (unit != 0 && n < sizeof digits);
    u32 at = 2;
    while (n != 0 && at + 1 < sizeof out) {
        out[at++] = digits[--n];
    }
    out[at] = '\0';
}

// Orders archives by unit, LHA before LZX within a unit.
u64 order_key(const Dos::ArchiveSlot& slot) {
    return static_cast<u64>(slot.unit) * 2 + (slot.kind == 'Z' ? 1 : 0);
}

void log_line(void* ctx, const char* line) {
    (void)ctx;
    LogLine().text(line).send();
}

}

RamFs::Store Dos::ram_store() const {
    return RamFs::Store{
        const_cast<Dos*>(this),
        DosOps::ram_alloc,
        DosOps::ram_free,
        DosOps::ram_read,
        DosOps::ram_write,
        DosOps::ram_now,
        high_ != nullptr ? DosOps::ram_grow : nullptr,
        high_ != nullptr ? DosOps::ram_take_table : nullptr,
        high_ != nullptr ? DosOps::ram_give_table : nullptr,
    };
}

const Dos::ArchiveSlot* Dos::archive_slot(VolumeId vol) const {
    if (vol < kVolFirstArchive) {
        return nullptr;
    }
    const ArchiveSlot* slot = archives_.get(vol - kVolFirstArchive);
    return slot != nullptr && slot->used ? slot : nullptr;
}

const char* Dos::volume_name(VolumeId vol) const {
    if (vol < kMaxDrives) {
        return has_disk(vol) ? drives_[vol].volume.name : "";
    }
    const ArchiveSlot* slot = archive_slot(vol);
    return slot != nullptr ? slot->volume->fs().node(0).name : "";
}

VolumeId Dos::archive_by_device(const char* device) const {
    if (device == nullptr) {
        return kNoVolume;
    }
    u32 len = length_of(device);
    if (len != 0 && device[len - 1] == ':') {
        --len;
    }
    return DosOps::archive_of_device(*this, device, len);
}

VolumeId Dos::next_archive_volume(VolumeId after) const {
    bool have_after = false;
    u64 after_key = 0;
    if (after != kNoVolume) {
        const ArchiveSlot* slot = archive_slot(after);
        if (slot != nullptr) {
            have_after = true;
            after_key = order_key(*slot);
        }
    }
    VolumeId best = kNoVolume;
    u64 best_key = 0;
    for (u32 i = 0; i < archives_.size(); ++i) {
        const ArchiveSlot& slot = archives_[i];
        if (!slot.used) {
            continue;
        }
        const u64 key = order_key(slot);
        if (have_after && key <= after_key) {
            continue;
        }
        if (best == kNoVolume || key < best_key) {
            best = kVolFirstArchive + i;
            best_key = key;
        }
    }
    return best;
}

VolumeId Dos::next_disk_volume(VolumeId after) const {
    if (after == kNoVolume) {
        return 0;
    }
    if (after + 1 < kMaxDrives) {
        return after + 1;
    }
    if (after < kMaxDrives) {
        return next_archive_volume(kNoVolume);
    }
    return archive_slot(after) != nullptr ? next_archive_volume(after) : kNoVolume;
}

void Dos::set_archive_memory(const HighBlockSource& source) {
    archive_memory_ = source;
}

u64 Dos::trim_archive_cache(u64 bytes) {
    return archive_cache_ != nullptr ? archive_cache_->trim(bytes) : 0;
}

Dos::ArchiveBusy Dos::archive_busy(VolumeId vol) const {
    ArchiveBusy busy;
    if (archive_slot(vol) == nullptr) {
        return busy;
    }
    for (u32 i = 0; i < lock_slots_.size(); ++i) {
        const LockSlot& l = lock_slots_[i];
        if (l.used && l.entry.volume == vol) {
            ++busy.locks;
        }
    }
    for (u32 i = kConsoleOut + 1; i < files_.size(); ++i) {
        const FileSlot& f = files_[i];
        if (f.stream == Stream::File && f.entry.volume == vol) {
            ++busy.files;
        }
    }
    for (const LockSlot& l : assign_lock_slots_) {
        if (l.used && l.entry.volume == vol) {
            ++busy.assign_locks;
        }
    }
    (void)anchors_.find_if([&](const AnchorSlot& a) {
        busy.anchors += a.cur_entry.volume == vol ? 1u : 0u;
        return false;
    });
    (void)notifies_.find_if([&](const NotifySlot& n) {
        busy.notifies += n.vol == vol ? 1u : 0u;
        return false;
    });
    return busy;
}

void Dos::free_archives(bool guest_alive) {
    for (u32 i = 0; i < archives_.size(); ++i) {
        ArchiveSlot& slot = archives_[i];
        if (!slot.used) {
            continue;
        }
        if (guest_alive && slot.guest != 0 && exec_ != nullptr) {
            exec_->free_mem(slot.guest, slot.guest_bytes);
        }
        delete slot.volume;
        slot = ArchiveSlot{};
    }
    archives_.reset();
    delete archive_cache_;
    archive_cache_ = nullptr;
}

Dos::~Dos() {
    // The machine may be gone: the nodes of an archive's write layer must
    // not give their memory back to its exec.
    m_ = nullptr;
    free_archives(false);
    // RAM: lies in memory that goes with the machine, as at a restart.
    ram_.reset();
}

Dos::MountResult Dos::mount_archive(ArchiveSource* source, const char* file_name,
                                    i32 unit_wanted, char wanted_kind) {
    MountResult result;
    // The source is ours from now on, whatever happens.
    struct Owned {
        ArchiveSource* source;
        ~Owned() { delete source; }
    } owned{source};
    if (m_ == nullptr || exec_ == nullptr || source == nullptr) {
        result.error = ArchiveError::NoMemory;
        return result;
    }
    if (archive_cache_ == nullptr) {
        archive_cache_ = ::new (std::nothrow) ArchiveCache(archive_memory_);
        if (archive_cache_ == nullptr) {
            result.error = ArchiveError::NoMemory;
            return result;
        }
    }

    // What kind of archive it is decides the device name.
    u8 head[kArchiveSniffBytes]{};
    const u64 size = source->size();
    const u32 head_bytes = size < sizeof head ? static_cast<u32>(size) : sizeof head;
    if (head_bytes != 0 && source->read(0, head, head_bytes) != ArchiveSource::Status::Ok) {
        result.error = ArchiveError::Damaged;
        return result;
    }
    const ArchiveFormat format = archive_sniff(head, head_bytes);
    if (format == ArchiveFormat::None) {
        result.error = ArchiveError::NotArchive;
        return result;
    }
    const char kind = format == ArchiveFormat::Lzx ? 'Z' : 'H';

    // The lowest free unit of the kind, or the one asked for when free.
    const auto unit_taken = [&](u32 unit) {
        for (u32 i = 0; i < archives_.size(); ++i) {
            const ArchiveSlot& s = archives_[i];
            if (s.used && s.kind == kind && s.unit == unit) {
                return true;
            }
        }
        return false;
    };
    u32 unit = 0;
    const char* note = nullptr;
    char wanted_device[8]{};
    if (unit_wanted >= 0) {
        write_device_name(wanted_device, wanted_kind != 0 ? wanted_kind : kind,
                          static_cast<u32>(unit_wanted));
        if (wanted_kind != 0 && wanted_kind != kind) {
            note = "is not the kind of archive";
        } else if (unit_taken(static_cast<u32>(unit_wanted))) {
            note = "is taken";
        } else {
            unit = static_cast<u32>(unit_wanted);
        }
    }
    if (note != nullptr || unit_wanted < 0) {
        unit = 0;
        while (unit_taken(unit)) {
            ++unit;
        }
    }
    char device[8]{};
    write_device_name(device, kind, unit);

    u32 slot_index = 0;
    while (slot_index < archives_.size() && archives_[slot_index].used) {
        ++slot_index;
    }
    if (!archives_.reserve(slot_index)) {
        result.error = ArchiveError::NoMemory;
        return result;
    }

    DosStamp volume_date{};
    if (!source->date(volume_date)) {
        volume_date = DosOps::current_stamp(*this);
    }
    const u32 serial = ++archive_serial_;
    ArchiveVolume* volume = ::new (std::nothrow) ArchiveVolume(*archive_cache_, serial, source);
    if (volume == nullptr) {
        result.error = ArchiveError::NoMemory;
        return result;
    }
    owned.source = nullptr;  // the volume owns it now
    struct Pending {
        ArchiveVolume* volume;
        ~Pending() { delete volume; }
    } pending{volume};

    const ArchiveBuildResult built =
        volume->build(ram_store(), file_name, device, volume_date, log_line, nullptr);
    if (built.error != ArchiveError::None) {
        result.error = built.error;
        return result;
    }

    // The guest side: a volume node, a device node, their names and the
    // port, in one block.
    Bus b(*m_);
    const u32 bytes = kVolumeBytes + kDeviceBytes + kPortBytes;
    const u32 guest = exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (guest == 0) {
        result.error = ArchiveError::NoMemory;
        return result;
    }
    const u32 volume_node = guest;
    const u32 device_node = guest + kVolumeBytes;
    const u32 port = guest + kVolumeBytes + kDeviceBytes;
    const char* name = volume->fs().node(0).name;
    b.w32(volume_node + dol_Type, DLT_VOLUME);
    b.w32(volume_node + dol_Task, port);
    b.w32(volume_node + dol_VolumeDate + ds_Days, volume_date.days);
    b.w32(volume_node + dol_VolumeDate + ds_Minute, volume_date.minutes);
    b.w32(volume_node + dol_VolumeDate + ds_Tick, volume_date.ticks);
    b.w32(volume_node + dol_DiskType, ID_DOS_DISK);
    put_bstr(b, volume_node + DosList_SIZEOF, name, 30);
    b.w32(volume_node + dol_Name, (volume_node + DosList_SIZEOF) >> 2);
    b.w32(device_node + dol_Type, DLT_DEVICE);
    b.w32(device_node + dol_Task, port);
    put_bstr(b, device_node + DosList_SIZEOF, device, kMaxComponent);
    b.w32(device_node + dol_Name, (device_node + DosList_SIZEOF) >> 2);
    b.w8(port + LN_TYPE, NT_MSGPORT);
    new_list(b, port + MP_MSGLIST);
    if (!b.ok()) {
        exec_->free_mem(guest, bytes);
        result.error = ArchiveError::NoMemory;
        return result;
    }

    // The DOS list changes with it, under its locks.
    LockSet locks(*exec_);
    if (!take_locks(*exec_, locks,
                    exec_->may_wait() ? LockWait::Block : LockWait::WhenFree,
                    [this](LockSet& set) { DosOps::list_change_locks(*this, false, set); })) {
        exec_->free_mem(guest, bytes);
        result.error = ArchiveError::NoMemory;
        return result;
    }
    ArchiveSlot& slot = archives_[slot_index];
    slot = ArchiveSlot{};
    slot.used = true;
    slot.volume = volume;
    pending.volume = nullptr;
    copy_cstr(slot.device, device, sizeof slot.device);
    slot.unit = unit;
    slot.kind = kind;
    slot.volume_node = volume_node;
    slot.device_node = device_node;
    slot.port = port;
    slot.guest = guest;
    slot.guest_bytes = bytes;
    slot.serial = serial;
    u32 source_volume = 0;
    u32 source_header = 0;
    if (volume->source().dos_file(source_volume, source_header)) {
        slot.source_vol = source_volume;
        slot.source_header = source_header;
    }
    slot.files = built.files;
    slot.damaged = built.damaged;
    slot.damaged_after = built.damaged_after;
    DosOps::relink_dos_list(*this, b);

    result.vol = kVolFirstArchive + slot_index;
    copy_cstr(result.device, device, sizeof result.device);
    copy_cstr(result.volume, name, sizeof result.volume);
    result.files = built.files;
    result.damaged = built.damaged;
    result.damaged_after = built.damaged ? built.damaged_after : 0;

    if (note != nullptr) {
        LogLine().text("archive: ").text(wanted_device).text(": unit ").dec(
            static_cast<u32>(unit_wanted)).text(" ").text(note).text(", mounted as ")
            .text(device).send();
    }
    char where[96]{};
    volume->source().describe(where, sizeof where);
    LogLine().text("archive: ").text(device).text(": mounted ").text(name).text(" from ")
        .text(where).text(", ").dec(built.files).text(" files").send();
    if (built.damaged) {
        LogLine().text("archive: ").text(device).text(": damaged after ")
            .dec(built.damaged_after).text(" entries").send();
    }
    return result;
}

bool Dos::archive_take_event(VolumeId vol, ArchiveEvent& kind, char* path, u32 cap,
                             char* method, u32 method_cap) {
    const ArchiveSlot* slot = archive_slot(vol);
    if (m_ == nullptr || slot == nullptr || slot->volume == nullptr ||
        !slot->volume->has_event()) {
        return false;
    }
    LockSet locks(*exec_);
    if (!take_locks(*exec_, locks, LockWait::WhenFree,
                    [this](LockSet& set) { DosOps::list_change_locks(*this, true, set); })) {
        return false;
    }
    return slot->volume->take_event(kind, path, cap, method, method_cap);
}

bool Dos::unmount_archive(VolumeId vol) {
    if (m_ == nullptr || archive_slot(vol) == nullptr || archive_busy(vol).any()) {
        return false;
    }
    LockSet locks(*exec_);
    if (!take_locks(*exec_, locks,
                    exec_->may_wait() ? LockWait::Block : LockWait::WhenFree,
                    [this](LockSet& set) { DosOps::list_change_locks(*this, true, set); })) {
        return false;
    }
    // Waiting for the locks may have let something take hold of it.
    if (archive_busy(vol).any()) {
        return false;
    }
    ArchiveSlot& slot = archives_[vol - kVolFirstArchive];
    char device[8];
    copy_cstr(device, slot.device, sizeof device);
    const u32 guest = slot.guest;
    const u32 guest_bytes = slot.guest_bytes;
    ArchiveVolume* volume = slot.volume;
    slot = ArchiveSlot{};
    Bus b(*m_);
    DosOps::relink_dos_list(*this, b);
    exec_->free_mem(guest, guest_bytes);
    delete volume;
    LogLine().text("archive: ").text(device).text(": unmounted").send();
    return true;
}

}
