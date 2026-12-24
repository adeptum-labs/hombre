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

#include "archive_mounts.hpp"

#include "boot_disk.hpp"
#include "devlink.hpp"
#include "../common/amiga_fs.hpp"
#include "../common/amiga_fs_write.hpp"
#include "../common/archive/archive_source.hpp"
#include "../common/fat32_reader.hpp"
#include "../common/fat_volumes.hpp"
#include "../common/format.hpp"
#include "../common/high_pool.hpp"
#include "../common/high_store.hpp"
#include "../common/libs/dos/dos.hpp"
#include "../common/log.hpp"
#include "../common/monitor/disk_browser.hpp"
#include "../common/monitor/monitor_request.hpp"
#include "../common/monitor/monitor_snapshot.hpp"
#include "../common/nothrow_array.hpp"
#include "../common/rtc_decode.hpp"
#include "kheap.hpp"
#include "usb_volumes.hpp"
#include <new>

namespace hombre {

namespace {

constexpr u64 kPageBytes = 4096;
constexpr u64 kBlockPages = HighStore::kBlockBytes / kPageBytes;

// What the blocks come from. With a pool they are its blocks; without one,
// runs of kernel pages above the floor the kernel needs for itself.
constinit HighPool* block_pool = nullptr;
constinit PhysAllocator* block_pages = nullptr;

u64 block_take(void*) {
    if (block_pool != nullptr) {
        return block_pool->take(false);
    }
    return block_pages != nullptr ? block_pages->alloc_pages_above_floor(kBlockPages, kKernelFloorPages)
                                  : 0;
}

void block_give(void*, u64 phys) {
    if (block_pool != nullptr) {
        block_pool->give(phys);
    } else if (block_pages != nullptr) {
        block_pages->free_pages(phys, kBlockPages);
    }
}

u8* block_at(void*, u64 phys) {
    return block_pages != nullptr ? block_pages->to_ptr(phys) : nullptr;
}

u64 block_free_bytes(void*) {
    if (block_pool != nullptr) {
        return u64{block_pool->free_blocks()} * HighPool::kBlockBytes;
    }
    if (block_pages == nullptr) {
        return 0;
    }
    const u64 free = block_pages->free_page_count();
    return free > kKernelFloorPages ? (free - kKernelFloorPages) * kPageBytes : 0;
}

// A FAT date and time as a DOS date stamp; false for a file with none.
bool fat_stamp(u16 date, u16 time, DosStamp& out) {
    const u32 month = (date >> 5) & 15;
    const u32 day = date & 31;
    if (date == 0 || month < 1 || month > 12 || day < 1) {
        return false;
    }
    const u32 hour = time >> 11;
    const u32 minute = (time >> 5) & 63;
    const u32 second = (time & 31) * 2;
    if (hour > 23 || minute > 59 || second > 59) {
        return false;
    }
    out = dos_stamp_from_civil(CivilTime{1980u + (date >> 9), month, day, hour, minute, second});
    return true;
}

// An archive file on a FAT volume: reads go through a reader of its own.
// Where the volume lies decides when it is gone.
class FatSource : public ArchiveSource {
public:
    u64 size() const override { return file_.size; }

    Status read(u64 pos, u8* dst, u32 n) override {
        if (pos + n > file_.size) {
            return Status::Error;
        }
        u32 got = 0;
        if (reader_.read_at(file_, static_cast<u32>(pos), dst, n, got) != Fat32Error::Ok ||
            got != n) {
            return present() ? Status::Error : Status::Gone;
        }
        return Status::Ok;
    }

    void describe(char* out, u32 cap) const override {
        u32 n = 0;
        for (; text_[n] != '\0' && n + 1 < cap; ++n) {
            out[n] = text_[n];
        }
        if (cap != 0) {
            out[n] = '\0';
        }
    }

    bool date(DosStamp& out) const override {
        return fat_stamp(file_.write_date, file_.write_time, out);
    }

protected:
    // What the source says of itself, "BOOT:" and the path after it.
    void set_text(const char* label, const char* path) {
        usize n = 0;
        for (const char* p = label; *p != '\0' && n + 1 < sizeof text_; ++p) {
            text_[n++] = *p;
        }
        for (const char* p = path; *p != '\0' && n + 1 < sizeof text_; ++p) {
            text_[n++] = *p;
        }
        text_[n] = '\0';
    }

    Fat32Reader reader_;
    Fat32File file_{};

private:
    char text_[160]{};
};

// A file of the boot volume.
class FatFileSource final : public FatSource {
public:
    FatFileSource(const BootVolume& volume, const char* path) : volume_(volume) {
        set_text("BOOT:", path);
    }

    // Mounts the volume and finds the file; false when either fails.
    bool open(const char* path) {
        return fat_volume_mount(reader_, volume_.window, volume_.volume) == Fat32Error::Ok &&
               reader_.find_path(path, file_) == Fat32Error::Ok && (file_.attributes & 0x10) == 0;
    }

    // The same for a file the browser resolved already.
    bool open_file(const Fat32File& file) {
        file_ = file;
        return fat_volume_mount(reader_, volume_.window, volume_.volume) == Fat32Error::Ok &&
               (file_.attributes & 0x10) == 0;
    }

    // The boot volume stays as long as the system runs.
    bool present() const override { return true; }

private:
    BootVolume volume_;
};

// A file of a USB stick's volume. A pulled stick stays gone, whichever
// stick takes its place.
class UsbFileSource final : public FatSource {
public:
    explicit UsbFileSource(const char* path) { set_text("", path); }

    // Mounts the volume and finds the file the browser named; the text says
    // what went wrong, null for nothing.
    const char* open(const char* device, const char* dir, const char* name) {
        if (usb_volume_mount(device, reader_, mount_) != Fat32Error::Ok) {
            return "mount: the volume cannot be read";
        }
        if (!disk_browser_find_fat_file(reader_, dir, name, file_, MonitorFilter::Archives) ||
            (file_.attributes & 0x10) != 0) {
            return "mount: no such file";
        }
        return nullptr;
    }

    bool present() const override { return mount_.valid(); }

private:
    UsbVolumeMount mount_{};
};

// A file of a hard disk partition. Programs write to the partition, so each
// read looks at the file's stamp first: a file that was replaced is gone.
// The path text is the one the mount was given: the stamp holds only the
// header block, so a file renamed afterwards still shows its old path.
class PartitionFileSource final : public ArchiveSource {
public:
    PartitionFileSource(const AdfVolume* volume, u32 index, const DirEntry& entry,
                        const AdfFileStamp& stamp, const char* text)
        : volume_(volume), index_(index), entry_(entry), stamp_(stamp) {
        copy(text, text_, sizeof text_);
    }

    u64 size() const override { return entry_.size; }

    Status read(u64 pos, u8* dst, u32 n) override {
        if (changed_) {
            return Status::Gone;
        }
        AdfFileStamp now{};
        if (adf_file_stamp_at(*volume_, entry_.header_block, now) != FsError::Ok || !(now == stamp_)) {
            changed_ = true;
            LogLine().text("archive: ").text(text_).text(": archive file changed").send();
            return Status::Gone;
        }
        if (pos + n > entry_.size) {
            return Status::Error;
        }
        u32 got = 0;
        if (adf_read(*volume_, entry_, static_cast<u32>(pos), dst, n, got) != FsError::Ok ||
            got != n) {
            return Status::Error;
        }
        return Status::Ok;
    }

    bool present() const override { return !changed_; }

    void describe(char* out, u32 cap) const override { copy(text_, out, cap); }

    bool date(DosStamp& out) const override {
        out = DosStamp{stamp_.date.days, stamp_.date.minutes, stamp_.date.ticks};
        return true;
    }

    bool dos_file(u32& volume, u32& header_block) const override {
        volume = boot_disk_partition_volume_id(index_);
        header_block = entry_.header_block;
        return true;
    }

private:
    static void copy(const char* from, char* to, u32 cap) {
        u32 n = 0;
        for (; from[n] != '\0' && n + 1 < cap; ++n) {
            to[n] = from[n];
        }
        if (cap != 0) {
            to[n] = '\0';
        }
    }

    const AdfVolume* volume_;
    u32 index_;
    DirEntry entry_;
    AdfFileStamp stamp_;
    bool changed_ = false;
    char text_[160]{};
};

// An archive the dev link brought, held in blocks of the archive block
// source, reached through the direct map. The blocks go back at the end.
class BlockListSource final : public ArchiveSource {
public:
    // Takes the arrays, which came from new[], and the blocks in them.
    BlockListSource(u64* phys, u8** ptr, u32 count, u64 bytes)
        : phys_(phys), ptr_(ptr), count_(count), bytes_(bytes) {}

    ~BlockListSource() override {
        for (u32 i = 0; i < count_; ++i) {
            block_give(nullptr, phys_[i]);
        }
        delete[] phys_;
        delete[] ptr_;
    }

    u64 size() const override { return bytes_; }

    Status read(u64 pos, u8* dst, u32 n) override {
        if (pos > bytes_ || n > bytes_ - pos) {
            return Status::Error;
        }
        while (n != 0) {
            const u64 block = pos / HighStore::kBlockBytes;
            const u64 offset = pos % HighStore::kBlockBytes;
            u64 step = HighStore::kBlockBytes - offset;
            if (step > n) {
                step = n;
            }
            __builtin_memcpy(dst, ptr_[block] + offset, static_cast<usize>(step));
            dst += step;
            pos += step;
            n -= static_cast<u32>(step);
        }
        return Status::Ok;
    }

    bool present() const override { return true; }

    void describe(char* out, u32 cap) const override {
        const char text[] = "dev link";
        u32 n = 0;
        for (; text[n] != '\0' && n + 1 < cap; ++n) {
            out[n] = text[n];
        }
        if (cap != 0) {
            out[n] = '\0';
        }
    }

    // The volume takes the DOS clock's time at the mount.
    bool date(DosStamp&) const override { return false; }

private:
    u64* phys_;
    u8** ptr_;
    u32 count_;
    u64 bytes_;
};

// The blocks a dev link transfer is filling, from the reserve job until the
// mount takes them; the next reserve gives back ones left by a transfer that
// did not finish.
struct Reservation {
    u64* phys = nullptr;
    u8** ptr = nullptr;
    u32 count = 0;
    u64 bytes = 0;
};

constinit Reservation reserved{};

void release_reservation() {
    for (u32 i = 0; i < reserved.count && reserved.phys != nullptr; ++i) {
        block_give(nullptr, reserved.phys[i]);
    }
    delete[] reserved.phys;
    delete[] reserved.ptr;
    reserved = Reservation{};
}

// Takes ceil(bytes / block) blocks, trimming the archive cache once when the
// source runs short.
bool reserve_blocks(Dos& dos, u64 bytes) {
    const u64 count = (bytes + HighStore::kBlockBytes - 1) / HighStore::kBlockBytes;
    if (count == 0 || count > 0xFFFFFFFFull) {
        return false;
    }
    reserved.phys = ::new (std::nothrow) u64[static_cast<usize>(count)];
    reserved.ptr = ::new (std::nothrow) u8*[static_cast<usize>(count)];
    if (reserved.phys == nullptr || reserved.ptr == nullptr) {
        release_reservation();
        return false;
    }
    bool trimmed = false;
    while (reserved.count < count) {
        const u64 phys = block_take(nullptr);
        if (phys == 0) {
            if (trimmed) {
                break;
            }
            trimmed = true;
            dos.trim_archive_cache((count - reserved.count) * HighStore::kBlockBytes);
            continue;
        }
        reserved.phys[reserved.count] = phys;
        reserved.ptr[reserved.count] = block_at(nullptr, phys);
        ++reserved.count;
    }
    reserved.bytes = bytes;
    if (reserved.count != count) {
        release_reservation();
        return false;
    }
    return true;
}

// One entry of a FAT directory, named in ASCII.
struct Listed {
    char name[64];
    bool directory;
    bool ascii;
};

struct Listing {
    NothrowArray<Listed> entries;
    bool failed = false;
};

void collect(void* ctx, const char16_t* name, const Fat32File& file) {
    Listing& listing = *static_cast<Listing*>(ctx);
    Listed entry{};
    entry.directory = (file.attributes & 0x10) != 0;
    entry.ascii = true;
    usize n = 0;
    for (; name[n] != u'\0'; ++n) {
        if (name[n] > 0x7E || name[n] < 0x20 || n + 1 >= sizeof entry.name) {
            entry.ascii = false;
            break;
        }
        entry.name[n] = static_cast<char>(name[n]);
    }
    entry.name[entry.ascii ? n : 0] = '\0';
    if (!listing.entries.push_back(entry)) {
        listing.failed = true;
    }
}

bool list(Fat32Reader& reader, const char* path, Listing& out) {
    Fat32File dir;
    if (reader.find_path(path, dir) != Fat32Error::Ok || (dir.attributes & 0x10) == 0) {
        return false;
    }
    return reader.list_dir(dir, &collect, &out) == Fat32Error::Ok && !out.failed;
}

// "LH3" or "LZ12": the kind letter and the number; false for anything else.
bool device_name(const char* name, char& kind, u32& unit) {
    if ((name[0] != 'L' && name[0] != 'l') ||
        (name[1] != 'H' && name[1] != 'h' && name[1] != 'Z' && name[1] != 'z') ||
        name[2] == '\0') {
        return false;
    }
    u32 value = 0;
    for (const char* p = name + 2; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9' || value > 100000) {
            return false;
        }
        value = value * 10 + static_cast<u32>(*p - '0');
    }
    kind = (name[1] == 'H' || name[1] == 'h') ? 'H' : 'Z';
    unit = value;
    return true;
}

void skipped(const char* what, const char* why) {
    LogLine().text("archive: ARCHIVES/").text(what).text(" skipped, ").text(why).send();
}

// Mounts the one file of ARCHIVES/<directory>.
void mount_directory(Dos& dos, const BootVolume& volume, Fat32Reader& reader,
                     const char* directory, char kind, u32 unit) {
    char path[128];
    usize n = 0;
    for (const char* p = "ARCHIVES/"; *p != '\0'; ++p) {
        path[n++] = *p;
    }
    for (const char* p = directory; *p != '\0' && n + 1 < sizeof path; ++p) {
        path[n++] = *p;
    }
    path[n] = '\0';
    Listing files;
    if (!list(reader, path, files)) {
        skipped(directory, "cannot be read");
        return;
    }
    if (files.entries.size() != 1) {
        skipped(directory, files.entries.size() == 0 ? "it holds no file"
                                                     : "it holds more than one file");
        return;
    }
    const Listed& file = files.entries[0];
    if (file.directory || !file.ascii) {
        skipped(directory, "its file has no usable name");
        return;
    }
    char full[192];
    usize m = 0;
    for (const char* p = path; *p != '\0'; ++p) {
        full[m++] = *p;
    }
    full[m++] = '/';
    for (const char* p = file.name; *p != '\0' && m + 1 < sizeof full; ++p) {
        full[m++] = *p;
    }
    full[m] = '\0';
    FatFileSource* source = ::new (std::nothrow) FatFileSource(volume, full);
    if (source == nullptr) {
        LogLine().text("archive: no memory for ").text(full).send();
        return;
    }
    if (!source->open(full)) {
        delete source;
        skipped(directory, "its file cannot be opened");
        return;
    }
    const Dos::MountResult result =
        dos.mount_archive(source, file.name, static_cast<i32>(unit), kind);
    if (result.error != ArchiveError::None) {
        LogLine().text("archive: ").text(full).text(" not mounted, ")
            .text(result.error == ArchiveError::NotArchive ? "not an archive"
                  : result.error == ArchiveError::NoMemory ? "no memory"
                  : result.error == ArchiveError::Source   ? "read error"
                                                           : "damaged")
            .send();
    }
}

// A line of text built piece by piece, for the status line and the log.
struct Line {
    char text[80]{};
    u32 length = 0;

    Line& add(const char* part) {
        for (; *part != '\0' && length + 1 < sizeof text; ++part) {
            text[length++] = *part;
        }
        text[length] = '\0';
        return *this;
    }

    Line& add(u32 value) {
        char digits[12];
        format_u64(digits, sizeof digits, value, 10);
        return add(digits);
    }
};

// The unmounts that wait for the files and locks of their archive to go.
// Each is told by device and by the mount's serial, so a device that was
// mounted again meanwhile is not taken away.
struct Waiting {
    char device[8];
    u32 serial;
    u32 files;  // what was open when the wait was last said
    u32 locks;
    bool link;  // the dev link's unmount job waits for the answer
};

NothrowArray<Waiting> waiting;

bool is_waiting(const char* device) {
    for (u32 i = 0; i < waiting.size(); ++i) {
        if (__builtin_strcmp(waiting[i].device, device) == 0) {
            return true;
        }
    }
    return false;
}

void status(const char* text) {
    boot_disk_publish_status(text, false);
}

// "mount: LH0: Volume, 12 files", or what the mount said instead.
void say_mounted(const Dos::MountResult& result) {
    char text[80];
    u32 n = 0;
    const auto add = [&](const char* part) {
        for (; *part != '\0' && n + 1 < sizeof text; ++part) {
            text[n++] = *part;
        }
        text[n] = '\0';
    };
    switch (result.error) {
    case ArchiveError::None:
        add("mount: ");
        add(result.device);
        if (result.damaged_after != 0) {
            add(": damaged after ");
            char digits[12];
            format_u64(digits, sizeof digits, result.damaged_after, 10);
            add(digits);
            add(" entries");
        } else {
            add(": ");
            add(result.volume);
            add(", ");
            char digits[12];
            format_u64(digits, sizeof digits, result.files, 10);
            add(digits);
            add(result.files == 1 ? " file" : " files");
        }
        break;
    case ArchiveError::NotArchive:
        add("mount: not an LHA or LZX archive");
        break;
    case ArchiveError::NoMemory:
        add("mount: no memory");
        break;
    case ArchiveError::Source:
        add("mount: read error");
        break;
    case ArchiveError::Damaged:
        add("mount: archive damaged");
        break;
    }
    status(text);
}

// The source of the archive file a browser path names, or the status that
// says why there is none.
ArchiveSource* open_source(const MonitorRequest& request, char (&name)[kDiskPathBytes],
                           const char*& why) {
    char partition[kDiskPartitionBytes];
    char rest[kDiskPathBytes];
    char dir[kDiskPathBytes];
    if (!disk_browser_split(request.path, partition, rest) ||
        !disk_browser_split_leaf(rest, dir, name) || disk_browser_refuses(name)) {
        why = "mount: no such file";
        return nullptr;
    }
    using disk_browser_detail::same_name;
    if (same_name(partition, "BOOT")) {
        BootVolume volume;
        if (!boot_disk_boot_volume(volume)) {
            why = "mount: no boot volume";
            return nullptr;
        }
        Fat32Reader* reader = ::new (std::nothrow) Fat32Reader();
        FatFileSource* source = ::new (std::nothrow) FatFileSource(volume, rest);
        if (reader == nullptr || source == nullptr) {
            delete reader;
            delete source;
            why = "mount: no memory";
            return nullptr;
        }
        Fat32File file{};
        const bool found = fat_volume_mount(*reader, volume.window, volume.volume) ==
                               Fat32Error::Ok &&
                           disk_browser_find_fat_file(*reader, dir, name, file,
                                                      MonitorFilter::Archives) &&
                           source->open_file(file);
        delete reader;
        if (!found) {
            delete source;
            why = "mount: no such file";
            return nullptr;
        }
        return source;
    }
    u32 index = 0;
    if (const AdfVolume* volume = boot_disk_partition(partition, &index)) {
        DirEntry entry{};
        AdfFileStamp stamp{};
        FsError error = adf_find(*volume, rest, entry);
        if (error == FsError::Ok && !entry.is_dir) {
            error = adf_file_stamp(*volume, rest, stamp);
        }
        if (error != FsError::Ok || entry.is_dir) {
            why = "mount: no such file";
            return nullptr;
        }
        PartitionFileSource* source = ::new (std::nothrow)
            PartitionFileSource(volume, index, entry, stamp, request.path);
        if (source == nullptr) {
            why = "mount: no memory";
        }
        return source;
    }
    if (usb_volume_exists(partition)) {
        UsbFileSource* source = ::new (std::nothrow) UsbFileSource(request.path);
        if (source == nullptr) {
            why = "mount: no memory";
            return nullptr;
        }
        why = source->open(partition, dir, name);
        if (why != nullptr) {
            delete source;
            return nullptr;
        }
        return source;
    }
    why = "mount: no such partition";
    return nullptr;
}

void mount_request(Dos& dos, const MonitorRequest& request) {
    char name[kDiskPathBytes];
    const char* why = nullptr;
    ArchiveSource* source = open_source(request, name, why);
    if (source == nullptr) {
        status(why != nullptr ? why : "mount: no such file");
        return;
    }
    say_mounted(dos.mount_archive(source, name, -1));
}

u32 locks_of(const Dos::ArchiveBusy& busy) {
    return busy.locks + busy.assign_locks + busy.anchors + busy.notifies;
}

// "eject LH0: waiting, 1 file and 2 locks open", to the status line and the
// log.
void say_waiting(const char* device, const Dos::ArchiveBusy& busy) {
    Line line;
    line.add("eject ").add(device).add(": waiting, ").add(busy.files);
    line.add(busy.files == 1 ? " file and " : " files and ").add(locks_of(busy));
    line.add(locks_of(busy) == 1 ? " lock open" : " locks open");
    status(line.text);
    LogLine().text("archive: ").text(line.text).send();
}

void say_ejected(const char* device, const char* what) {
    Line line;
    line.add("eject ").add(device).add(": ").add(what);
    status(line.text);
}

// The device name of a request's path: "LH0", without a colon.
bool device_of(const char* path, char (&device)[8]) {
    u32 n = 0;
    for (; path[n] != '\0' && path[n] != ':' && n + 1 < sizeof device; ++n) {
        device[n] = path[n];
    }
    device[n] = '\0';
    return n != 0 && (path[n] == '\0' || (path[n] == ':' && path[n + 1] == '\0'));
}

void unmount_request(Dos& dos, const MonitorRequest& request) {
    char device[8];
    const VolumeId vol = device_of(request.path, device) ? dos.archive_by_device(device) : kNoVolume;
    const Dos::ArchiveSlot* slot = dos.archive_slot(vol);
    if (slot == nullptr) {
        Line line;
        line.add("eject ").add(request.path).add(": no such archive");
        status(line.text);
        return;
    }
    // The device as the slot spells it, which the rows and waits use.
    char name[8];
    for (u32 i = 0; i < sizeof name; ++i) {
        name[i] = slot->device[i];
    }
    if (is_waiting(name)) {
        say_waiting(name, dos.archive_busy(vol));
        return;
    }
    const Dos::ArchiveBusy busy = dos.archive_busy(vol);
    if (!busy.any() && dos.disk_change_possible() && dos.unmount_archive(vol)) {
        say_ejected(name, "unmounted");
        return;
    }
    Waiting wait{};
    for (u32 i = 0; i < sizeof wait.device; ++i) {
        wait.device[i] = name[i];
    }
    wait.serial = slot->serial;
    wait.files = busy.files;
    wait.locks = locks_of(busy);
    if (!waiting.push_back(wait)) {
        status("eject: no memory");
        return;
    }
    say_waiting(name, busy);
}

void cancel_request(Dos& dos, const MonitorRequest& request) {
    char device[8];
    const VolumeId vol = device_of(request.path, device) ? dos.archive_by_device(device) : kNoVolume;
    const Dos::ArchiveSlot* slot = dos.archive_slot(vol);
    const char* name = slot != nullptr ? slot->device : request.path;
    for (u32 i = 0; i < waiting.size(); ++i) {
        if (__builtin_strcmp(waiting[i].device, name) == 0) {
            const bool link = waiting[i].link;
            waiting.erase(i);
            if (link) {
                devlink_disk_holds(nullptr);
                devlink_disk_job_done(false, "cancelled");
            }
            say_ejected(name, "cancelled");
            LogLine().text("archive: eject ").text(name).text(": cancelled").send();
            return;
        }
    }
    say_ejected(name, "not waiting");
}

// Looks at the waiting unmounts: one that is free goes through when DOS lets
// its list change; one whose counts changed says so again; one whose archive
// is gone is dropped.
void poll_waiting(Dos& dos, bool changes_ok) {
    for (u32 i = 0; i < waiting.size();) {
        Waiting& wait = waiting[i];
        const VolumeId vol = dos.archive_by_device(wait.device);
        const Dos::ArchiveSlot* slot = dos.archive_slot(vol);
        if (slot == nullptr || slot->serial != wait.serial) {
            if (wait.link) {
                devlink_disk_holds(nullptr);
                devlink_disk_job_done(false, "no such archive");
            }
            waiting.erase(i);
            continue;
        }
        const Dos::ArchiveBusy busy = dos.archive_busy(vol);
        if (!busy.any() && changes_ok) {
            char device[8];
            for (u32 n = 0; n < sizeof device; ++n) {
                device[n] = wait.device[n];
            }
            if (dos.unmount_archive(vol)) {
                if (wait.link) {
                    devlink_disk_holds(nullptr);
                    devlink_disk_job_done(true, "");
                }
                waiting.erase(i);
                say_ejected(device, "unmounted");
                continue;
            }
        } else if (busy.files != wait.files || locks_of(busy) != wait.locks) {
            wait.files = busy.files;
            wait.locks = locks_of(busy);
            say_waiting(wait.device, busy);
        }
        ++i;
    }
}

// The mounts whose lost source was already said.
constinit u32* said_gone = nullptr;
constinit u32 said_gone_count = 0;

// The serial of the mount whose lost source was said for the slot.
u32* said_slot(u32 at) {
    if (at >= said_gone_count) {
        const u32 count = at + 8;
        u32* grown = ::new (std::nothrow) u32[count];
        if (grown == nullptr) {
            return nullptr;
        }
        for (u32 i = 0; i < count; ++i) {
            grown[i] = i < said_gone_count ? said_gone[i] : 0;
        }
        delete[] said_gone;
        said_gone = grown;
        said_gone_count = count;
    }
    return &said_gone[at];
}

// The rows the monitor lists, one per mounted archive. The poll keeps them
// and the monitor's timer interrupt copies a window of them, so they follow
// the odd-while-writing protocol of the boot disk's published listing: a
// copy made while rows_seq changed is thrown away. A buffer that has to
// grow is replaced, and the one before it stays until the next growth, so a
// reader late by one swap still reads memory that is there.
constinit MonitorArchive* rows = nullptr;
constinit MonitorArchive* retired_rows = nullptr;
constinit u32 rows_count = 0;
constinit u32 rows_capacity = 0;
constinit u32 rows_seq = 0;

void rows_barrier() {
    __asm__ __volatile__("" ::: "memory");
}

void put_text(char* out, u32 cap, const char* text) {
    u32 n = 0;
    for (; text[n] != '\0' && n + 1 < cap; ++n) {
        out[n] = text[n];
    }
    out[n] = '\0';
}

// What the monitor shows of one archive volume.
void make_row(const Dos& dos, VolumeId vol, MonitorArchive& row) {
    row = MonitorArchive{};
    const Dos::ArchiveSlot* slot = dos.archive_slot(vol);
    if (slot == nullptr || slot->volume == nullptr) {
        return;
    }
    put_text(row.device, sizeof row.device, slot->device);
    put_text(row.volume, sizeof row.volume, dos.volume_name(vol));
    slot->volume->source().describe(row.source, sizeof row.source);
    row.files = slot->files;
    row.state = is_waiting(slot->device)                ? MonitorArchiveState::Waiting
                : !slot->volume->source().present()     ? MonitorArchiveState::SourceGone
                : slot->damaged                         ? MonitorArchiveState::Damaged
                                                        : MonitorArchiveState::Ok;
}

bool same_row(const MonitorArchive& a, const MonitorArchive& b) {
    return a.files == b.files && a.state == b.state && __builtin_strcmp(a.device, b.device) == 0 &&
           __builtin_strcmp(a.volume, b.volume) == 0 && __builtin_strcmp(a.source, b.source) == 0;
}

// Brings the published rows up to date with the mounted archives. A change
// is written between two bumps of rows_seq; nothing is written when none
// differs.
void publish_rows(const Dos* dos) {
    u32 count = 0;
    if (dos != nullptr) {
        for (VolumeId vol = dos->next_archive_volume(kNoVolume); vol != kNoVolume;
             vol = dos->next_archive_volume(vol)) {
            ++count;
        }
    }
    if (count > rows_capacity) {
        const u32 capacity = count + 8;
        MonitorArchive* grown = ::new (std::nothrow) MonitorArchive[capacity];
        if (grown == nullptr) {
            return;
        }
        u32 at = 0;
        for (VolumeId vol = dos->next_archive_volume(kNoVolume); vol != kNoVolume && at < count;
             vol = dos->next_archive_volume(vol)) {
            make_row(*dos, vol, grown[at++]);
        }
        MonitorArchive* old = retired_rows;
        ++rows_seq;
        rows_barrier();
        retired_rows = rows;
        rows = grown;
        rows_capacity = capacity;
        rows_count = count;
        rows_barrier();
        ++rows_seq;
        delete[] old;
        return;
    }
    bool changed = count != rows_count;
    MonitorArchive row;
    u32 at = 0;
    for (VolumeId vol = count != 0 ? dos->next_archive_volume(kNoVolume) : kNoVolume;
         vol != kNoVolume && at < count && !changed; vol = dos->next_archive_volume(vol)) {
        make_row(*dos, vol, row);
        changed = !same_row(row, rows[at++]);
    }
    if (!changed) {
        return;
    }
    ++rows_seq;
    rows_barrier();
    at = 0;
    for (VolumeId vol = count != 0 ? dos->next_archive_volume(kNoVolume) : kNoVolume;
         vol != kNoVolume && at < count; vol = dos->next_archive_volume(vol)) {
        make_row(*dos, vol, rows[at++]);
    }
    rows_count = count;
    rows_barrier();
    ++rows_seq;
}

}  // namespace

void archive_mounts_init(Dos& dos, HighPool* pool, PhysAllocator& pages) {
    block_pool = pool;
    block_pages = &pages;
    dos.set_archive_memory(HighBlockSource{nullptr, &block_take, &block_give, &block_at,
                                           &block_free_bytes});
}

void archive_mounts_boot(Dos& dos) {
    BootVolume volume;
    if (!boot_disk_boot_volume(volume)) {
        LogLine().text("archive: no boot volume, ARCHIVES/ not read").send();
        return;
    }
    Fat32Reader* reader = ::new (std::nothrow) Fat32Reader();
    if (reader == nullptr) {
        LogLine().text("archive: no memory to read ARCHIVES/").send();
        return;
    }
    Listing directories;
    if (fat_volume_mount(*reader, volume.window, volume.volume) == Fat32Error::Ok &&
        list(*reader, "ARCHIVES", directories)) {
        for (u32 i = 0; i < directories.entries.size(); ++i) {
            const Listed& entry = directories.entries[i];
            char kind = 'H';
            u32 unit = 0;
            if (!entry.ascii) {
                skipped("?", "its name is not plain text");
            } else if (!entry.directory || !device_name(entry.name, kind, unit)) {
                skipped(entry.name, "not a directory named LH<n> or LZ<n>");
            } else {
                mount_directory(dos, volume, *reader, entry.name, kind, unit);
            }
        }
    }
    delete reader;
}

void archive_mounts_request(Dos& dos, const MonitorRequest& request) {
    switch (request.op) {
    case MonitorOp::MountArchive:
        mount_request(dos, request);
        break;
    case MonitorOp::UnmountArchive:
        unmount_request(dos, request);
        break;
    case MonitorOp::CancelUnmount:
        cancel_request(dos, request);
        break;
    default:
        break;
    }
}

namespace {

// The text a DOS mount that failed tells the PC.
const char* refusal_text(ArchiveError error) {
    switch (error) {
    case ArchiveError::NotArchive:
        return "mount: not an LHA or LZX archive";
    case ArchiveError::NoMemory:
        return "mount: no memory";
    case ArchiveError::Source:
        return "mount: read error";
    case ArchiveError::Damaged:
        return "mount: archive damaged";
    case ArchiveError::None:
        break;
    }
    return "mount: failed";
}

// The link's unmount: a free volume goes at once; a held one joins the
// waits with the disk mailbox held, as the Disks tab's unmount does.
void link_unmount(Dos& dos, const char* device_text) {
    char device[8];
    const VolumeId vol = device_of(device_text, device) ? dos.archive_by_device(device) : kNoVolume;
    const Dos::ArchiveSlot* slot = dos.archive_slot(vol);
    if (slot == nullptr) {
        devlink_disk_job_done(false, "no such archive");
        return;
    }
    char name[8];
    for (u32 i = 0; i < sizeof name; ++i) {
        name[i] = slot->device[i];
    }
    const Dos::ArchiveBusy busy = dos.archive_busy(vol);
    if (!is_waiting(name) && !busy.any() && dos.disk_change_possible() &&
        dos.unmount_archive(vol)) {
        say_ejected(name, "unmounted");
        devlink_disk_job_done(true, "");
        return;
    }
    Line held;
    held.add("busy: eject ").add(name).add(" waiting");
    if (is_waiting(name)) {
        for (u32 i = 0; i < waiting.size(); ++i) {
            if (__builtin_strcmp(waiting[i].device, name) == 0) {
                waiting[i].link = true;
            }
        }
    } else {
        Waiting wait{};
        for (u32 i = 0; i < sizeof wait.device; ++i) {
            wait.device[i] = name[i];
        }
        wait.serial = slot->serial;
        wait.files = busy.files;
        wait.locks = locks_of(busy);
        wait.link = true;
        if (!waiting.push_back(wait)) {
            devlink_disk_job_done(false, "no memory");
            return;
        }
    }
    devlink_disk_holds(held.text);
    say_waiting(name, busy);
}

}  // namespace

void archive_mounts_link_job(Dos& dos, const DevLinkDiskJob& job) {
    switch (job.kind) {
    case DevLinkDiskJob::ReserveArchive:
        release_reservation();
        if (!reserve_blocks(dos, job.bytes)) {
            status("mount: no memory");
            devlink_disk_job_done(false, "no memory");
            return;
        }
        devlink_archive_blocks(reserved.ptr, reserved.count, HighStore::kBlockBytes);
        devlink_disk_job_done(true, "");
        break;
    case DevLinkDiskJob::MountArchive: {
        devlink_archive_blocks(nullptr, 0, 0);
        if (reserved.phys == nullptr || reserved.bytes != job.bytes) {
            release_reservation();
            devlink_disk_job_done(false, "mount: no memory");
            break;
        }
        BlockListSource* source = ::new (std::nothrow)
            BlockListSource(reserved.phys, reserved.ptr, reserved.count, reserved.bytes);
        if (source == nullptr) {
            release_reservation();
            status("mount: no memory");
            devlink_disk_job_done(false, "mount: no memory");
            break;
        }
        // The source owns the blocks from here, also when the mount fails.
        reserved = Reservation{};
        const Dos::MountResult result = dos.mount_archive(source, job.name, -1);
        say_mounted(result);
        if (result.error != ArchiveError::None) {
            devlink_disk_job_done(false, refusal_text(result.error));
        } else {
            devlink_disk_mounted(result.device, result.volume, result.files,
                                 result.damaged_after);
        }
        break;
    }
    case DevLinkDiskJob::UnmountArchive:
        link_unmount(dos, job.name);
        break;
    case DevLinkDiskJob::Insert:
    case DevLinkDiskJob::Eject:
        break;
    }
}

void archive_mounts_snapshot(MonitorSnapshot& out, u32 first_row) {
    for (u32 attempt = 0; attempt < 8; ++attempt) {
        const u32 seq = rows_seq;
        rows_barrier();
        if ((seq & 1) != 0) {
            continue;
        }
        const u32 total = rows_count;
        const MonitorArchive* const source = rows;
        const u32 first = first_row < total ? first_row : (total > 0 ? total - 1 : 0);
        u32 count = total > first ? total - first : 0;
        if (count > MonitorSnapshot::kArchiveRows) {
            count = MonitorSnapshot::kArchiveRows;
        }
        if (total > rows_capacity || source == nullptr) {
            count = 0;
        }
        for (u32 i = 0; i < count; ++i) {
            out.archives[i] = source[first + i];
        }
        rows_barrier();
        if (rows_seq == seq) {
            out.archive_total = total;
            out.archive_first = first;
            out.archive_count = count;
            return;
        }
    }
    // Rows kept being rewritten: what the snapshot held stays.
}

// What a read found wrong with an archive entry, to the log and the status
// line: once per entry and kind, as the reader queues them.
void say_event(const char* device, ArchiveEvent kind, const char* path, const char* method) {
    Line line;
    LogLine log;
    log.text("archive: ").text(device).text(": ");
    switch (kind) {
    case ArchiveEvent::CrcError:
        log.text(path).text(": CRC error");
        line.add(device).add(": CRC error in ").add(path);
        break;
    case ArchiveEvent::DamagedData:
        log.text(path).text(": damaged data");
        line.add(device).add(": damaged data in ").add(path);
        break;
    case ArchiveEvent::Unsupported:
        if (method[0] != '\0') {
            log.text(path).text(": method ").text(method).text(" not supported");
            line.add(device).add(": ").add(path).add(" uses ").add(method).add(", not supported");
        } else {
            log.text(path).text(": pack mode not supported");
            line.add(device).add(": ").add(path).add(" uses an unsupported pack mode");
        }
        break;
    case ArchiveEvent::NoMemory:
        log.text("no memory");
        line.add(device).add(": no memory");
        break;
    case ArchiveEvent::SourceError:
        log.text("read error");
        line.add(device).add(": read error");
        break;
    case ArchiveEvent::Gone:
        return;
    }
    log.send();
    status(line.text);
}

void archive_mounts_poll(Dos* dos, bool changes_ok) {
    if (dos != nullptr) {
        poll_waiting(*dos, changes_ok);
    }
    publish_rows(dos);
    if (dos == nullptr) {
        return;
    }
    for (VolumeId vol = dos->next_archive_volume(kNoVolume); vol != kNoVolume;
         vol = dos->next_archive_volume(vol)) {
        const Dos::ArchiveSlot* slot = dos->archive_slot(vol);
        if (slot != nullptr && slot->volume != nullptr && changes_ok) {
            char device[8];
            for (u32 i = 0; i < sizeof device; ++i) {
                device[i] = slot->device[i];
            }
            ArchiveEvent kind = ArchiveEvent::Gone;
            char path[128];
            char method[8];
            while (dos->archive_take_event(vol, kind, path, sizeof path, method, sizeof method)) {
                say_event(device, kind, path, method);
            }
        }
        if (slot == nullptr || slot->volume == nullptr || slot->volume->source().present()) {
            continue;
        }
        const u32 at = vol - Dos::kVolFirstArchive;
        u32* said = said_slot(at);
        if (said == nullptr) {
            return;
        }
        if (*said != slot->serial) {
            *said = slot->serial;
            LogLine().text("archive: ").text(slot->device).text(": source gone").send();
        }
    }
}

}
