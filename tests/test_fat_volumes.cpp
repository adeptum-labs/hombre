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

#include "check.hpp"
#include "fat_volumes.hpp"
#include "fat_writer.hpp"
#include "monitor/disk_browser.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace hombre;

namespace {

std::string scratch;

void run(const std::string& command) {
    if (std::system(command.c_str()) != 0) {
        std::fprintf(stderr, "command failed: %s\n", command.c_str());
        std::abort();
    }
}

std::vector<u8> load(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    CHECK(f != nullptr);
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    std::vector<u8> data(static_cast<usize>(size));
    CHECK_EQ(std::fread(data.data(), 1, data.size(), f), data.size());
    std::fclose(f);
    return data;
}

struct Image {
    std::vector<u8> bytes;
    std::vector<u64> reads;
    bool fail = false;
    std::vector<u64> writes;
};

bool read_sector(void* ctx, u64 sector, u8* out) {
    Image& image = *static_cast<Image*>(ctx);
    image.reads.push_back(sector);
    if (image.fail || (sector + 1) * 512 > image.bytes.size()) {
        return false;
    }
    std::memcpy(out, image.bytes.data() + sector * 512, 512);
    return true;
}

bool write_sector(void* ctx, u64 sector, const u8* data) {
    Image& image = *static_cast<Image*>(ctx);
    image.writes.push_back(sector);
    if (image.fail || (sector + 1) * 512 > image.bytes.size()) {
        return false;
    }
    std::memcpy(image.bytes.data() + sector * 512, data, 512);
    return true;
}

FatDiskWindow window(Image& image, u32 lba_bytes = 512) {
    return FatDiskWindow{&read_sector, &image, image.bytes.size() / 512, lba_bytes};
}

// A 48 MiB stick: a FAT32 partition, a Linux one and a FAT16 one, each
// FAT volume with a file of its own.
std::string make_stick() {
    const std::string image = scratch + "/stick.img";
    run("rm -f " + image + " && truncate -s 48M " + image);
    run("printf 'label: dos\\n2048,73728,c\\n75776,4096,83\\n79872,,e\\n' | "
        "sfdisk -q " + image);
    run("mformat -i " + image + "@@1048576 -F -c 1 -T 73728 ::");
    run("mformat -i " + image + "@@" + std::to_string(79872ull * 512) +
        " -c 4 -T 18432 ::");
    run("printf one > " + scratch + "/one.adf && printf two > " + scratch + "/two.dms");
    run("mmd -i " + image + "@@1048576 ::/games");
    run("mcopy -i " + image + "@@1048576 " + scratch + "/one.adf ::/games/one.adf");
    run("mcopy -i " + image + "@@" + std::to_string(79872ull * 512) + " " + scratch +
        "/two.dms ::/two.dms");
    return image;
}

void finds_the_fat_partitions_of_a_stick() {
    Image image{load(make_stick()), {}, false, {}};
    FatDiskWindow disk = window(image);
    Fat32Reader reader;
    FatVolume volumes[4];
    CHECK_EQ(fat_volumes_find(disk, reader, volumes, 4), 2u);
    CHECK_EQ(volumes[0].start_lba, 2048u);
    CHECK_EQ(volumes[0].sectors, 73728u);
    CHECK_EQ(volumes[1].start_lba, 79872u);

    CHECK(fat_volume_mount(reader, disk, volumes[0]) == Fat32Error::Ok);
    MonitorListing listing;
    CHECK(disk_browser_list_fat_directory(reader, "", listing) == FatDirStatus::Ok);
    CHECK_EQ(listing.count, 1u);
    CHECK(std::strcmp(listing.entries[0].name, "games") == 0);
    CHECK(listing.entries[0].is_dir);
    CHECK(disk_browser_list_fat_directory(reader, "games", listing) == FatDirStatus::Ok);
    CHECK_EQ(listing.count, 1u);
    CHECK(std::strcmp(listing.entries[0].name, "one.adf") == 0);
    Fat32File file;
    CHECK(disk_browser_find_fat_file(reader, "games", "ONE.ADF", file));
    u8 data[8]{};
    u32 got = 0;
    CHECK(reader.read_at(file, 0, data, sizeof data, got) == Fat32Error::Ok);
    CHECK_EQ(got, 3u);
    CHECK(std::memcmp(data, "one", 3) == 0);

    CHECK(fat_volume_mount(reader, disk, volumes[1]) == Fat32Error::Ok);
    CHECK(disk_browser_list_fat_directory(reader, "", listing) == FatDirStatus::Ok);
    CHECK_EQ(listing.count, 1u);
    CHECK(std::strcmp(listing.entries[0].name, "two.dms") == 0);

    // Room for one keeps the first.
    CHECK_EQ(fat_volumes_find(disk, reader, volumes, 1), 1u);
    CHECK_EQ(volumes[0].start_lba, 2048u);
}

void finds_no_volume_on_a_disk_without_fat() {
    Image image{std::vector<u8>(4u << 20), {}, false, {}};
    FatDiskWindow disk = window(image);
    Fat32Reader reader;
    FatVolume volumes[4];
    CHECK_EQ(fat_volumes_find(disk, reader, volumes, 4), 0u);
    image.fail = true;
    CHECK_EQ(fat_volumes_find(disk, reader, volumes, 4), 0u);
}

void finds_a_superfloppy() {
    const std::string path = scratch + "/floppy.img";
    run("rm -f " + path + " && truncate -s 40M " + path);
    run("mformat -i " + path + " -F -c 1 -T 81920 ::");
    Image image{load(path), {}, false, {}};
    FatDiskWindow disk = window(image);
    Fat32Reader reader;
    FatVolume volumes[4];
    CHECK_EQ(fat_volumes_find(disk, reader, volumes, 4), 1u);
    CHECK_EQ(volumes[0].start_lba, 0u);
}

// A disk of 4096 byte logical sectors is read as eight of its 512 byte
// sectors for each, and no read reaches past its end.
void reads_logical_sectors_as_512_byte_ones() {
    Image image{std::vector<u8>(64 * 512), {}, false, {}};
    for (usize i = 0; i < image.bytes.size(); ++i) {
        image.bytes[i] = static_cast<u8>(i / 512);
    }
    FatDiskWindow disk = window(image, 4096);
    u8 out[2 * 4096];
    CHECK(fat_disk_read(&disk, 2, 2, out));
    CHECK_EQ(image.reads.size(), 16u);
    CHECK_EQ(image.reads.front(), 16u);
    CHECK_EQ(image.reads.back(), 31u);
    CHECK_EQ(out[0], 16u);
    CHECK_EQ(out[sizeof out - 1], 31u);
    image.reads.clear();
    CHECK(fat_disk_read(&disk, 7, 1, out));
    CHECK(!fat_disk_read(&disk, 7, 2, out));
    CHECK(!fat_disk_read(&disk, 8, 1, out));
    CHECK(!fat_disk_read(&disk, ~0ull, 1, out));
    CHECK_EQ(image.reads.size(), 8u);

    FatDiskWindow odd = window(image, 520);
    CHECK(!fat_disk_read(&odd, 0, 1, out));
    Fat32Reader reader;
    CHECK(fat_volume_mount(reader, odd, FatVolume{}) == Fat32Error::BadGeometry);
}

void names_volumes() {
    char name[kFatVolumeNameBytes];
    fat_volume_name(0, name);
    CHECK(std::strcmp(name, "USB0") == 0);
    fat_volume_name(12, name);
    CHECK(std::strcmp(name, "USB12") == 0);
    u32 index = 99;
    CHECK(fat_volume_index("USB0", index));
    CHECK_EQ(index, 0u);
    CHECK(fat_volume_index("usb7", index));
    CHECK_EQ(index, 7u);
    CHECK(fat_volume_index("Usb12", index));
    CHECK_EQ(index, 12u);
    CHECK(!fat_volume_index("USB", index));
    CHECK(!fat_volume_index("USB01", index));
    CHECK(!fat_volume_index("USB1a", index));
    CHECK(!fat_volume_index("DH0", index));
    CHECK(!fat_volume_index("BOOT", index));
    CHECK(!fat_volume_index("USB99999999999", index));
}

void writes_logical_sectors_as_512_byte_ones() {
    Image image{std::vector<u8>(64 * 512), {}, false, {}};
    FatDiskWindow disk{&read_sector, &image, image.bytes.size() / 512, 4096, &write_sector};
    u8 data[4096];
    for (u32 i = 0; i < sizeof data; ++i) {
        data[i] = static_cast<u8>(i);
    }
    CHECK(fat_disk_write(&disk, 3, 1, data));
    CHECK_EQ(image.writes.size(), 8u);
    CHECK_EQ(image.writes.front(), 24u);
    CHECK_EQ(image.writes.back(), 31u);
    CHECK(std::memcmp(image.bytes.data() + 24 * 512, data, 512) == 0);
    CHECK(std::memcmp(image.bytes.data() + 31 * 512, data + 7 * 512, 512) == 0);

    image.writes.clear();
    CHECK(!fat_disk_write(&disk, 7, 2, data));
    CHECK(!fat_disk_write(&disk, 8, 1, data));
    CHECK(!fat_disk_write(&disk, ~0ull, 1, data));
    CHECK_EQ(image.writes.size(), 0u);
    CHECK(fat_disk_write(&disk, 7, 1, data));
    CHECK_EQ(image.writes.size(), 8u);

    FatDiskWindow read_only = window(image, 4096);
    CHECK(!fat_disk_write(&read_only, 0, 1, data));
    FatDiskWindow odd{&read_sector, &image, image.bytes.size() / 512, 520, &write_sector};
    CHECK(!fat_disk_write(&odd, 0, 1, data));
}

void a_window_without_write_mounts_read_only() {
    const std::string path = scratch + "/readonly.img";
    run("rm -f " + path + " && truncate -s 40M " + path);
    run("mformat -i " + path + " -F -c 1 -T 81920 ::");
    Image image{load(path), {}, false, {}};
    FatDiskWindow disk = window(image);
    Fat32Reader reader;
    CHECK(fat_volume_mount(reader, disk, FatVolume{}) == Fat32Error::Ok);
    CHECK(reader.device().write == nullptr);

    FatDiskWindow writable{&read_sector, &image, image.bytes.size() / 512, 512, &write_sector};
    CHECK(fat_volume_mount(reader, writable, FatVolume{}) == Fat32Error::Ok);
    CHECK(reader.device().write == &fat_disk_write);
}

void counts_volumes_with_a_serial() {
    const u32 serials[] = {7, 9, 7};
    u32 first = 99;
    CHECK_EQ(fat_serial_matches(serials, 3, 7, first), 2u);
    CHECK_EQ(first, 0u);
    CHECK_EQ(fat_serial_matches(serials, 3, 5, first), 0u);
}

constexpr u64 kHardFirst = 2048;
constexpr u64 kHardSectors = 73728;
constexpr u64 kHardEnd = kHardFirst + kHardSectors;

// A hard disk Hombre was installed on, beside another system: a FAT32
// partition from sector 2048 and a Linux one after it. Every sector outside
// the FAT partition holds a pattern of its own, so a stray write shows.
std::vector<u8> make_hard_disk() {
    const std::string path = scratch + "/hard.img";
    run("rm -f " + path + " && truncate -s 64M " + path);
    run("printf 'label: dos\\n2048,73728,c\\n75776,,83\\n' | sfdisk -q " + path);
    run("mformat -i " + path + "@@1048576 -F -c 1 -T 73728 -N 484f4d42 ::");
    run("printf kernel > " + scratch + "/one.adf");
    run("mcopy -i " + path + "@@1048576 " + scratch + "/one.adf ::/KERNEL.ELF");
    std::vector<u8> bytes = load(path);
    for (u64 sector = 1; sector * 512 < bytes.size(); ++sector) {
        if (sector >= kHardFirst && sector < kHardEnd) {
            continue;
        }
        for (u32 i = 0; i < 512; ++i) {
            bytes[sector * 512 + i] = static_cast<u8>(sector * 31 + i);
        }
    }
    return bytes;
}

void save(const std::string& path, const std::vector<u8>& bytes) {
    FILE* f = std::fopen(path.c_str(), "wb");
    CHECK(f != nullptr);
    CHECK_EQ(std::fwrite(bytes.data(), 1, bytes.size(), f), bytes.size());
    std::fclose(f);
}

u16 le16(const std::vector<u8>& bytes, u64 at) {
    return static_cast<u16>(bytes[at] | bytes[at + 1] << 8);
}

void fits_a_volume_inside_its_partition() {
    Image image{make_hard_disk(), {}, false, {}};
    FatDiskWindow disk = window(image);
    Fat32Reader reader;
    const FatVolume volume{kHardFirst, kHardSectors};
    CHECK(fat_volume_fit(reader, volume, nullptr, 0) == FatVolumeFit::NotMounted);
    CHECK(fat_volume_mount(reader, disk, volume) == Fat32Error::Ok);
    u32 serial = 0;
    CHECK(reader.volume_serial(serial));
    CHECK_EQ(serial, 0x484F4D42u);
    CHECK(fat_volume_fit(reader, volume, nullptr, 0) == FatVolumeFit::Ok);

    // The Linux partition and an Amiga one past it touch nothing of it.
    const SectorRange apart[] = {{kHardEnd, 4096}, {0, kHardFirst}, {kHardEnd + 8192, 0}};
    CHECK(fat_volume_fit(reader, volume, apart, 3) == FatVolumeFit::Ok);
    const SectorRange last_sector[] = {{kHardEnd - 1, 1}};
    CHECK(fat_volume_fit(reader, volume, last_sector, 1) == FatVolumeFit::Overlaps);
    const SectorRange inside[] = {{kHardFirst + 100, 10}};
    CHECK(fat_volume_fit(reader, volume, inside, 1) == FatVolumeFit::Overlaps);

    // The reader is not on this volume.
    CHECK(fat_volume_fit(reader, FatVolume{kHardFirst + 1, kHardSectors}, nullptr, 0) ==
          FatVolumeFit::NotMounted);
    // A partition entry smaller than the volume its boot sector describes.
    CHECK(fat_volume_fit(reader, FatVolume{kHardFirst, kHardSectors - 2048}, nullptr, 0) ==
          FatVolumeFit::PastPartition);
}

void refuses_a_volume_a_writer_cannot_keep_sound() {
    std::vector<u8> bytes = make_hard_disk();
    const u64 boot = kHardFirst * 512;
    const FatVolume volume{kHardFirst, kHardSectors};

    Image mirroring_off{bytes, {}, false, {}};
    mirroring_off.bytes[boot + 40] |= 0x80;
    FatDiskWindow disk = window(mirroring_off);
    Fat32Reader reader;
    CHECK(fat_volume_mount(reader, disk, volume) == Fat32Error::Ok);
    CHECK(fat_volume_fit(reader, volume, nullptr, 0) == FatVolumeFit::MirroringOff);

    // An FSInfo sector the FATs start at.
    Image fsinfo{bytes, {}, false, {}};
    const u16 reserved = le16(fsinfo.bytes, boot + 14);
    fsinfo.bytes[boot + 48] = static_cast<u8>(reserved);
    fsinfo.bytes[boot + 49] = static_cast<u8>(reserved >> 8);
    disk = window(fsinfo);
    CHECK(fat_volume_mount(reader, disk, volume) == Fat32Error::Ok);
    CHECK(fat_volume_fit(reader, volume, nullptr, 0) == FatVolumeFit::FsInfoMisplaced);
}

// Through the stretch of its partition, nothing outside the partition is
// read or written, whatever sector is asked for.
void a_stretch_keeps_to_its_partition() {
    Image image{make_hard_disk(), {}, false, {}};
    DiskStretch stretch{&read_sector, &write_sector, &image, kHardFirst, kHardEnd};
    u8 data[512]{};
    CHECK(!disk_stretch_write(&stretch, kHardFirst - 1, data));
    CHECK(!disk_stretch_write(&stretch, kHardEnd, data));
    CHECK(!disk_stretch_write(&stretch, ~0ull, data));
    CHECK(!disk_stretch_read(&stretch, kHardFirst - 1, data));
    CHECK(!disk_stretch_read(&stretch, kHardEnd, data));
    CHECK(image.writes.empty());
    CHECK(image.reads.empty());
    CHECK(disk_stretch_read(&stretch, kHardFirst, data));
    CHECK(disk_stretch_read(&stretch, kHardEnd - 1, data));

    FatDiskWindow read_only = fat_stretch_window(stretch, 512, false);
    CHECK(read_only.write == nullptr);
    CHECK_EQ(read_only.sectors, kHardEnd);
    Fat32Reader reader;
    CHECK(fat_volume_mount(reader, read_only, FatVolume{kHardFirst, kHardSectors}) ==
          Fat32Error::Ok);
    FatWriter writer;
    Fat32File file;
    CHECK(writer.create_file(reader, "HOMBRE.CFG", 16384, 0, 0, file) ==
          FatWriteError::ReadOnly);
    CHECK(image.writes.empty());

    DiskStretch no_write{&read_sector, nullptr, &image, kHardFirst, kHardEnd};
    CHECK(fat_stretch_window(no_write, 512, true).write == nullptr);
}

// HOMBRE.CFG and HOMBRE.LOG made and written on the hard disk change only
// the FAT, the FSInfo sector, the root directory and their own clusters,
// and the volume stays sound.
void saves_on_a_hard_disk_touch_only_their_files() {
    const std::vector<u8> before = make_hard_disk();
    Image image{before, {}, false, {}};
    DiskStretch stretch{&read_sector, &write_sector, &image, kHardFirst, kHardEnd};
    FatDiskWindow disk = fat_stretch_window(stretch, 512, true);
    Fat32Reader reader;
    const FatVolume volume{kHardFirst, kHardSectors};
    CHECK(fat_volume_mount(reader, disk, volume) == Fat32Error::Ok);
    CHECK(fat_volume_fit(reader, volume, nullptr, 0) == FatVolumeFit::Ok);

    FatWriter writer;
    Fat32File cfg;
    Fat32File log;
    CHECK(writer.create_file(reader, "HOMBRE.CFG", 16384, 0, 0, cfg) == FatWriteError::Ok);
    CHECK(writer.create_file(reader, "HOMBRE.LOG", 65536, 0, 0, log) == FatWriteError::Ok);
    std::vector<u8> slot(4096, 'c');
    CHECK(writer.write(reader, cfg, 4096, slot.data(), 4096) == FatWriteError::Ok);
    std::vector<u8> text(65536, 'l');
    CHECK(writer.write(reader, log, 0, text.data(), 65536) == FatWriteError::Ok);

    const FatGeometry geometry = reader.geometry();
    const auto allowed = [&](u64 sector) {
        if (sector < kHardFirst) {
            return false;
        }
        const u64 at = sector - kHardFirst;
        const u64 fats_end = geometry.fat_start + u64{geometry.fats} * geometry.fat_size;
        if (at >= geometry.fat_start && at < fats_end) {
            return true;
        }
        if (at == geometry.fsinfo_sector) {
            return true;
        }
        const u64 root = geometry.data_start +
                         u64{geometry.root_cluster - 2} * geometry.sectors_per_cluster;
        if (at >= root && at < root + geometry.sectors_per_cluster) {
            return true;
        }
        for (const Fat32File* file : {&cfg, &log}) {
            for (u32 offset = 0; offset < file->size; offset += 512) {
                u64 lba = 0;
                CHECK(reader.file_sector(*file, offset, lba) == Fat32Error::Ok);
                if (lba == sector) {
                    return true;
                }
            }
        }
        return false;
    };
    CHECK(!image.writes.empty());
    for (const u64 sector : image.writes) {
        CHECK(allowed(sector));
    }
    CHECK(std::memcmp(image.bytes.data(), before.data(), kHardFirst * 512) == 0);
    CHECK(std::memcmp(image.bytes.data() + kHardEnd * 512, before.data() + kHardEnd * 512,
                      before.size() - kHardEnd * 512) == 0);

    const std::string path = scratch + "/hard-saved.img";
    save(path, image.bytes);
    run("mtype -i " + path + "@@1048576 ::/HOMBRE.CFG | grep -q cccc");
    run("mtype -i " + path + "@@1048576 ::/KERNEL.ELF | grep -q kernel");
    run("dd if=" + path + " of=" + scratch + "/hard-part.img bs=512 skip=2048 count=73728 "
        "status=none && /usr/sbin/fsck.fat -n " + scratch + "/hard-part.img > /dev/null");
}

u32 fat_entry_at(const u8* p, u32 bytes) {
    u32 value = 0;
    for (u32 i = 0; i < bytes; ++i) {
        value |= u32{p[i]} << (8 * i);
    }
    return value;
}

void set_fat_entry_at(u8* p, u32 bytes, u32 value) {
    for (u32 i = 0; i < bytes; ++i) {
        p[i] = static_cast<u8>(value >> (8 * i));
    }
}

// A superfloppy with a three cluster file, BIG.BIN, on it.
Image make_file_volume(const std::string& format, u32 cluster_bytes) {
    const std::string path = scratch + "/file.img";
    run("rm -f " + path + " && truncate -s 80M " + path);
    run("mformat -i " + path + " " + format + " ::");
    std::vector<u8> data(3 * cluster_bytes);
    for (usize i = 0; i < data.size(); ++i) {
        data[i] = static_cast<u8>(i / 512 * 7 + i);
    }
    save(scratch + "/big.bin", data);
    run("mcopy -i " + path + " " + scratch + "/big.bin ::/BIG.BIN");
    return Image{load(path), {}, false, {}};
}

// Moves the file's middle cluster to the last one of the volume, so that its
// chain jumps.
void fragment(Image& image, const FatGeometry& g, u32 first_cluster) {
    u8* fat = image.bytes.data() + u64{g.fat_start} * g.sector_bytes;
    const u32 width = g.fat16 ? 2 : 4;
    const u32 bytes = g.sectors_per_cluster * g.sector_bytes;
    const auto cluster = [&](u32 number) {
        return image.bytes.data() + u64{g.data_start} * g.sector_bytes + u64{number - 2} * bytes;
    };
    const u32 middle = fat_entry_at(fat + width * first_cluster, width);
    const u32 last = fat_entry_at(fat + width * middle, width);
    const u32 far = g.cluster_count + 1;
    CHECK_EQ(fat_entry_at(fat + width * far, width), 0u);
    std::memcpy(cluster(far), cluster(middle), bytes);
    std::memset(cluster(middle), 0, bytes);
    set_fat_entry_at(fat + width * first_cluster, width, far);
    set_fat_entry_at(fat + width * far, width, last);
    set_fat_entry_at(fat + width * middle, width, 0);
}

void expect_sectors_of_the_file(Image& image, u32 lba_bytes) {
    FatDiskWindow disk = window(image, lba_bytes);
    Fat32Reader reader;
    CHECK(fat_volume_mount(reader, disk, FatVolume{}) == Fat32Error::Ok);
    Fat32File file;
    CHECK(reader.find_in_root("BIG.BIN", file) == Fat32Error::Ok);
    fragment(image, reader.geometry(), file.first_cluster);
    reader.forget_cache();

    const u32 count = file.size / 512;
    std::vector<u64> sectors(count);
    CHECK(fat_file_sectors(reader, file, lba_bytes, sectors.data(), count) == Fat32Error::Ok);
    bool jumps = false;
    for (u32 i = 0; i < count; ++i) {
        u8 expected[512];
        u32 got = 0;
        CHECK(reader.read_at(file, i * 512, expected, sizeof expected, got) == Fat32Error::Ok);
        CHECK(std::memcmp(image.bytes.data() + sectors[i] * 512, expected, 512) == 0);
        jumps = jumps || (i != 0 && sectors[i] != sectors[i - 1] + 1);
    }
    CHECK(jumps);
    CHECK(fat_file_sectors(reader, file, lba_bytes, sectors.data(), count + 1) ==
          Fat32Error::BadGeometry);
}

void maps_a_file_to_the_sectors_of_its_disk() {
    Image image = make_file_volume("-F -c 2 -T 140000", 2 * 512);
    expect_sectors_of_the_file(image, 512);

    // With FAT mirroring off the chain may be stale.
    image.bytes[40] = 0x81;
    FatDiskWindow disk = window(image);
    Fat32Reader reader;
    CHECK(fat_volume_mount(reader, disk, FatVolume{}) == Fat32Error::Ok);
    Fat32File file;
    CHECK(reader.find_in_root("BIG.BIN", file) == Fat32Error::Ok);
    u64 sector = 0;
    CHECK(fat_file_sectors(reader, file, 512, &sector, 1) == Fat32Error::BadGeometry);
}

// A chain that leads back into itself would have two parts of the file
// written to the same sectors.
void refuses_a_file_whose_chain_loops() {
    Image image = make_file_volume("-F -c 2 -T 140000", 2 * 512);
    FatDiskWindow disk = window(image);
    Fat32Reader reader;
    CHECK(fat_volume_mount(reader, disk, FatVolume{}) == Fat32Error::Ok);
    Fat32File file;
    CHECK(reader.find_in_root("BIG.BIN", file) == Fat32Error::Ok);
    const FatGeometry& g = reader.geometry();
    u8* fat = image.bytes.data() + u64{g.fat_start} * g.sector_bytes;
    set_fat_entry_at(fat + 4 * file.first_cluster, 4, file.first_cluster);
    reader.forget_cache();

    std::vector<u64> sectors(file.size / 512);
    CHECK(fat_file_sectors(reader, file, 512, sectors.data(),
                           static_cast<u32>(sectors.size())) != Fat32Error::Ok);
}

void maps_a_file_on_a_disk_of_4096_byte_sectors() {
    Image image = make_file_volume("-S 5 -c 1 -T 16384", 4096);
    expect_sectors_of_the_file(image, 4096);
}

}

int main() {
    char dir[] = "/tmp/hombre-fat-volumes-XXXXXX";
    if (mkdtemp(dir) == nullptr) {
        return 1;
    }
    scratch = dir;
    finds_the_fat_partitions_of_a_stick();
    finds_no_volume_on_a_disk_without_fat();
    finds_a_superfloppy();
    reads_logical_sectors_as_512_byte_ones();
    names_volumes();
    writes_logical_sectors_as_512_byte_ones();
    a_window_without_write_mounts_read_only();
    counts_volumes_with_a_serial();
    fits_a_volume_inside_its_partition();
    refuses_a_volume_a_writer_cannot_keep_sound();
    a_stretch_keeps_to_its_partition();
    saves_on_a_hard_disk_touch_only_their_files();
    maps_a_file_to_the_sectors_of_its_disk();
    maps_a_file_on_a_disk_of_4096_byte_sectors();
    refuses_a_file_whose_chain_loops();
    run("rm -f " + scratch + "/*.img " + scratch + "/one.adf " + scratch + "/two.dms " +
        scratch + "/big.bin && rmdir " + scratch);
    return check::finish("test_fat_volumes");
}
