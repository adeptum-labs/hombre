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
#include "disk_browser.hpp"
#include "fat_volumes.hpp"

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
    run("rm -f " + scratch + "/*.img " + scratch + "/one.adf " + scratch + "/two.dms && rmdir " +
        scratch);
    return check::finish("test_fat_volumes");
}
