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
#include "monitor/disk_browser.hpp"
#include "ofs_writer.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 kBlock = 512;
constexpr u32 kBlocks = 1760;

std::string scratch;

void run(const std::string& command) {
    if (std::system(command.c_str()) != 0) {
        std::fprintf(stderr, "command failed: %s\n", command.c_str());
        std::abort();
    }
}

void save(const std::string& path, const std::vector<u8>& data) {
    FILE* f = std::fopen(path.c_str(), "wb");
    CHECK(f != nullptr);
    if (!data.empty()) {
        CHECK_EQ(std::fwrite(data.data(), 1, data.size(), f), data.size());
    }
    std::fclose(f);
}

// Bytes that differ at every position, so a misplaced sector shows.
std::vector<u8> pattern(u32 bytes, u32 seed) {
    std::vector<u8> data(bytes);
    u32 x = seed * 2654435761u + 1;
    for (u32 i = 0; i < bytes; ++i) {
        x = x * 1103515245u + 12345u;
        data[i] = static_cast<u8>(x >> 16);
    }
    return data;
}

// A FAT32 volume of `mib` MiB at the start of its image, made by mtools as
// tools/make_image.sh makes the boot image's ESP.
std::string make_fat_volume(const char* name, u32 mib, u32 cluster) {
    const std::string image = scratch + "/" + name;
    run("rm -f " + image + " && truncate -s " + std::to_string(mib + 1) + "M " + image);
    run("mformat -i " + image + " -F -c " + std::to_string(cluster) + " -T " +
        std::to_string(mib * 2048) + " ::");
    return image;
}

std::string make_fat16_volume(const char* name, u32 mib, u32 cluster) {
    const std::string image = scratch + "/" + name;
    run("rm -f " + image + " && truncate -s " + std::to_string(mib) + "M " + image);
    run("mformat -i " + image + " -c " + std::to_string(cluster) + " -T " +
        std::to_string(mib * 2048) + " ::");
    return image;
}

void put_file(const std::string& volume, const std::string& name, const std::vector<u8>& data) {
    const std::string host = scratch + "/payload";
    save(host, data);
    run("mcopy -o -i " + volume + " " + host + " \"::/" + name + "\"");
}

struct FatDisk {
    std::string path;
    u32 reads = 0;
    u32 fail_after = ~0u;

    static bool read(void* ctx, u64 lba, u32 count, void* dest) {
        FatDisk* disk = static_cast<FatDisk*>(ctx);
        if (disk->reads++ >= disk->fail_after) {
            return false;
        }
        FILE* f = std::fopen(disk->path.c_str(), "rb");
        CHECK(f != nullptr);
        const bool ok = std::fseek(f, static_cast<long>(lba * 512), SEEK_SET) == 0 &&
                        std::fread(dest, 512, count, f) == count;
        std::fclose(f);
        return ok;
    }

    Fat32Device device() { return Fat32Device{&FatDisk::read, this}; }
};

void mount_fat(FatDisk& disk, Fat32Reader& reader) {
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
}

AdfVolume mount(const std::vector<u8>& image) {
    AdfVolume volume{};
    CHECK_EQ(adf_mount(image.data(), image.size(), volume), FsError::Ok);
    return volume;
}

std::vector<std::string> names(const MonitorListing& listing) {
    std::vector<std::string> out;
    for (u32 i = 0; i < listing.count; ++i) {
        out.emplace_back(listing.entries[i].name);
    }
    return out;
}

std::vector<std::string> expected(std::initializer_list<const char*> list) {
    std::vector<std::string> out;
    for (const char* name : list) {
        out.emplace_back(name);
    }
    return out;
}

void set_name(BootFile& file, const char* name) {
    u32 i = 0;
    for (; name[i] != '\0' && i + 1 < sizeof file.name; ++i) {
        file.name[i] = name[i];
    }
    file.name[i] = '\0';
}

std::vector<AdfFile> sample_files() {
    return {
        {"Games/one.adf", {}},
        {"Games/Two.DMS", {}},
        {"Games/notes.txt", {}},
        {"Docs/readme", {}},
        {"Music/song.mod", {}},
        {"Beta.ADF", {}},
        {"alpha.dms", {}},
        {"Gamma.txt", {}},
    };
}

void lists_directories_first_then_names() {
    const std::vector<u8> image = build_adf("Work", false, sample_files());
    const AdfVolume volume = mount(image);
    MonitorListing listing;
    disk_browser_list_directory(volume, "", listing);

    CHECK_EQ(listing.count, 5u);
    CHECK(!listing.truncated);
    CHECK(listing.error[0] == '\0');
    CHECK(std::string(listing.path).empty());
    CHECK(names(listing) == expected({"Docs", "Games", "Music", "alpha.dms", "Beta.ADF"}));
    CHECK(listing.entries[0].is_dir);
    CHECK(listing.entries[1].is_dir);
    CHECK(listing.entries[2].is_dir);
    CHECK(!listing.entries[3].is_dir);
    CHECK(!listing.entries[4].is_dir);
}

void lists_archives_on_an_amiga_volume() {
    std::vector<AdfFile> files = sample_files();
    files.push_back({"Games/Pack.LHA", {}});
    files.push_back({"Top.lzx", {}});
    files.push_back({"Old.lzh", {}});
    const std::vector<u8> image = build_adf("Work", false, files);
    const AdfVolume volume = mount(image);
    MonitorListing listing;
    disk_browser_list_directory(volume, "", listing, MonitorFilter::Archives);
    CHECK(names(listing) == expected({"Docs", "Games", "Music", "Old.lzh", "Top.lzx"}));
    disk_browser_list_directory(volume, "Games", listing, MonitorFilter::Archives);
    CHECK(names(listing) == expected({"Pack.LHA"}));
    disk_browser_list_directory(volume, "Games", listing);
    CHECK(names(listing) == expected({"one.adf", "Two.DMS"}));
}

void lists_one_directory() {
    const std::vector<u8> image = build_adf("Work", false, sample_files());
    const AdfVolume volume = mount(image);
    MonitorListing listing;
    disk_browser_list_directory(volume, "Games", listing);

    CHECK(std::string(listing.path) == std::string("Games"));
    CHECK(names(listing) == expected({"one.adf", "Two.DMS"}));
    CHECK(!listing.truncated);
    CHECK(listing.error[0] == '\0');
}

void reports_errors() {
    const std::vector<u8> image = build_adf("Work", false, sample_files());
    const AdfVolume volume = mount(image);

    MonitorListing listing;
    disk_browser_list_directory(volume, "Gamma.txt", listing);
    CHECK_EQ(listing.count, 0u);
    CHECK(std::string(listing.error) == std::string(fs_error_name(FsError::NotDir)));

    disk_browser_list_directory(volume, "Missing", listing);
    CHECK_EQ(listing.count, 0u);
    CHECK(std::string(listing.error) == std::string(fs_error_name(FsError::NotFound)));
}

struct Device {
    const std::vector<u8>& bytes;
    bool fail = false;
};

bool read_block(void* ctx, u32 block, u8* out) {
    Device& device = *static_cast<Device*>(ctx);
    if (device.fail || block >= device.bytes.size() / kBlock) {
        return false;
    }
    std::memcpy(out, device.bytes.data() + static_cast<usize>(block) * kBlock, kBlock);
    return true;
}

void reports_an_unreadable_directory() {
    const std::vector<u8> image = build_adf("Work", false, sample_files());
    Device device{image};
    const BlockSource source{&device, &read_block, nullptr, nullptr};
    AdfVolume volume{};
    CHECK_EQ(adf_mount_partition(source, 0, kBlocks, 2, volume), FsError::Ok);

    device.fail = true;
    MonitorListing listing;
    disk_browser_list_directory(volume, "", listing);
    CHECK_EQ(listing.count, 0u);
    CHECK(std::string(listing.error) == std::string(fs_error_name(FsError::Io)));
}

void marks_a_listing_it_cannot_hold_whole() {
    std::vector<AdfFile> files;
    for (u32 i = 0; i < MonitorSnapshot::kMaxEntries + 4; ++i) {
        char name[16];
        std::snprintf(name, sizeof name, "f%03u.adf", i);
        files.push_back({name, {}});
    }
    const std::vector<u8> image = build_adf("Work", false, files);
    const AdfVolume volume = mount(image);
    MonitorListing listing;
    disk_browser_list_directory(volume, "", listing);

    CHECK_EQ(listing.count, MonitorSnapshot::kMaxEntries);
    CHECK(listing.truncated);
    CHECK(std::string(listing.entries[0].name) == std::string("f000.adf"));
    CHECK(std::string(listing.entries[MonitorSnapshot::kMaxEntries - 1].name) ==
          std::string("f255.adf"));
}

void lists_partitions_as_directories() {
    const char* devices[] = {"DH0", "DH1", "", nullptr, "DH2"};
    MonitorListing listing;
    disk_browser_list_partitions(devices, 5, listing);

    CHECK_EQ(listing.count, 3u);
    CHECK(names(listing) == expected({"DH0:", "DH1:", "DH2:"}));
    CHECK(listing.entries[0].is_dir);
    CHECK(listing.entries[1].is_dir);
    CHECK(listing.entries[2].is_dir);
    CHECK(!listing.truncated);
    CHECK(listing.error[0] == '\0');
}

void lists_boot_before_the_partitions() {
    const char* devices[] = {"AA", "DH0"};
    MonitorListing listing;
    disk_browser_list_partitions(devices, 2, listing, true);

    CHECK_EQ(listing.count, 3u);
    CHECK(names(listing) == expected({"BOOT:", "AA:", "DH0:"}));
    CHECK(listing.entries[0].is_dir);
    CHECK(!listing.truncated);
}

void lists_boot_files_sorted() {
    BootFile files[3]{};
    set_name(files[0], "b.adf");
    set_name(files[1], "A.DMS");
    set_name(files[2], "c.txt");
    MonitorListing listing;
    disk_browser_list_boot_files(files, 3, "BOOT:", listing);

    CHECK(std::string(listing.path) == std::string("BOOT:"));
    CHECK(names(listing) == expected({"A.DMS", "b.adf", "c.txt"}));
    CHECK(!listing.entries[0].is_dir);
    CHECK(!listing.entries[1].is_dir);
    CHECK(!listing.entries[2].is_dir);
    CHECK(!listing.truncated);
    CHECK(listing.error[0] == '\0');
}

void finds_boot_files_without_case() {
    BootFile files[2]{};
    set_name(files[0], "Some Disk.adf");
    set_name(files[1], "other.dms");

    CHECK(disk_browser_find_boot_file(files, 2, "some disk.ADF") == &files[0]);
    CHECK(disk_browser_find_boot_file(files, 2, "OTHER.DMS") == &files[1]);
    CHECK(disk_browser_find_boot_file(files, 2, "missing.adf") == nullptr);
    CHECK(disk_browser_find_boot_file(nullptr, 0, "missing.adf") == nullptr);
}

void lists_fat_directories_first_then_names() {
    const std::string volume = make_fat_volume("fatlist.img", 40, 1);
    run("mmd -i " + volume + " ::/Games ::/Docs ::/Music");
    put_file(volume, "Games/One.adf", pattern(100, 1));
    put_file(volume, "Games/Two.DMS", pattern(120, 2));
    put_file(volume, "Games/Notes.txt", pattern(10, 3));
    put_file(volume, "Docs/readme", pattern(10, 4));
    put_file(volume, "Music/song.mod", pattern(10, 5));
    put_file(volume, "Beta.ADF", pattern(50, 6));
    put_file(volume, "Alpha.dms", pattern(60, 7));
    put_file(volume, "Gamma.txt", pattern(10, 8));
    put_file(volume, "Empty.adf", {});
    put_file(volume, "Big.adf", pattern(kBootFileMaxBytes + 1, 9));
    FatDisk disk{volume};
    Fat32Reader reader;
    mount_fat(disk, reader);

    MonitorListing listing;
    CHECK_EQ(disk_browser_list_fat_directory(reader, "", listing), FatDirStatus::Ok);
    CHECK_EQ(listing.count, 5u);
    CHECK(!listing.truncated);
    CHECK(listing.error[0] == '\0');
    CHECK(std::string(listing.path).empty());
    CHECK(names(listing) == expected({"Docs", "Games", "Music", "Alpha.dms", "Beta.ADF"}));
    CHECK(listing.entries[0].is_dir);
    CHECK(listing.entries[1].is_dir);
    CHECK(listing.entries[2].is_dir);
    CHECK(!listing.entries[3].is_dir);
    CHECK(!listing.entries[4].is_dir);

    CHECK_EQ(disk_browser_list_fat_directory(reader, "Games", listing), FatDirStatus::Ok);
    CHECK(std::string(listing.path) == std::string("Games"));
    CHECK(names(listing) == expected({"One.adf", "Two.DMS"}));
    CHECK(!listing.truncated);

    // A listing line stands for the entry it was made from; a file the
    // listing leaves out has no line.
    Fat32File file;
    CHECK(disk_browser_find_fat_file(reader, "Games", "One.adf", file));
    CHECK_EQ(file.size, 100u);
    CHECK(disk_browser_find_fat_file(reader, "games", "ONE.ADF", file));
    CHECK_EQ(file.size, 100u);
    CHECK(disk_browser_find_fat_file(reader, "", "Games", file));
    CHECK((file.attributes & 0x10) != 0);
    CHECK(!disk_browser_find_fat_file(reader, "Games", "Notes.txt", file));
    CHECK(!disk_browser_find_fat_file(reader, "Games", "Missing.adf", file));
    CHECK(!disk_browser_find_fat_file(reader, "Missing", "One.adf", file));
}

void lists_fat16_directories_and_files() {
    const std::string volume = make_fat16_volume("fat16list.img", 32, 4);
    run("mmd -i " + volume + " ::/Disks");
    put_file(volume, "Disks/One.adf", pattern(100, 12));
    put_file(volume, "Root.dms", pattern(120, 13));
    FatDisk disk{volume};
    Fat32Reader reader;
    mount_fat(disk, reader);

    MonitorListing listing;
    CHECK_EQ(disk_browser_list_fat_directory(reader, "", listing), FatDirStatus::Ok);
    CHECK(names(listing) == expected({"Disks", "Root.dms"}));
    CHECK_EQ(disk_browser_list_fat_directory(reader, "Disks", listing), FatDirStatus::Ok);
    CHECK(names(listing) == expected({"One.adf"}));
    Fat32File file;
    CHECK(disk_browser_find_fat_file(reader, "Disks", "One.adf", file));
    CHECK_EQ(file.size, 100u);
}

void makes_fat_names_unique_after_the_browser_cut() {
    const std::string volume = make_fat_volume("fatunique.img", 40, 1);
    const std::string stem = "a disk image whose name is longer than the browser ";
    put_file(volume, stem + "one.adf", pattern(111, 10));
    put_file(volume, stem + "two.adf", pattern(222, 11));
    FatDisk disk{volume};
    Fat32Reader reader;
    mount_fat(disk, reader);

    MonitorListing listing;
    CHECK_EQ(disk_browser_list_fat_directory(reader, "", listing), FatDirStatus::Ok);
    CHECK_EQ(listing.count, 2u);
    const std::string first(listing.entries[0].name);
    const std::string second(listing.entries[1].name);
    CHECK(first != second);
    CHECK(first.size() <= boot_files::kBrowserNameChars);
    CHECK(second.size() <= boot_files::kBrowserNameChars);
    CHECK(first.substr(first.size() - 4) == std::string(".adf"));
    CHECK(second.substr(second.size() - 4) == std::string(".adf"));

    // The name the listing made up resolves to the file it was made for.
    Fat32File one;
    Fat32File two;
    CHECK(disk_browser_find_fat_file(reader, "", first.c_str(), one));
    CHECK(disk_browser_find_fat_file(reader, "", second.c_str(), two));
    CHECK_EQ(one.size, 111u);
    CHECK_EQ(two.size, 222u);
    CHECK(one.first_cluster != two.first_cluster);
    std::string upper = second;
    for (char& c : upper) {
        c = disk_browser_detail::fold_ascii(c);
    }
    Fat32File again;
    CHECK(disk_browser_find_fat_file(reader, "", upper.c_str(), again));
    CHECK_EQ(again.size, two.size);
}

void reports_fat_listing_errors() {
    const std::string volume = make_fat_volume("faterrors.img", 40, 1);
    run("mmd -i " + volume + " ::/Games");
    put_file(volume, "Games/One.adf", pattern(100, 14));
    put_file(volume, "Gamma.txt", pattern(10, 15));
    FatDisk disk{volume};
    Fat32Reader reader;
    mount_fat(disk, reader);

    MonitorListing listing;
    CHECK_EQ(disk_browser_list_fat_directory(reader, "Missing", listing),
             FatDirStatus::NotFound);
    CHECK_EQ(listing.count, 0u);
    CHECK(std::string(listing.path) == std::string("Missing"));
    CHECK(std::string(listing.error) == std::string("not found"));

    CHECK_EQ(disk_browser_list_fat_directory(reader, "Gamma.txt", listing),
             FatDirStatus::NotADirectory);
    CHECK_EQ(listing.count, 0u);
    CHECK(std::string(listing.error) == std::string("not a directory"));

    disk.fail_after = disk.reads;
    CHECK_EQ(disk_browser_list_fat_directory(reader, "", listing), FatDirStatus::ReadError);
    CHECK_EQ(listing.count, 0u);
}

// The name the root listing shows for the drawer whose name starts with
// `prefix`, or "" when there is none.
std::string shown_drawer(const MonitorListing& listing, const std::string& prefix,
                         u32 skip = 0) {
    for (u32 i = 0; i < listing.count; ++i) {
        const std::string name(listing.entries[i].name);
        if (listing.entries[i].is_dir && name.compare(0, prefix.size(), prefix) == 0) {
            if (skip == 0) {
                return name;
            }
            --skip;
        }
    }
    return "";
}

void opens_fat_drawers_by_their_shown_names() {
    const std::string volume = make_fat_volume("fatdrawers.img", 40, 1);
    const std::string long_name = "A drawer whose name is longer than the browser shows";
    const std::string stem = "Collection of disk images, part ";
    // The drawer names are UTF-8 to mtools, which makes long names of them.
    run("LC_ALL=C.UTF-8 mmd -i " + volume + " \"::/" + long_name + "\" \"::/Spiele f\xc3\xbcr Kinder\" \"::/" +
        stem + "one\" \"::/" + stem + "two\"");
    put_file(volume, long_name + "/Long.adf", pattern(101, 20));
    save(scratch + "/payload", pattern(104, 23));
    run("LC_ALL=C.UTF-8 mcopy -o -i " + volume + " " + scratch + "/payload \"::/Spiele f\xc3\xbcr Kinder/Umlaut.adf\"");
    put_file(volume, stem + "one/One.adf", pattern(102, 21));
    put_file(volume, stem + "two/Two.adf", pattern(103, 22));
    FatDisk disk{volume};
    Fat32Reader reader;
    mount_fat(disk, reader);

    MonitorListing listing;
    CHECK_EQ(disk_browser_list_fat_directory(reader, "", listing), FatDirStatus::Ok);
    CHECK_EQ(listing.count, 4u);

    // Cut to the browser's length.
    const std::string cut = shown_drawer(listing, "A drawer");
    CHECK(!cut.empty());
    CHECK(cut.size() <= boot_files::kBrowserNameChars);
    CHECK(cut != long_name);
    CHECK_EQ(disk_browser_list_fat_directory(reader, cut.c_str(), listing), FatDirStatus::Ok);
    CHECK(names(listing) == expected({"Long.adf"}));
    Fat32File file;
    CHECK(disk_browser_find_fat_file(reader, cut.c_str(), "Long.adf", file));
    CHECK_EQ(file.size, 101u);
    CHECK(disk_browser_find_fat_file(reader, ("/" + cut + "/").c_str(), "LONG.ADF", file));
    CHECK_EQ(file.size, 101u);

    // A character the browser cannot show replaced.
    CHECK_EQ(disk_browser_list_fat_directory(reader, "", listing), FatDirStatus::Ok);
    const std::string replaced = shown_drawer(listing, "Spiele");
    CHECK(replaced == std::string("Spiele f?r Kinder"));
    CHECK_EQ(disk_browser_list_fat_directory(reader, replaced.c_str(), listing),
             FatDirStatus::Ok);
    CHECK(names(listing) == expected({"Umlaut.adf"}));
    CHECK(disk_browser_find_fat_file(reader, replaced.c_str(), "Umlaut.adf", file));
    CHECK_EQ(file.size, 104u);

    // Two names that are the same once cut, made unique in directory order.
    CHECK_EQ(disk_browser_list_fat_directory(reader, "", listing), FatDirStatus::Ok);
    const std::string first = shown_drawer(listing, "Collection");
    const std::string second = shown_drawer(listing, "Collection", 1);
    CHECK(!first.empty());
    CHECK(!second.empty());
    CHECK(first != second);
    Fat32File one;
    Fat32File two;
    const bool first_is_one = disk_browser_find_fat_file(reader, first.c_str(), "One.adf", one);
    const std::string other = first_is_one ? second : first;
    CHECK(disk_browser_find_fat_file(reader, other.c_str(), "Two.adf", two));
    if (!first_is_one) {
        CHECK(disk_browser_find_fat_file(reader, second.c_str(), "One.adf", one));
    }
    CHECK_EQ(one.size, 102u);
    CHECK_EQ(two.size, 103u);
    CHECK(!disk_browser_find_fat_file(reader, other.c_str(), "One.adf", one));
    CHECK_EQ(disk_browser_list_fat_directory(reader, other.c_str(), listing), FatDirStatus::Ok);
    CHECK(names(listing) == expected({"Two.adf"}));

    // The full long name of a cut drawer is not a name the browser shows.
    CHECK_EQ(disk_browser_list_fat_directory(reader, long_name.c_str(), listing),
             FatDirStatus::NotFound);
}

void marks_a_fat_listing_it_cannot_hold_whole() {
    const std::string volume = make_fat_volume("fatmany.img", 40, 1);
    std::string command = "mmd -i " + volume;
    for (u32 i = 0; i < MonitorSnapshot::kMaxEntries + 4; ++i) {
        char name[16];
        std::snprintf(name, sizeof name, " ::/D%03u", i);
        command += name;
    }
    run(command);
    FatDisk disk{volume};
    Fat32Reader reader;
    mount_fat(disk, reader);

    MonitorListing listing;
    CHECK_EQ(disk_browser_list_fat_directory(reader, "", listing), FatDirStatus::Truncated);
    CHECK_EQ(listing.count, MonitorSnapshot::kMaxEntries);
    CHECK(listing.truncated);
    CHECK(std::string(listing.entries[0].name) == std::string("D000"));
    CHECK(std::string(listing.entries[MonitorSnapshot::kMaxEntries - 1].name) ==
          std::string("D255"));
}

void makes_fat_display_names() {
    char name[boot_files::kBrowserNameChars + 1];
    disk_browser_detail::fat_display_name(u"a name that fits.adf", name);
    CHECK(std::string(name) == std::string("a name that fits.adf"));

    disk_browser_detail::fat_display_name(
        u"a disk image name that is far too long for the browser to show.adf", name);
    const std::string cut(name);
    CHECK(cut.size() <= boot_files::kBrowserNameChars);
    CHECK(cut.size() >= 4u);
    CHECK(cut.substr(cut.size() - 4) == std::string(".adf"));

    const char16_t accented[] = {u'c', u'a', u'f', static_cast<char16_t>(0xE9), u'.',
                                 u'a', u'd', u'f', u'\0'};
    disk_browser_detail::fat_display_name(accented, name);
    CHECK(std::string(name) == std::string("caf?.adf"));
}

void splits_paths() {
    char partition[kDiskPartitionBytes];
    char rest[kDiskPathBytes];

    CHECK(disk_browser_split("DH0:Disks/x.adf", partition, rest));
    CHECK(std::string(partition) == std::string("DH0"));
    CHECK(std::string(rest) == std::string("Disks/x.adf"));

    CHECK(disk_browser_split("DH1:", partition, rest));
    CHECK(std::string(partition) == std::string("DH1"));
    CHECK(std::string(rest).empty());

    CHECK(disk_browser_split("DH2://Games//one.dms", partition, rest));
    CHECK(std::string(partition) == std::string("DH2"));
    CHECK(std::string(rest) == std::string("Games//one.dms"));

    CHECK(!disk_browser_split("", partition, rest));
    CHECK(!disk_browser_split("Disks/x.adf", partition, rest));
    CHECK(!disk_browser_split(":x", partition, rest));
}

void splits_a_path_into_directory_and_name() {
    char dir[kDiskPathBytes];
    char name[kDiskPathBytes];
    CHECK(disk_browser_split_leaf("games/sub/x.adf", dir, name));
    CHECK(std::strcmp(dir, "games/sub") == 0);
    CHECK(std::strcmp(name, "x.adf") == 0);
    CHECK(disk_browser_split_leaf("root.dms", dir, name));
    CHECK(std::strcmp(dir, "") == 0);
    CHECK(std::strcmp(name, "root.dms") == 0);
    CHECK(disk_browser_split_leaf("/x.adf", dir, name));
    CHECK(std::strcmp(dir, "") == 0);
    CHECK(std::strcmp(name, "x.adf") == 0);
    CHECK(!disk_browser_split_leaf("", dir, name));
    CHECK(!disk_browser_split_leaf("games/", dir, name));
    CHECK(std::strcmp(name, "") == 0);
}

void spots_disk_suffixes() {
    CHECK(disk_browser_detail::has_disk_suffix("disk.adf"));
    CHECK(disk_browser_detail::has_disk_suffix("DISK.ADF"));
    CHECK(disk_browser_detail::has_disk_suffix("disk.adz"));
    CHECK(disk_browser_detail::has_disk_suffix("DISK.ADZ"));
    CHECK(disk_browser_detail::has_disk_suffix("disk.dms"));
    CHECK(disk_browser_detail::has_disk_suffix(".adz"));
    CHECK(!disk_browser_detail::has_disk_suffix("disk.ad"));
    CHECK(!disk_browser_detail::has_disk_suffix("disk.adzz"));
    CHECK(!disk_browser_detail::has_disk_suffix("disk.adz.bak"));
    CHECK(!disk_browser_detail::has_disk_suffix("adz"));
    CHECK(!disk_browser_detail::has_disk_suffix("disk.txt"));
    CHECK(!disk_browser_detail::has_disk_suffix(""));
}

void spots_archive_suffixes() {
    CHECK(disk_browser_detail::has_archive_suffix("a.lha"));
    CHECK(disk_browser_detail::has_archive_suffix("A.LHA"));
    CHECK(disk_browser_detail::has_archive_suffix("a.lzh"));
    CHECK(disk_browser_detail::has_archive_suffix("a.LzX"));
    CHECK(disk_browser_detail::has_archive_suffix(".lzx"));
    CHECK(!disk_browser_detail::has_archive_suffix("a.lz"));
    CHECK(!disk_browser_detail::has_archive_suffix("a.lhaa"));
    CHECK(!disk_browser_detail::has_archive_suffix("a.lha.bak"));
    CHECK(!disk_browser_detail::has_archive_suffix("lha"));
    CHECK(!disk_browser_detail::has_archive_suffix("a.adf"));
    CHECK(!disk_browser_detail::has_archive_suffix(""));
    CHECK(disk_browser_detail::has_archive_suffix(u"Demo (1994).LHA"));
    CHECK(disk_browser_detail::has_archive_suffix(u"x.lzx"));
    CHECK(!disk_browser_detail::has_archive_suffix(u"x.l\u00e4x"));
    CHECK(!disk_browser_detail::has_archive_suffix(u"x.adf"));
}

void lists_archives_of_any_size_beside_the_directories() {
    const std::string volume = make_fat_volume("fatarch.img", 40, 1);
    run("mmd -i " + volume + " ::/Demos ::/Empty");
    put_file(volume, "Demos/Nexus.lha", pattern(100, 1));
    put_file(volume, "Demos/Pack.LZX", pattern(5, 2));
    put_file(volume, "Demos/Old.lzh", {});
    put_file(volume, "Demos/Disk.adf", pattern(100, 3));
    put_file(volume, "Demos/Notes.txt", pattern(10, 4));
    put_file(volume, "Big.lha", pattern(kBootFileMaxBytes + 1, 5));
    put_file(volume, "Game.adf", pattern(50, 6));
    FatDisk disk{volume};
    Fat32Reader reader;
    mount_fat(disk, reader);

    MonitorListing listing;
    CHECK_EQ(disk_browser_list_fat_directory(reader, "", listing, MonitorFilter::Archives),
             FatDirStatus::Ok);
    CHECK(names(listing) == expected({"Demos", "Empty", "Big.lha"}));
    CHECK_EQ(disk_browser_list_fat_directory(reader, "Demos", listing, MonitorFilter::Archives),
             FatDirStatus::Ok);
    CHECK(names(listing) == expected({"Nexus.lha", "Old.lzh", "Pack.LZX"}));
    // The floppy filter is as before.
    CHECK_EQ(disk_browser_list_fat_directory(reader, "Demos", listing), FatDirStatus::Ok);
    CHECK(names(listing) == expected({"Disk.adf"}));

    Fat32File file;
    CHECK(disk_browser_find_fat_file(reader, "Demos", "Nexus.lha", file, MonitorFilter::Archives));
    CHECK_EQ(file.size, 100u);
    CHECK(disk_browser_find_fat_file(reader, "demos", "pack.lzx", file, MonitorFilter::Archives));
    CHECK_EQ(file.size, 5u);
    CHECK(!disk_browser_find_fat_file(reader, "Demos", "Disk.adf", file, MonitorFilter::Archives));
    CHECK(!disk_browser_find_fat_file(reader, "Demos", "Nexus.lha", file));
}

void refuses_the_settings_file() {
    CHECK(disk_browser_refuses("HOMBRE.CFG"));
    CHECK(disk_browser_refuses("hombre.cfg"));
    CHECK(disk_browser_refuses("Hombre.Cfg"));
    CHECK(!disk_browser_refuses("HOMBRE.CF"));
    CHECK(!disk_browser_refuses("HOMBRE.CFG.adf"));
    CHECK(!disk_browser_refuses("game.adf"));

    const std::string volume = make_fat_volume("fatsettings.img", 40, 1);
    put_file(volume, "HOMBRE.CFG", pattern(16384, 31));
    put_file(volume, "Game.adf", pattern(100, 32));
    FatDisk disk{volume};
    Fat32Reader reader;
    mount_fat(disk, reader);
    MonitorListing listing;
    CHECK_EQ(disk_browser_list_fat_directory(reader, "", listing), FatDirStatus::Ok);
    CHECK(names(listing) == expected({"Game.adf"}));
    Fat32File file;
    CHECK(disk_browser_find_fat_file(reader, "", "Game.adf", file));
    CHECK(!disk_browser_find_fat_file(reader, "", "HOMBRE.CFG", file));
    CHECK(!disk_browser_find_fat_file(reader, "", "hombre.cfg", file));
}

}

int main() {
    char dir[] = "/tmp/hombre-disk-browser-XXXXXX";
    if (mkdtemp(dir) == nullptr) {
        return 1;
    }
    scratch = dir;
    spots_disk_suffixes();
    spots_archive_suffixes();
    lists_archives_of_any_size_beside_the_directories();
    lists_archives_on_an_amiga_volume();
    lists_directories_first_then_names();
    lists_one_directory();
    reports_errors();
    reports_an_unreadable_directory();
    marks_a_listing_it_cannot_hold_whole();
    lists_partitions_as_directories();
    lists_boot_before_the_partitions();
    lists_boot_files_sorted();
    finds_boot_files_without_case();
    splits_paths();
    splits_a_path_into_directory_and_name();
    refuses_the_settings_file();
    lists_fat_directories_first_then_names();
    lists_fat16_directories_and_files();
    makes_fat_names_unique_after_the_browser_cut();
    reports_fat_listing_errors();
    marks_a_fat_listing_it_cannot_hold_whole();
    opens_fat_drawers_by_their_shown_names();
    makes_fat_display_names();
    run("rm -f " + scratch + "/*.img " + scratch + "/payload && rmdir " + scratch);
    return check::finish("test_disk_browser");
}
