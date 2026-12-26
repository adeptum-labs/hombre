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

#include "hard_disks.hpp"

#include "../common/block_cache.hpp"
#include "../common/high_pool.hpp"
#include "../common/paging.hpp"
#include "../common/pc_partitions.hpp"
#include "../common/printable.hpp"
#include "../common/serial.hpp"

namespace hombre {

namespace {

constexpr u32 kCacheEntries = 4096;
constexpr u64 kPageBytes = 4096;
// The kernel's window for caches in the high pool, PML4 slot 389, one
// gigabyte for each disk.
constexpr u64 kHighCacheBase = 0xFFFFC28000000000ull;
constexpr u64 kHighCacheStride = 1ull << 30;
constexpr u32 kMostCacheBlocks = 256;  // 512 MiB

constexpr u64 pages_for(u64 bytes) {
    return (bytes + kPageBytes - 1) / kPageBytes;
}

// The caches and the partition contexts outlive the call: the mounted
// volumes keep pointers to them.
constinit BlockCache disk_caches[kMaxHardDisks]{};
constinit bool disk_cache_ready[kMaxHardDisks]{};
constinit u64 high_cache_bytes = 0;

struct PartitionWindow {
    BlockCache* cache;
    u64 base;  // the disk sector of partition block 0
    u32 count;  // blocks in the partition
    bool writable;
};

constinit PartitionWindow partition_sources[kMaxHardVolumes]{};
constinit AdfUsage partition_usage[kMaxHardVolumes]{};

// A scsi.device unit: a stretch of one disk, through the disk's cache.
struct UnitWindow {
    BlockCache* cache;
    u64 base;
    u64 count;
};

constinit UnitWindow unit_windows[DiskUnits::kMax]{};

// What hard_disks_mount was given and found, for hard_disks_with_serial.
constinit const Disk* mounted_disks = nullptr;
constinit u32 mounted_disk_count = 0;

struct AmigaRanges {
    SectorRange range[AmigaPartitions::kMaxContainers + AmigaPartitions::kMax];
    u32 count;
    bool complete;
};

constinit AmigaRanges amiga_ranges[kMaxHardDisks]{};

// The reader that looks for the boot volume, and the stretch of the disk
// that the volume found first is read and written through.
constinit Fat32Reader serial_reader{};
constinit DiskStretch boot_stretch{};

struct CacheMemory {
    BlockCache::Entry* entries;
    u32* buckets;
    u8* data;
    u64 entries_phys = 0;
    u64 buckets_phys = 0;
    u64 data_phys = 0;
};

constinit CacheMemory disk_cache_memory[kMaxHardDisks]{};
// The blocks of the cache being built.
constinit PhysRun cache_runs[kMostCacheBlocks]{};

// Takes the pages for one disk's cache. Returns false when one of them is
// not free; the pages taken before that are kept.
bool alloc_cache_memory(PhysAllocator& pages, CacheMemory& out) {
    const u64 entries = pages.alloc_pages(pages_for(sizeof(BlockCache::Entry) * kCacheEntries));
    const u64 buckets =
        pages.alloc_pages(pages_for(sizeof(u32) * BlockCache::buckets_for(kCacheEntries)));
    const u64 data =
        pages.alloc_pages(pages_for(static_cast<u64>(BlockCache::kSectorBytes) * kCacheEntries));
    if (entries == 0 || buckets == 0 || data == 0) {
        return false;
    }
    out.entries_phys = entries;
    out.buckets_phys = buckets;
    out.data_phys = data;
    out.entries = reinterpret_cast<BlockCache::Entry*>(pages.to_ptr(entries));
    out.buckets = reinterpret_cast<u32*>(pages.to_ptr(buckets));
    out.data = pages.to_ptr(data);
    return true;
}

void free_cache_memory(PhysAllocator& pages, const CacheMemory& memory) {
    pages.free_pages(memory.entries_phys, pages_for(sizeof(BlockCache::Entry) * kCacheEntries));
    pages.free_pages(memory.buckets_phys,
                     pages_for(sizeof(u32) * BlockCache::buckets_for(kCacheEntries)));
    pages.free_pages(memory.data_phys,
                     pages_for(static_cast<u64>(BlockCache::kSectorBytes) * kCacheEntries));
}

u64 alloc_table_page(void* ctx) {
    return static_cast<PhysAllocator*>(ctx)->alloc_pages(1);
}

u64* table_page_ptr(void* ctx, u64 phys) {
    return reinterpret_cast<u64*>(static_cast<PhysAllocator*>(ctx)->to_ptr(phys));
}

bool read_through_cache(void* ctx, u64 sector, u8* out) {
    return static_cast<BlockCache*>(ctx)->read(sector, out);
}

bool write_through_cache(void* ctx, u64 sector, const u8* data) {
    return static_cast<BlockCache*>(ctx)->write(sector, data);
}

bool is_usb(const Disk& disk) {
    const char* kind = disk.kind;
    return kind != nullptr && kind[0] == 'u' && kind[1] == 's' && kind[2] == 'b' &&
           kind[3] == '\0';
}

// Keeps the stretches of disk n that belong to the Amiga: the containers,
// which every scsi.device unit is one of, and the partitions found in them.
// A scan that failed, other than for finding nothing of the Amiga's, or that
// may have had more containers than it keeps, leaves them incomplete.
void keep_amiga_ranges(u32 n, const AmigaPartitions& partitions, RdbError scan) {
    AmigaRanges& kept = amiga_ranges[n];
    kept = AmigaRanges{};
    for (u32 c = 0; c < partitions.container_count; ++c) {
        const AmigaContainer& container = partitions.containers[c];
        kept.range[kept.count++] = SectorRange{container.first, container.sectors};
    }
    for (u32 i = 0; i < partitions.count; ++i) {
        const AmigaPartition& part = partitions.list[i];
        kept.range[kept.count++] = SectorRange{part.disk_first_sector, part.part.block_count};
    }
    kept.complete = (scan == RdbError::Ok || scan == RdbError::NoPartitions) &&
                    partitions.container_count < AmigaPartitions::kMaxContainers;
}

// A partition's blocks are numbered from its own start, so the disk is
// reached at base + block. A block outside the partition is refused, and a
// write only exists when the partition may be written.
bool read_partition(void* ctx, u32 block, u8* out) {
    const PartitionWindow& source = *static_cast<PartitionWindow*>(ctx);
    if (block >= source.count) {
        return false;
    }
    return source.cache->read(source.base + block, out);
}

bool write_partition(void* ctx, u32 block, const u8* data) {
    const PartitionWindow& source = *static_cast<PartitionWindow*>(ctx);
    if (!source.writable || block >= source.count) {
        return false;
    }
    return source.cache->write(source.base + block, data);
}

// Puts the writes of the whole disk on the medium: the partitions of a disk
// share its cache and its device.
bool flush_partition(void* ctx) {
    return static_cast<PartitionWindow*>(ctx)->cache->flush();
}

bool read_unit(void* ctx, u64 sector, u8* out) {
    const UnitWindow& unit = *static_cast<UnitWindow*>(ctx);
    return sector < unit.count && unit.cache->read(unit.base + sector, out);
}

// Only set on units that may be written.
bool write_unit(void* ctx, u64 sector, const u8* data) {
    const UnitWindow& unit = *static_cast<UnitWindow*>(ctx);
    return sector < unit.count && unit.cache->write(unit.base + sector, data);
}

bool flush_unit(void* ctx) {
    return static_cast<UnitWindow*>(ctx)->cache->flush();
}

// "AHCI DISK" and the like, as SCSI INQUIRY names the product.
void unit_product(const char* kind, char* out) {
    u32 n = 0;
    for (; kind[n] != '\0' && n < 11; ++n) {
        const char c = kind[n];
        out[n] = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    }
    const char tail[] = " DISK";
    for (u32 i = 0; i < sizeof tail; ++i) {
        out[n + i] = tail[i];
    }
}

void write_name(const char* name, usize max) {
    char text[40];
    sanitize_text(text, sizeof(text), name, max);
    serial::write(text);
}

void write_prefix(u32 disk) {
    serial::write("hd");
    serial::write_dec(disk);
    serial::write(": ");
}

void write_i32(i32 value) {
    if (value < 0) {
        serial::write_char('-');
        serial::write_dec(static_cast<u64>(-static_cast<i64>(value)));
    } else {
        serial::write_dec(static_cast<u64>(value));
    }
}

const char* table_name(PcTable table) {
    switch (table) {
    case PcTable::None: return "none";
    case PcTable::Mbr: return "MBR";
    case PcTable::Gpt: return "GPT";
    }
    return "none";
}

void log_disk(u32 index, const Disk& disk) {
    write_prefix(index);
    serial::write(disk.kind);
    serial::write_char(' ');
    serial::write_dec(disk.sectors);
    serial::write(" sectors");
    if (disk.read_only) {
        serial::write(" read-only");
    }
    serial::write_char('\n');
}

void log_volume(u32 index, const HardVolume& volume) {
    write_prefix(index);
    write_name(volume.device, sizeof(volume.device));
    serial::write(": ");
    write_name(volume.volume.name, sizeof(volume.volume.name));
    serial::write(volume.volume.ffs ? " (FFS), " : " (OFS), ");
    serial::write_dec(volume.volume.block_count);
    serial::write(" blocks, bootpri ");
    write_i32(volume.boot_pri);
    if (volume.bootable) {
        serial::write(", bootable");
    }
    if (!volume.writable) {
        serial::write(", read-only");
    }
    serial::write_char('\n');
}

char fold_device_char(char c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

// Device names are case-insensitive, as they are in dos.
bool same_device_name(const char* a, const char* b) {
    while (*a != '\0' && fold_device_char(*a) == fold_device_char(*b)) {
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

bool device_taken(const HardVolume* volumes, u32 count, const char* name) {
    for (u32 i = 0; i < count; ++i) {
        if (same_device_name(volumes[i].device, name)) {
            return true;
        }
    }
    return false;
}

void copy_text(char* out, const char* text) {
    u32 i = 0;
    for (; text[i] != '\0'; ++i) {
        out[i] = text[i];
    }
    out[i] = '\0';
}

// The partition's own name, or DH<n> with the lowest n free when an earlier
// volume has it. At most kMaxHardVolumes - 1 names are in use, so one of
// DH0: to DH7: is free.
void assign_device(const HardVolume* volumes, u32 count, const char* name, char* device) {
    static_assert(kMaxHardVolumes <= 10u);
    copy_text(device, name);
    if (!device_taken(volumes, count, device)) {
        return;
    }
    for (u32 n = 0; n <= count; ++n) {
        device[0] = 'D';
        device[1] = 'H';
        device[2] = static_cast<char>('0' + n);
        device[3] = '\0';
        if (!device_taken(volumes, count, device)) {
            return;
        }
    }
}

}

void hard_disks_use_high_memory(PhysAllocator& pages, HighPool& pool) {
    u32 disks = 0;
    for (u32 n = 0; n < kMaxHardDisks; ++n) {
        disks += disk_cache_ready[n] ? 1 : 0;
    }
    const u64 each = disk_cache_share(u64{pool.total_blocks()} * HighPool::kBlockBytes, disks);
    if (each == 0) {
        return;
    }
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    const PageAllocator table_pages{&alloc_table_page, &table_page_ptr, &pages};
    PageTables tables = PageTables::adopt(table_pages, cr3 & paging_detail::table_addr_mask);
    const u32 blocks = static_cast<u32>(each / HighPool::kBlockBytes);
    for (u32 n = 0; n < kMaxHardDisks; ++n) {
        if (!disk_cache_ready[n]) {
            continue;
        }
        u32 got = 0;
        for (; got < blocks && got < kMostCacheBlocks; ++got) {
            const u64 phys = pool.take(false);
            if (phys == 0) {
                break;
            }
            cache_runs[got] = PhysRun{phys, HighPool::kBlockBytes / kPageBytes};
        }
        const u64 bytes = u64{got} * HighPool::kBlockBytes;
        const u64 window = kHighCacheBase + u64{n} * kHighCacheStride;
        const BlockCache::Layout layout = BlockCache::layout_for(bytes);
        if (got == 0 || layout.count == 0 ||
            !map_runs(tables, window, cache_runs, got, bytes, Present | Writable | NoExecute)) {
            for (u32 i = 0; i < got; ++i) {
                pool.give(cache_runs[i].phys);
            }
            write_prefix(n);
            serial::write("cache stays in kernel memory\n");
            continue;
        }
        u8* base = reinterpret_cast<u8*>(window);
        disk_caches[n].init(mounted_disks[n].dev, reinterpret_cast<BlockCache::Entry*>(base),
                            reinterpret_cast<u32*>(base + layout.buckets_at),
                            base + layout.data_at, layout.count);
        high_cache_bytes += bytes;
        free_cache_memory(pages, disk_cache_memory[n]);
        write_prefix(n);
        serial::write("cache ");
        serial::write_dec((u64{layout.count} * BlockCache::kSectorBytes) >> 20);
        serial::write(" MiB in high memory\n");
    }
}

// A partition without a volume, as it waits for the others to be mounted.
struct BlankPartition {
    HardVolume volume;
    PartitionWindow source;
};

constinit BlankPartition blanks[kMaxHardVolumes]{};

u32 hard_disks_mount(const Disk* disks, u32 disk_count, PhysAllocator& pages, HardVolume* out,
                     u32 max, DiskUnits& units) {
    units.count = 0;
    const u32 limit = max < kMaxHardVolumes ? max : kMaxHardVolumes;
    const u32 count = disk_count < kMaxHardDisks ? disk_count : kMaxHardDisks;
    mounted_disks = disks;
    mounted_disk_count = count;
    u32 mounted = 0;
    u32 blank_count = 0;
    for (u32 n = 0; n < count; ++n) {
        const Disk& disk = disks[n];
        if (disk.dev.read == nullptr) {
            continue;
        }
        log_disk(n, disk);

        CacheMemory memory{};
        if (!alloc_cache_memory(pages, memory)) {
            write_prefix(n);
            serial::write("no memory\n");
            continue;
        }
        BlockCache& cache = disk_caches[n];
        cache.init(disk.dev, memory.entries, memory.buckets, memory.data, kCacheEntries);
        disk_cache_ready[n] = true;
        disk_cache_memory[n] = memory;

        AmigaPartitions partitions{};
        const RdbError scan =
            find_amiga_partitions(&read_through_cache, &cache, disk.sectors, partitions,
                                  disk.lba_bytes);
        write_prefix(n);
        serial::write("table ");
        serial::write(table_name(partitions.table));
        serial::write(", ");
        serial::write_dec(partitions.count);
        serial::write(" partitions\n");
        if (scan != RdbError::Ok) {
            write_prefix(n);
            serial::write("scan error: ");
            serial::write(rdb_error_name(scan));
            serial::write_char('\n');
        }
        keep_amiga_ranges(n, partitions, scan);

        // The disk's units, numbered on from those of the disks before it.
        const u32 first_unit = units.count;
        for (u32 c = 0; c < partitions.container_count && units.count < DiskUnits::kMax; ++c) {
            const AmigaContainer& container = partitions.containers[c];
            UnitWindow& window = unit_windows[units.count];
            window = UnitWindow{&cache, container.first, container.sectors};
            DiskUnit& unit = units.unit[units.count];
            const bool writable = !disk.read_only && disk.dev.write != nullptr;
            unit = DiskUnit{&window, read_unit, writable ? write_unit : nullptr, flush_unit,
                            container.sectors, {}, 1};
            unit_product(disk.kind, unit.product);
            write_prefix(n);
            serial::write("scsi.device unit ");
            serial::write_dec(units.count);
            serial::write(", ");
            serial::write_dec(container.sectors);
            serial::write(writable ? " sectors\n" : " sectors, read-only\n");
            ++units.count;
        }

        for (u32 i = 0; i < partitions.count; ++i) {
            if (mounted >= limit) {
                break;
            }
            const AmigaPartition& part = partitions.list[i];
            HardVolume& volume = out[mounted];
            assign_device(out, mounted, part.part.name, volume.device);

            // Directory cache and long name volumes stay read-only: this
            // reader does not know the extra blocks they keep.
            const bool writable =
                !disk.read_only && disk.dev.write != nullptr &&
                (part.part.dos_type & 0xFFu) <= 3u;
            PartitionWindow& source = partition_sources[mounted];
            source.cache = &cache;
            source.base = part.disk_first_sector;
            source.count = part.part.block_count;
            source.writable = writable;
            partition_usage[mounted] = AdfUsage{};
            const BlockSource block_source{&source, read_partition,
                                           writable ? write_partition : nullptr,
                                           writable ? flush_partition : nullptr,
                                           &partition_usage[mounted]};

            const FsError error = adf_mount_partition(block_source, 0, part.part.block_count,
                                                      part.part.reserved, volume.volume);
            if (error != FsError::Ok) {
                write_prefix(n);
                write_name(volume.device, sizeof(volume.device));
                serial::write(": mount error: ");
                serial::write(fs_error_name(error));
                serial::write_char('\n');
                if (error == FsError::Io) {
                    continue;
                }
            }
            volume.mounted = error == FsError::Ok;
            volume.boot_pri = part.part.boot_pri;
            volume.bootable = part.part.bootable;
            volume.writable = block_source.write != nullptr;
            __builtin_memcpy(volume.env, part.part.env, sizeof(volume.env));
            // No unit when the units ran out before this disk's.
            volume.unit = ~0u;
            for (u32 u = first_unit; u < units.count; ++u) {
                const UnitWindow& window = unit_windows[u];
                if (part.disk_first_sector >= window.base &&
                    part.disk_first_sector - window.base < window.count) {
                    volume.unit = u;
                }
            }
            if (volume.mounted) {
                log_volume(n, volume);
                ++mounted;
            } else if (blank_count < kMaxHardVolumes) {
                copy_text(volume.device, part.part.name);
                blanks[blank_count++] = BlankPartition{volume, source};
            }
        }

        if (partitions.skipped != 0) {
            write_prefix(n);
            serial::write_dec(partitions.skipped);
            serial::write(" partitions skipped\n");
        }
    }
    // The partitions without a volume take the places and names that are left.
    for (u32 i = 0; i < blank_count && mounted < limit; ++i) {
        HardVolume& volume = out[mounted];
        volume = blanks[i].volume;
        assign_device(out, mounted, blanks[i].volume.device, volume.device);
        partition_sources[mounted] = blanks[i].source;
        volume.volume.source.ctx = &partition_sources[mounted];
        partition_usage[mounted] = AdfUsage{};
        volume.volume.source.usage = &partition_usage[mounted];
        ++mounted;
    }
    return mounted;
}

BlockCache* hard_disk_cache(u32 n) {
    return n < kMaxHardDisks && disk_cache_ready[n] ? &disk_caches[n] : nullptr;
}

const char* hard_disk_kind(u32 n, u64& sectors) {
    if (n >= mounted_disk_count || hard_disk_cache(n) == nullptr) {
        return nullptr;
    }
    sectors = mounted_disks[n].sectors;
    return mounted_disks[n].kind;
}

AmigaRoom hard_disk_room(u32 n) {
    AmigaRoom room{};
    BlockCache* cache = hard_disk_cache(n);
    if (n >= mounted_disk_count || cache == nullptr) {
        return room;
    }
    const Disk& disk = mounted_disks[n];
    if (disk.read_only || disk.lba_bytes != BlockCache::kSectorBytes) {
        room.result = AmigaRoomResult::ReadOnly;
        return room;
    }
    return find_amiga_room(*cache, disk.sectors);
}

AmigaRoom hard_disk_make_room(u32 n, u64 sectors) {
    AmigaRoom room = hard_disk_room(n);
    if (room.result != AmigaRoomResult::Ok) {
        return room;
    }
    room = make_amiga_room(*hard_disk_cache(n), mounted_disks[n].sectors, sectors);
    write_prefix(n);
    if (room.result == AmigaRoomResult::Ok) {
        serial::write("made an Amiga partition at sector ");
        serial::write_dec(room.first);
        serial::write(", ");
        serial::write_dec(room.sectors);
        serial::write(" sectors\n");
    } else {
        serial::write(amiga_room_text(room.result));
        serial::write_char('\n');
    }
    return room;
}

u64 hard_disks_high_cache_bytes() {
    return high_cache_bytes;
}

u32 hard_disks_with_serial(u32 serial, HardBootVolume& out) {
    u32 matches = 0;
    for (u32 n = 0; n < mounted_disk_count; ++n) {
        const Disk& disk = mounted_disks[n];
        BlockCache* cache = hard_disk_cache(n);
        if (disk.dev.read == nullptr || is_usb(disk) || cache == nullptr) {
            continue;
        }
        FatDiskWindow whole{&read_through_cache, cache, disk.sectors, disk.lba_bytes};
        FatVolume found[kMaxHardVolumes];
        const u32 count = fat_volumes_find(whole, serial_reader, found, kMaxHardVolumes);
        for (u32 i = 0; i < count; ++i) {
            u32 carried = 0;
            if (fat_volume_mount(serial_reader, whole, found[i]) != Fat32Error::Ok ||
                !serial_reader.volume_serial(carried) || carried != serial) {
                continue;
            }
            if (matches++ != 0) {
                continue;
            }
            const AmigaRanges& amiga = amiga_ranges[n];
            FatVolumeFit fit =
                fat_volume_fit(serial_reader, found[i], amiga.range, amiga.count);
            if (fit == FatVolumeFit::Ok && !amiga.complete) {
                fit = FatVolumeFit::OthersUnknown;
            }
            const u64 end = found[i].start_lba + found[i].sectors;
            boot_stretch = DiskStretch{&read_through_cache, &write_through_cache, cache,
                                       found[i].start_lba,
                                       end < disk.sectors ? end : disk.sectors};
            const bool read_only = disk.read_only || disk.dev.write == nullptr ||
                                   !cache->writable();
            out.boot = BootVolume{
                cache,
                fat_stretch_window(boot_stretch, disk.lba_bytes,
                                   !read_only && fit == FatVolumeFit::Ok),
                found[i]};
            out.disk = n;
            out.fit = fit;
            out.read_only = read_only;
        }
    }
    return matches;
}

}
