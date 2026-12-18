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


// The volumes are made by mtools (mformat, mcopy, mdel, mmd), as
// tools/make_image.sh makes the boot image's ESP.

#include "check.hpp"
#include "fat32_reader.hpp"

#include <algorithm>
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

// The disk image is read where it lies, so large sparse images cost
// nothing. `unit` is the size of the logical sector the reader asks for.
struct Disk {
    std::string path;
    u32 reads = 0;
    u32 sectors = 0;
    u32 fail_after = ~0u;
    u32 unit = 512;

    static bool read(void* ctx, u64 lba, u32 count, void* dest) {
        Disk* disk = static_cast<Disk*>(ctx);
        if (disk->reads++ >= disk->fail_after) {
            return false;
        }
        FILE* f = std::fopen(disk->path.c_str(), "rb");
        CHECK(f != nullptr);
        const bool ok = std::fseek(f, static_cast<long>(lba * disk->unit), SEEK_SET) == 0 &&
                        std::fread(dest, disk->unit, count, f) == count;
        std::fclose(f);
        disk->sectors += count;
        return ok;
    }

    void poke(u64 at, const std::vector<u8>& bytes) {
        FILE* f = std::fopen(path.c_str(), "r+b");
        CHECK(f != nullptr);
        CHECK(std::fseek(f, static_cast<long>(at), SEEK_SET) == 0);
        CHECK_EQ(std::fwrite(bytes.data(), 1, bytes.size(), f), bytes.size());
        std::fclose(f);
    }

    std::vector<u8> peek(u64 at, u32 bytes) {
        std::vector<u8> out(bytes);
        FILE* f = std::fopen(path.c_str(), "rb");
        CHECK(f != nullptr);
        CHECK(std::fseek(f, static_cast<long>(at), SEEK_SET) == 0);
        CHECK_EQ(std::fread(out.data(), 1, bytes, f), bytes);
        std::fclose(f);
        return out;
    }

    Fat32Device device() { return Fat32Device{&Disk::read, this}; }
};

// A FAT32 volume of `mib` MiB at sector `offset` of its disk image, with
// `cluster` sectors per cluster and an optional volume label and serial.
std::string make_volume(const char* name, u32 mib, u32 offset, u32 cluster,
                        const char* label = "", const char* serial = "") {
    const std::string image = scratch + "/" + name;
    run("rm -f " + image + " && truncate -s " + std::to_string(mib + 1) + "M " + image);
    const std::string at = image + "@@" + std::to_string(offset * 512);
    std::string command = "mformat -i " + at + " -F -c " + std::to_string(cluster) + " -T " +
                          std::to_string(mib * 2048);
    if (label[0] != '\0') {
        command += " -v ";
        command += label;
    }
    if (serial[0] != '\0') {
        command += " -N ";
        command += serial;
    }
    run(command + " ::");
    return at;
}

// A FAT16 volume of `mib` MiB at the start of its disk image; the cluster
// count keeps it FAT16 whatever mtools' size defaults would choose.
std::string make_fat16_volume(const char* name, u32 mib, u32 cluster, const char* label = "",
                              const char* serial = "") {
    const std::string image = scratch + "/" + name;
    run("rm -f " + image + " && truncate -s " + std::to_string(mib) + "M " + image);
    std::string command = "mformat -i " + image + " -c " + std::to_string(cluster) + " -T " +
                          std::to_string(mib * 2048);
    if (label[0] != '\0') {
        command += " -v ";
        command += label;
    }
    if (serial[0] != '\0') {
        command += " -N ";
        command += serial;
    }
    run(command + " ::");
    return image;
}

void put_file(const std::string& volume, const std::string& name, const std::vector<u8>& data) {
    const std::string host = scratch + "/payload";
    save(host, data);
    run("mcopy -o -i " + volume + " " + host + " \"::/" + name + "\"");
}

std::vector<u8> read_back(Disk& disk, u64 offset, const char* name, Fat32Error& error) {
    Fat32Reader reader;
    error = reader.mount(disk.device(), offset, 512);
    if (error != Fat32Error::Ok) {
        return {};
    }
    Fat32File file;
    error = reader.find_in_root(name, file);
    if (error != Fat32Error::Ok) {
        return {};
    }
    std::vector<u8> data(file.size);
    error = reader.read_file(file, data.data(), file.size);
    return data;
}

u32 u16_at(const std::vector<u8>& bytes, u32 at) {
    return static_cast<u32>(bytes[at] | bytes[at + 1] << 8);
}

u32 u32_at(const std::vector<u8>& bytes, u32 at) {
    return static_cast<u32>(bytes[at]) | static_cast<u32>(bytes[at + 1]) << 8 |
           static_cast<u32>(bytes[at + 2]) << 16 | static_cast<u32>(bytes[at + 3]) << 24;
}

// Where the root directory's first cluster lies in the image.
u64 root_directory_offset(Disk& disk) {
    const std::vector<u8> bpb = disk.peek(0, 64);
    const u32 reserved = u16_at(bpb, 14);
    const u32 fats = bpb[16];
    const u32 fat_size = u32_at(bpb, 36);
    const u32 root_cluster = u32_at(bpb, 44);
    const u32 sectors_per_cluster = bpb[13];
    const u64 data_start = u64{reserved} + u64{fats} * fat_size;
    return (data_start + u64{root_cluster - 2} * sectors_per_cluster) * 512;
}

void collect_name(void* ctx, const char16_t* name, const Fat32File&) {
    auto& names = *static_cast<std::vector<std::string>*>(ctx);
    std::string text;
    for (u32 i = 0; name[i] != u'\0'; ++i) {
        text.push_back(name[i] <= 0x7F ? static_cast<char>(name[i]) : '?');
    }
    names.push_back(text);
}

std::vector<std::string> list_root_names(Fat32Reader& reader) {
    std::vector<std::string> names;
    CHECK_EQ(reader.list_root(&collect_name, &names), Fat32Error::Ok);
    return names;
}

bool contains(const std::vector<std::string>& names, const std::string& name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

std::string text_of(const char16_t* name) {
    std::string text;
    for (u32 i = 0; name[i] != u'\0'; ++i) {
        text.push_back(name[i] <= 0x7F ? static_cast<char>(name[i]) : '?');
    }
    return text;
}

struct ListedEntry {
    std::string name;
    bool is_dir;
};

void collect_entry(void* ctx, const char16_t* name, const Fat32File& file) {
    auto& entries = *static_cast<std::vector<ListedEntry>*>(ctx);
    entries.push_back({text_of(name), (file.attributes & 0x10) != 0});
}

void count_entry(void* ctx, const char16_t*, const Fat32File&) {
    ++*static_cast<u32*>(ctx);
}

std::vector<ListedEntry> list_dir_entries(Fat32Reader& reader, const Fat32File& dir) {
    std::vector<ListedEntry> entries;
    CHECK_EQ(reader.list_dir(dir, &collect_entry, &entries), Fat32Error::Ok);
    return entries;
}

bool contains_entry(const std::vector<ListedEntry>& entries, const std::string& name,
                    bool is_dir) {
    return std::find_if(entries.begin(), entries.end(), [&](const ListedEntry& entry) {
               return entry.name == name && entry.is_dir == is_dir;
           }) != entries.end();
}

Fat32File find_path_ok(Fat32Reader& reader, const char* path) {
    Fat32File file;
    CHECK_EQ(reader.find_path(path, file), Fat32Error::Ok);
    return file;
}

std::vector<u8> slice(const std::vector<u8>& data, u32 offset, u32 length) {
    return std::vector<u8>(data.begin() + offset, data.begin() + offset + length);
}

// Reads a range and hands the bytes back, with what read_at counted as read.
std::vector<u8> read_range(Fat32Reader& reader, const Fat32File& file, u32 offset, u32 length,
                           u32& got, Fat32Error& error) {
    std::vector<u8> out(length);
    error = reader.read_at(file, offset, out.data(), length, got);
    return out;
}

void reads_a_file_at_a_partition_offset() {
    const std::string volume = make_volume("offset.img", 40, 2048, 1);
    const std::vector<u8> kernel = pattern(300000, 1);
    put_file(volume, "KERNEL.ELF", kernel);
    Disk disk{scratch + "/offset.img"};
    Fat32Error error;
    CHECK(read_back(disk, 2048, "KERNEL.ELF", error) == kernel);
    CHECK_EQ(error, Fat32Error::Ok);
    // Names match whatever their case.
    CHECK(read_back(disk, 2048, "kernel.elf", error) == kernel);
}

void reports_the_entrys_write_date_and_time() {
    const std::string volume = make_volume("dates.img", 40, 2048, 1);
    const std::string host = scratch + "/payload";
    save(host, pattern(100, 3));
    run("TZ=UTC touch -d '2021-03-04 05:06:08' " + host);
    run("TZ=UTC mcopy -m -i " + volume + " " + host + " ::/DATED.BIN");
    Disk disk{scratch + "/dates.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 2048, 512), Fat32Error::Ok);
    Fat32File file;
    CHECK_EQ(reader.find_in_root("DATED.BIN", file), Fat32Error::Ok);
    CHECK_EQ(file.write_date, (2021 - 1980) << 9 | 3 << 5 | 4);
    CHECK_EQ(file.write_time, 5 << 11 | 6 << 5 | 8 / 2);
    // A file found along a path carries them too.
    Fat32File by_path;
    CHECK_EQ(reader.find_path("/dated.bin", by_path), Fat32Error::Ok);
    CHECK_EQ(by_path.write_date, file.write_date);
    CHECK_EQ(by_path.write_time, file.write_time);
}

void reads_contiguous_clusters_in_few_requests() {
    const std::string volume = make_volume("runs.img", 300, 0, 8);
    const std::vector<u8> kernel = pattern(2 * 1024 * 1024 + 77, 2);
    put_file(volume, "KERNEL.ELF", kernel);
    Disk disk{scratch + "/runs.img"};
    Fat32Error error;
    CHECK(read_back(disk, 0, "KERNEL.ELF", error) == kernel);
    CHECK_EQ(error, Fat32Error::Ok);
    // A file in one run needs a handful of reads, not one per cluster.
    CHECK(disk.reads < 40);
}

void follows_a_fragmented_chain() {
    const std::string volume = make_volume("frag.img", 40, 0, 1);
    // Small files with gaps between them make a later large file wrap
    // around them.
    for (int i = 0; i < 12; ++i) {
        put_file(volume, "F" + std::to_string(i) + ".BIN", pattern(3000, 100 + i));
    }
    for (int i = 0; i < 12; i += 2) {
        run("mdel -i " + volume + " ::/F" + std::to_string(i) + ".BIN");
    }
    const std::vector<u8> big = pattern(200000, 3);
    put_file(volume, "BIG.BIN", big);
    Disk disk{scratch + "/frag.img"};
    Fat32Error error;
    CHECK(read_back(disk, 0, "BIG.BIN", error) == big);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK(read_back(disk, 0, "F3.BIN", error) == pattern(3000, 103));
    CHECK_EQ(read_back(disk, 0, "F2.BIN", error).size(), 0u);
    CHECK_EQ(error, Fat32Error::NotFound);
}

void finds_names_past_long_names_and_a_full_first_cluster() {
    const std::string volume = make_volume("names.img", 40, 0, 1);
    run("mmd -i " + volume + " ::/EFI ::/EFI/BOOT");
    // Long names take several entries each; 40 of them fill more than one
    // 512 byte cluster of the root directory.
    for (int i = 0; i < 40; ++i) {
        put_file(volume, "a rather long file name number " + std::to_string(i) + ".txt",
                 pattern(10, i));
    }
    const std::vector<u8> kernel = pattern(5000, 4);
    put_file(volume, "KERNEL.ELF", kernel);
    put_file(volume, "EMPTY.TXT", {});
    Disk disk{scratch + "/names.img"};
    Fat32Error error;
    CHECK(read_back(disk, 0, "KERNEL.ELF", error) == kernel);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK_EQ(read_back(disk, 0, "EMPTY.TXT", error).size(), 0u);
    CHECK_EQ(error, Fat32Error::Ok);
    read_back(disk, 0, "EFI", error);
    CHECK_EQ(error, Fat32Error::IsDirectory);
    read_back(disk, 0, "MISSING.ELF", error);
    CHECK_EQ(error, Fat32Error::NotFound);
    read_back(disk, 0, "TOOLONGNAME.ELF", error);
    CHECK_EQ(error, Fat32Error::NotFound);
}

void mounts_fat16_and_refuses_fat12() {
    // The FAT type follows the cluster count: 32 MiB with four sectors per
    // cluster is FAT16, and a floppy's count is FAT12.
    const std::string volume = make_fat16_volume("fat16.img", 32, 4, "TESTVOL");
    const std::vector<u8> kernel = pattern(200000, 15);
    put_file(volume, "KERNEL.ELF", kernel);
    Disk fat16{volume};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(fat16.device(), 0, 512), Fat32Error::Ok);
    Fat32File file;
    CHECK_EQ(reader.find_in_root("kernel.elf", file), Fat32Error::Ok);
    std::vector<u8> data(file.size);
    CHECK_EQ(reader.read_file(file, data.data(), file.size), Fat32Error::Ok);
    CHECK(data == kernel);

    const std::string fat12 = scratch + "/fat12.img";
    run("rm -f " + fat12 + " && truncate -s 1474560 " + fat12);
    run("mformat -i " + fat12 + " -f 1440 ::");
    Disk floppy{fat12};
    CHECK_EQ(reader.mount(floppy.device(), 0, 512), Fat32Error::NotFat32);

    run("rm -f " + scratch + "/blank.img && truncate -s 1M " + scratch + "/blank.img");
    Disk blank{scratch + "/blank.img"};
    CHECK_EQ(reader.mount(blank.device(), 0, 512), Fat32Error::NoSignature);

    make_volume("geometry.img", 40, 0, 1);
    Disk disk{scratch + "/geometry.img"};
    CHECK_EQ(reader.mount(disk.device(), 0, 4096), Fat32Error::BadGeometry);
    CHECK_EQ(reader.mount(disk.device(), 0, 500), Fat32Error::BadGeometry);
    disk.poke(13, {3});  // sectors per cluster not a power of two
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::BadGeometry);
    disk.poke(13, {1});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    // A FAT too short for the clusters the volume claims.
    disk.poke(36, {1, 0, 0, 0});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::BadGeometry);

    Disk failing{scratch + "/geometry.img"};
    failing.fail_after = 0;
    CHECK_EQ(reader.mount(failing.device(), 0, 512), Fat32Error::ReadFailed);
}

// A volume laid out for FAT32 is FAT32 even with fewer clusters than the
// count rule asks for: mtools only writes it larger, so the total is cut
// down afterwards. Without the FAT32 extended boot signature the count
// rule decides, and FAT16 needs a fixed root directory.
void mounts_a_small_fat32_volume() {
    const std::string volume = make_volume("smallfat32.img", 40, 0, 1);
    const std::vector<u8> kernel = pattern(20000, 16);
    put_file(volume, "KERNEL.ELF", kernel);
    Disk disk{scratch + "/smallfat32.img"};
    const std::vector<u8> bpb = disk.peek(0, 64);
    const u32 reserved = bpb[14] | (bpb[15] << 8);
    const u32 fats = bpb[16];
    const u32 fat_size = bpb[36] | (bpb[37] << 8) | (bpb[38] << 16) | (bpb[39] << 24);
    const u32 total = reserved + fats * fat_size + 40000;
    disk.poke(32, {static_cast<u8>(total), static_cast<u8>(total >> 8),
                   static_cast<u8>(total >> 16), static_cast<u8>(total >> 24)});
    CHECK_EQ(disk.peek(66, 1)[0], 0x29);
    Fat32Error error;
    CHECK(read_back(disk, 0, "KERNEL.ELF", error) == kernel);
    CHECK_EQ(error, Fat32Error::Ok);

    disk.poke(66, {0});
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::NotFat32);
}

void stops_at_a_broken_chain() {
    const std::string volume = make_volume("loop.img", 40, 0, 1);
    const std::vector<u8> data = pattern(4000, 5);
    put_file(volume, "LOOP.BIN", data);
    Disk disk{scratch + "/loop.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    Fat32File file;
    CHECK_EQ(reader.find_in_root("LOOP.BIN", file), Fat32Error::Ok);
    std::vector<u8> out(file.size);

    // The FAT starts after the reserved sectors. A first cluster that
    // points at itself cannot be told from a chain: the read stops at the
    // file's size, inside its buffer.
    const std::vector<u8> bpb = disk.peek(14, 2);
    const u64 reserved = static_cast<u64>(bpb[0] | bpb[1] << 8);
    const u64 entry = reserved * 512 + u64{file.first_cluster} * 4;
    const std::vector<u8> saved = disk.peek(entry, 4);
    const u32 self = file.first_cluster;
    disk.poke(entry, {static_cast<u8>(self), static_cast<u8>(self >> 8),
                      static_cast<u8>(self >> 16), static_cast<u8>(self >> 24)});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(reader.read_file(file, out.data(), file.size), Fat32Error::Ok);

    // A chain that never ends stops at the cluster bound, not when the file
    // claims to be larger than it is.
    Fat32File huge = file;
    huge.size = 0xFFFFFF00u;
    u32 cycle_got = 0;
    CHECK_EQ(reader.read_at(huge, 0xFFFF0000u, out.data(), 16, cycle_got), Fat32Error::BadChain);
    CHECK_EQ(cycle_got, 0u);

    // A free cluster in the chain, for a whole read and for a range.
    disk.poke(entry, {0, 0, 0, 0});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(reader.read_file(file, out.data(), file.size), Fat32Error::BadChain);
    u32 got = 99;
    CHECK_EQ(reader.read_at(file, 512, out.data(), 16, got), Fat32Error::BadChain);
    CHECK_EQ(got, 0u);

    // A chain that ends before the file does.
    disk.poke(entry, {0xFF, 0xFF, 0xFF, 0x0F});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(reader.read_file(file, out.data(), file.size), Fat32Error::BadChain);
    CHECK_EQ(reader.read_at(file, 512, out.data(), 16, got), Fat32Error::BadChain);

    // A chain that leaves the volume.
    disk.poke(entry, {0xFF, 0xFF, 0xFF, 0x0E});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(reader.read_file(file, out.data(), file.size), Fat32Error::BadChain);
    CHECK_EQ(reader.read_at(file, 512, out.data(), 16, got), Fat32Error::BadChain);

    disk.poke(entry, saved);
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(reader.read_file(file, out.data(), file.size - 1), Fat32Error::TooLarge);
    CHECK_EQ(reader.read_file(file, out.data(), file.size), Fat32Error::Ok);
    CHECK(out == data);
}

void lists_long_names_but_not_directories_labels_or_deleted_files() {
    const std::string volume = make_volume("list.img", 40, 0, 1, "TESTVOL");
    run("mmd -i " + volume + " ::/DIR");
    put_file(volume, "a long disk name.adf", pattern(100, 6));
    put_file(volume, "lower disk.adf", pattern(50, 7));
    put_file(volume, "GONE.DMS", pattern(10, 8));
    run("mdel -i " + volume + " ::/GONE.DMS");
    Disk disk{scratch + "/list.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    const std::vector<std::string> names = list_root_names(reader);
    CHECK_EQ(names.size(), 2u);
    CHECK(contains(names, "a long disk name.adf"));
    CHECK(contains(names, "lower disk.adf"));
    CHECK(!contains(names, "DIR"));
    CHECK(!contains(names, "GONE.DMS"));
    CHECK(!contains(names, "TESTVOL"));

    // The directory listing has the directory as well, but no label, no
    // deleted file and no dot entries.
    const std::vector<ListedEntry> entries = list_dir_entries(reader, find_path_ok(reader, ""));
    CHECK(contains_entry(entries, "DIR", true));
    CHECK(contains_entry(entries, "a long disk name.adf", false));
    CHECK(contains_entry(entries, "lower disk.adf", false));
    CHECK(!contains_entry(entries, "GONE.DMS", false));
    CHECK(!contains_entry(entries, "TESTVOL", false));
    CHECK(!contains_entry(entries, ".", true));
    CHECK(!contains_entry(entries, "..", true));
}

// The 8.3 name of a short directory entry, with its dot.
std::string short_text_of(const u8* entry) {
    std::string text;
    u32 base = 8;
    while (base > 0 && entry[base - 1] == ' ') {
        --base;
    }
    u32 extension = 3;
    while (extension > 0 && entry[8 + extension - 1] == ' ') {
        --extension;
    }
    for (u32 i = 0; i < base; ++i) {
        text.push_back(static_cast<char>(entry[i]));
    }
    if (extension > 0) {
        text.push_back('.');
        for (u32 i = 0; i < extension; ++i) {
            text.push_back(static_cast<char>(entry[8 + i]));
        }
    }
    return text;
}

void walks_fat16_directories_and_names() {
    const std::string volume = make_fat16_volume("fat16dirs.img", 32, 4);
    run("mmd -i " + volume + " ::/DISKS ::/DISKS/GAMES");
    put_file(volume, "TOP.ADF", pattern(1000, 21));
    put_file(volume, "DISKS/one disk.adf", pattern(2000, 22));
    put_file(volume, "DISKS/GAMES/deep game.dms", pattern(3000, 23));
    Disk disk{volume};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);

    // The root listing has the files only; the directory listing has the
    // directory as well.
    const std::vector<std::string> root_names = list_root_names(reader);
    CHECK(contains(root_names, "TOP.ADF"));
    CHECK(!contains(root_names, "DISKS"));
    const Fat32File root = find_path_ok(reader, "");
    CHECK_EQ(root.first_cluster, 0u);
    CHECK_EQ(root.attributes, 0x10);
    const std::vector<ListedEntry> entries = list_dir_entries(reader, root);
    CHECK(contains_entry(entries, "DISKS", true));
    CHECK(contains_entry(entries, "TOP.ADF", false));
    CHECK(!contains_entry(entries, ".", true));
    CHECK(!contains_entry(entries, "..", true));

    // Paths go through long names, without regard to case.
    const Fat32File games = find_path_ok(reader, "/disks/games");
    CHECK((games.attributes & 0x10) != 0);
    const std::vector<ListedEntry> games_entries = list_dir_entries(reader, games);
    CHECK(contains_entry(games_entries, "deep game.dms", false));
    const Fat32File deep = find_path_ok(reader, "DISKS/GAMES/deep game.dms");
    CHECK_EQ(deep.size, 3000u);
    std::vector<u8> data(deep.size);
    CHECK_EQ(reader.read_file(deep, data.data(), deep.size), Fat32Error::Ok);
    CHECK(data == pattern(3000, 23));

    Fat32File file;
    CHECK_EQ(reader.find_path("TOP.ADF/x", file), Fat32Error::NotFound);
    CHECK_EQ(reader.find_path("DISKS/MISSING", file), Fat32Error::NotFound);
    CHECK_EQ(reader.find_path("MISSING", file), Fat32Error::NotFound);
    CHECK_EQ(reader.find_in_root("DISKS", file), Fat32Error::IsDirectory);
}

// mtools, as Windows NT does, keeps a name of one case that fits 8.3 as a
// short entry alone and marks its lower case parts in byte 12.
void shows_lower_case_short_names_as_saved() {
    const std::string volume = make_fat16_volume("fat16case.img", 32, 4);
    run("mmd -i " + volume + " ::/games ::/LOUD");
    put_file(volume, "games/disk.adf", pattern(100, 31));
    put_file(volume, "MIXED.adf", pattern(100, 32));
    Disk disk{volume};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    const std::vector<ListedEntry> entries = list_dir_entries(reader, find_path_ok(reader, ""));
    CHECK(contains_entry(entries, "games", true));
    CHECK(contains_entry(entries, "LOUD", true));
    CHECK(contains_entry(entries, "MIXED.adf", false));
    const Fat32File games = find_path_ok(reader, "GAMES");
    CHECK(contains_entry(list_dir_entries(reader, games), "disk.adf", false));
    CHECK_EQ(find_path_ok(reader, "Games/DISK.ADF").size, 100u);
}

void finds_short_names_after_long_names() {
    const std::string volume = make_volume("aliases.img", 40, 0, 1);
    put_file(volume, "a long disk name.adf", pattern(1500, 24));
    Disk disk{scratch + "/aliases.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    const Fat32File by_long = find_path_ok(reader, "A LONG DISK NAME.ADF");
    CHECK_EQ(by_long.size, 1500u);

    // The short entry that follows the long name entries aliases the same
    // file.
    const std::vector<u8> entries = disk.peek(root_directory_offset(disk), 512);
    std::string alias;
    bool in_long_name = false;
    for (u32 at = 0; at + 32 <= entries.size(); at += 32) {
        const u8 attributes = entries[at + 11];
        if ((attributes & 0x0F) == 0x0F) {
            in_long_name = true;
        } else if (in_long_name) {
            alias = short_text_of(&entries[at]);
            break;
        }
    }
    CHECK(!alias.empty());
    const Fat32File by_short = find_path_ok(reader, alias.c_str());
    CHECK_EQ(by_short.first_cluster, by_long.first_cluster);
    CHECK_EQ(by_short.size, by_long.size);
    CHECK_EQ(by_short.attributes, by_long.attributes);
}

void finds_paths_through_fat32_directories() {
    const std::string volume = make_volume("paths.img", 40, 0, 1);
    run("mmd -i " + volume + " ::/EFI ::/EFI/BOOT");
    const std::vector<u8> boot = pattern(700, 45);
    put_file(volume, "EFI/BOOT/BOOTX64.EFI", boot);
    Disk disk{scratch + "/paths.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);

    const Fat32File file = find_path_ok(reader, "/efi/boot/bootx64.efi");
    CHECK_EQ(file.size, 700u);
    std::vector<u8> data(file.size);
    CHECK_EQ(reader.read_file(file, data.data(), file.size), Fat32Error::Ok);
    CHECK(data == boot);

    const Fat32File efi = find_path_ok(reader, "EFI/");
    CHECK((efi.attributes & 0x10) != 0);
    const std::vector<ListedEntry> entries = list_dir_entries(reader, efi);
    CHECK(contains_entry(entries, "BOOT", true));

    Fat32File missing;
    CHECK_EQ(reader.find_path("EFI/NOPE", missing), Fat32Error::NotFound);
    CHECK_EQ(reader.find_path("EFI/BOOT/BOOTX64.EFI/extra", missing), Fat32Error::NotFound);
}

void reads_ranges_within_and_across_clusters() {
    const std::string volume = make_volume("ranges.img", 40, 0, 1);
    const std::vector<u8> data = pattern(10000, 25);
    put_file(volume, "RANGE.BIN", data);
    Disk disk{scratch + "/ranges.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    Fat32File file;
    CHECK_EQ(reader.find_in_root("RANGE.BIN", file), Fat32Error::Ok);

    u32 got = 0;
    Fat32Error error;
    std::vector<u8> out = read_range(reader, file, 0, 100, got, error);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK_EQ(got, 100u);
    CHECK(out == slice(data, 0, 100));

    // A range that crosses a cluster boundary, and one that crosses several.
    out = read_range(reader, file, 500, 100, got, error);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK_EQ(got, 100u);
    CHECK(out == slice(data, 500, 100));
    out = read_range(reader, file, 700, 3000, got, error);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK_EQ(got, 3000u);
    CHECK(out == slice(data, 700, 3000));

    // A range past the end stops at the file's size; one at the end is empty.
    out = read_range(reader, file, 9990, 100, got, error);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK_EQ(got, 10u);
    out.resize(got);
    CHECK(out == slice(data, 9990, 10));
    got = 99;
    out = read_range(reader, file, 10000, 16, got, error);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK_EQ(got, 0u);
    out = read_range(reader, file, 0, 0, got, error);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK_EQ(got, 0u);

    // Reading on in odd steps, as a browser plays an image, gives the file.
    std::vector<u8> whole;
    for (u32 offset = 0; offset < data.size();) {
        const u32 length = std::min<u32>(731, static_cast<u32>(data.size()) - offset);
        out = read_range(reader, file, offset, length, got, error);
        CHECK_EQ(error, Fat32Error::Ok);
        CHECK_EQ(got, length);
        whole.insert(whole.end(), out.begin(), out.begin() + got);
        offset += got;
    }
    CHECK(whole == data);

    // A whole read that lies in one run of clusters needs but a few reads.
    const u32 before = disk.reads;
    out = read_range(reader, file, 0, file.size, got, error);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK_EQ(got, file.size);
    CHECK(out == data);
    CHECK(disk.reads - before < 10u);
}

void reads_ranges_on_fat16() {
    const std::string volume = make_fat16_volume("fat16range.img", 32, 4);
    const std::vector<u8> data = pattern(5000, 26);
    put_file(volume, "RANGE.BIN", data);
    Disk disk{volume};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    Fat32File file;
    CHECK_EQ(reader.find_in_root("RANGE.BIN", file), Fat32Error::Ok);

    u32 got = 0;
    Fat32Error error;
    std::vector<u8> out = read_range(reader, file, 1500, 1000, got, error);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK_EQ(got, 1000u);
    CHECK(out == slice(data, 1500, 1000));
    out = read_range(reader, file, 4096, 2000, got, error);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK_EQ(got, 904u);
    out.resize(got);
    CHECK(out == slice(data, 4096, 904));
}

void reads_ranges_on_a_fragmented_chain() {
    const std::string volume = make_volume("fragrange.img", 40, 0, 1);
    for (int i = 0; i < 12; ++i) {
        put_file(volume, "F" + std::to_string(i) + ".BIN", pattern(3000, 100 + i));
    }
    for (int i = 0; i < 12; i += 2) {
        run("mdel -i " + volume + " ::/F" + std::to_string(i) + ".BIN");
    }
    const std::vector<u8> big = pattern(200000, 27);
    put_file(volume, "BIG.BIN", big);
    Disk disk{scratch + "/fragrange.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    Fat32File file;
    CHECK_EQ(reader.find_in_root("BIG.BIN", file), Fat32Error::Ok);

    u32 got = 0;
    Fat32Error error;
    const u32 offsets[] = {0, 5000, 65536, 100000, 199000};
    for (const u32 offset : offsets) {
        const u32 length = std::min<u32>(7000, file.size - offset);
        const std::vector<u8> out = read_range(reader, file, offset, length, got, error);
        CHECK_EQ(error, Fat32Error::Ok);
        CHECK_EQ(got, length);
        CHECK(out == slice(big, offset, length));
    }
}

void stops_at_a_broken_fat16_chain() {
    const std::string volume = make_fat16_volume("fat16loop.img", 32, 4);
    const std::vector<u8> data = pattern(3000, 28);
    put_file(volume, "LOOP.BIN", data);
    Disk disk{volume};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    Fat32File file;
    CHECK_EQ(reader.find_in_root("LOOP.BIN", file), Fat32Error::Ok);
    std::vector<u8> out(file.size);

    const std::vector<u8> bpb = disk.peek(0, 32);
    const u32 reserved = u16_at(bpb, 14);
    const u32 cluster_bytes = bpb[13] * 512;
    const u64 fat = u64{reserved} * 512;
    const u64 entry = fat + u64{file.first_cluster} * 2;
    const std::vector<u8> saved = disk.peek(entry, 2);
    u32 got = 0;

    // A free cluster where the file starts.
    disk.poke(entry, {0, 0});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(reader.read_file(file, out.data(), file.size), Fat32Error::BadChain);
    CHECK_EQ(reader.read_at(file, 0, out.data(), 16, got), Fat32Error::BadChain);

    // A chain that ends before the file does.
    disk.poke(entry, {0xFF, 0xFF});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(reader.read_file(file, out.data(), file.size), Fat32Error::BadChain);
    CHECK_EQ(reader.read_at(file, cluster_bytes, out.data(), 16, got), Fat32Error::BadChain);

    disk.poke(entry, saved);
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(reader.read_file(file, out.data(), file.size), Fat32Error::Ok);
    CHECK(out == data);
}

void ends_a_directory_loop_through_cluster_pointers() {
    const std::string volume = make_fat16_volume("dirloop.img", 32, 4);
    run("mmd -i " + volume + " ::/SUB");
    for (u32 i = 0; i < 10; ++i) {
        put_file(volume, "SUB/F" + std::to_string(i) + ".TXT", pattern(10, 30 + i));
    }
    Disk disk{volume};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    Fat32File sub = find_path_ok(reader, "SUB");

    const std::vector<u8> bpb = disk.peek(0, 64);
    const u32 reserved = u16_at(bpb, 14);
    const u32 fats = bpb[16];
    const u32 fat_size = u16_at(bpb, 22);
    const u32 root_entries = u16_at(bpb, 17);
    const u32 sectors_per_cluster = bpb[13];
    const u64 data_start = u64{reserved} + u64{fats} * fat_size +
                           (u64{root_entries} * 32 + 511) / 512;
    const u32 cluster_bytes = sectors_per_cluster * 512;
    const u64 cluster_at =
        (data_start + u64{sub.first_cluster - 2} * sectors_per_cluster) * 512;
    // The unused entries become deleted ones, so the walk meets no
    // end-of-directory marker before the chain loops.
    std::vector<u8> entries = disk.peek(cluster_at, cluster_bytes);
    bool filled = true;
    for (u32 at = 0; at < cluster_bytes; at += 32) {
        if (entries[at] == 0x00) {
            entries[at] = 0xE5;
        }
        filled = filled && entries[at] != 0x00;
    }
    CHECK(filled);
    disk.poke(cluster_at, entries);

    const u64 fat = u64{reserved} * 512;
    const u64 entry = fat + u64{sub.first_cluster} * 2;
    const std::vector<u8> saved = disk.peek(entry, 2);
    disk.poke(entry, {static_cast<u8>(sub.first_cluster), static_cast<u8>(sub.first_cluster >> 8)});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    sub = find_path_ok(reader, "SUB");
    const u32 before = disk.reads;
    u32 visited = 0;
    CHECK_EQ(reader.list_dir(sub, &count_entry, &visited), Fat32Error::BadChain);
    CHECK(visited > 0u);
    CHECK(disk.reads - before < 200000u);
    disk.poke(entry, saved);
}

void mounts_a_device_with_4096_byte_sectors() {
    const std::string image = scratch + "/fat4k.img";
    run("rm -f " + image + " && truncate -s 64M " + image);
    // Not every mtools build makes a volume with 4096 byte sectors; without
    // one there is nothing to read.
    if (std::system(("mformat -i " + image + " -S 4096 -c 1 -T 16384 ::").c_str()) != 0) {
        std::printf("no 4096 byte sector volume from mformat, test skipped\n");
        return;
    }
    const std::vector<u8> kernel = pattern(12000, 44);
    put_file(image, "KERNEL.ELF", kernel);
    Disk disk{image};
    disk.unit = 4096;
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 4096), Fat32Error::Ok);
    Fat32File file;
    CHECK_EQ(reader.find_in_root("KERNEL.ELF", file), Fat32Error::Ok);
    std::vector<u8> data(file.size);
    CHECK_EQ(reader.read_file(file, data.data(), file.size), Fat32Error::Ok);
    CHECK(data == kernel);

    u32 got = 0;
    Fat32Error error;
    const std::vector<u8> out = read_range(reader, file, 4000, 2000, got, error);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK_EQ(got, 2000u);
    CHECK(out == slice(kernel, 4000, 2000));

    disk.unit = 512;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::BadGeometry);
}

void falls_back_to_the_short_name_when_the_long_names_checksum_is_bad() {
    const std::string volume = make_volume("badlfn.img", 40, 0, 1);
    put_file(volume, "fallback disk.adf", pattern(64, 9));
    Disk disk{scratch + "/badlfn.img"};
    const u64 root = root_directory_offset(disk);
    std::vector<u8> entries = disk.peek(root, 512);
    bool patched = false;
    for (u32 at = 0; at + 32 <= entries.size(); at += 32) {
        if ((entries[at + 11] & 0x0F) == 0x0F) {
            entries[at + 13] = static_cast<u8>(entries[at + 13] ^ 0xFF);
            patched = true;
        }
    }
    CHECK(patched);
    disk.poke(root, entries);

    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    const std::vector<std::string> names = list_root_names(reader);
    CHECK_EQ(names.size(), 1u);
    CHECK(!contains(names, "fallback disk.adf"));
    CHECK(names[0].size() >= 4u && names[0].size() <= 12u);
    CHECK(names[0].substr(names[0].size() - 4) == std::string(".ADF"));
}

void reads_the_volume_serial() {
    make_volume("serial32.img", 300, 0, 8, "", "1A2B3C4D");
    Disk disk32{scratch + "/serial32.img"};
    const std::vector<u8> boot32 = disk32.peek(0, 512);
    u32 serial = 0;
    CHECK(fat_boot_sector_serial(boot32.data(), serial));
    CHECK_EQ(serial, 0x1A2B3C4Du);
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk32.device(), 0, 512), Fat32Error::Ok);
    CHECK(reader.volume_serial(serial));
    CHECK_EQ(serial, 0x1A2B3C4Du);

    const std::string fat16 = make_fat16_volume("serial16.img", 32, 4, "", "1A2B3C4D");
    Disk disk16{scratch + "/serial16.img"};
    const std::vector<u8> boot16 = disk16.peek(0, 512);
    CHECK(fat_boot_sector_serial(boot16.data(), serial));
    CHECK_EQ(serial, 0x1A2B3C4Du);
    CHECK_EQ(reader.mount(disk16.device(), 0, 512), Fat32Error::Ok);
    CHECK(reader.volume_serial(serial));
    CHECK_EQ(serial, 0x1A2B3C4Du);

    std::vector<u8> no_signature = boot32;
    no_signature[510] = 0;
    CHECK(!fat_boot_sector_serial(no_signature.data(), serial));
}

void geometry_matches_the_layout() {
    make_volume("geometry32.img", 300, 0, 8);
    Disk disk32{scratch + "/geometry32.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk32.device(), 0, 512), Fat32Error::Ok);
    const FatGeometry g32 = reader.geometry();
    CHECK(!g32.fat16);
    CHECK_EQ(g32.sector_bytes, 512u);
    CHECK_EQ(g32.sectors_per_cluster, 8u);
    CHECK_EQ(g32.fats, 2u);
    CHECK_EQ(g32.root_cluster, 2u);
    CHECK_EQ(g32.data_start, g32.fat_start + g32.fats * g32.fat_size);
    CHECK_EQ(g32.fsinfo_sector, 1u);
    CHECK_EQ(g32.partition_lba, 0u);

    const std::string fat16 = make_fat16_volume("geometry16.img", 32, 4);
    Disk disk16{fat16};
    CHECK_EQ(reader.mount(disk16.device(), 0, 512), Fat32Error::Ok);
    const FatGeometry g16 = reader.geometry();
    CHECK(g16.fat16);
    CHECK(g16.root_entries != 0);
    CHECK_EQ(g16.root_start, g16.fat_start + g16.fats * g16.fat_size);
    CHECK_EQ(g16.data_start, g16.root_start + g16.root_sectors);
    CHECK_EQ(g16.fsinfo_sector, 0u);
}

void maps_file_offsets_to_sectors() {
    const std::string volume = make_volume("filesectors.img", 300, 0, 8);
    const std::vector<u8> data = pattern(3 * 4096, 46);
    put_file(volume, "RANGE.BIN", data);
    Disk disk{scratch + "/filesectors.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    Fat32File file;
    CHECK_EQ(reader.find_in_root("RANGE.BIN", file), Fat32Error::Ok);
    const u32 cluster_bytes = reader.cluster_bytes();
    CHECK_EQ(cluster_bytes, 4096u);
    CHECK_EQ(file.size, 3 * cluster_bytes);

    u64 lba = 0;
    const u32 offsets[] = {0, cluster_bytes, 2 * cluster_bytes + 512};
    for (const u32 offset : offsets) {
        CHECK_EQ(reader.file_sector(file, offset, lba), Fat32Error::Ok);
        CHECK(disk.peek(lba * 512, 512) == slice(data, offset - offset % 512, 512));
    }

    const FatGeometry geometry = reader.geometry();
    CHECK_EQ(reader.file_sector(file, 0, lba), Fat32Error::Ok);
    CHECK_EQ(lba, geometry.data_start +
                      u64{file.first_cluster - 2} * geometry.sectors_per_cluster);
    CHECK_EQ(reader.file_sector(file, 3 * cluster_bytes, lba), Fat32Error::NotFound);
}

void short_names() {
    char name[11];
    CHECK(fat_short_name("HOMBRE.CFG", name));
    CHECK(std::memcmp(name, "HOMBRE  CFG", 11) == 0);
    CHECK(fat_short_name("hombre.cfg", name));
    CHECK(std::memcmp(name, "HOMBRE  CFG", 11) == 0);
    CHECK(!fat_short_name("TOOLONGNAME.CFG", name));
    CHECK(!fat_short_name("A.TOOL", name));
    CHECK(!fat_short_name("", name));
    CHECK(!fat_short_name("A B.C", name));
}

}

int main() {
    char dir[] = "/tmp/hombre-fat32-XXXXXX";
    if (mkdtemp(dir) == nullptr) {
        return 1;
    }
    scratch = dir;
    reads_a_file_at_a_partition_offset();
    reports_the_entrys_write_date_and_time();
    reads_contiguous_clusters_in_few_requests();
    follows_a_fragmented_chain();
    finds_names_past_long_names_and_a_full_first_cluster();
    mounts_fat16_and_refuses_fat12();
    mounts_a_small_fat32_volume();
    stops_at_a_broken_chain();
    lists_long_names_but_not_directories_labels_or_deleted_files();
    falls_back_to_the_short_name_when_the_long_names_checksum_is_bad();
    shows_lower_case_short_names_as_saved();
    walks_fat16_directories_and_names();
    finds_short_names_after_long_names();
    finds_paths_through_fat32_directories();
    reads_ranges_within_and_across_clusters();
    reads_ranges_on_fat16();
    reads_ranges_on_a_fragmented_chain();
    stops_at_a_broken_fat16_chain();
    ends_a_directory_loop_through_cluster_pointers();
    mounts_a_device_with_4096_byte_sectors();
    reads_the_volume_serial();
    geometry_matches_the_layout();
    maps_file_offsets_to_sectors();
    short_names();
    run("rm -f " + scratch + "/*.img " + scratch + "/payload && rmdir " + scratch);
    return check::finish("test_fat32_reader");
}
