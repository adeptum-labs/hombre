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
// nothing.
struct Disk {
    std::string path;
    u32 reads = 0;
    u32 sectors = 0;
    u32 fail_after = ~0u;

    static bool read(void* ctx, u64 lba, u32 count, void* dest) {
        Disk* disk = static_cast<Disk*>(ctx);
        if (disk->reads++ >= disk->fail_after) {
            return false;
        }
        FILE* f = std::fopen(disk->path.c_str(), "rb");
        CHECK(f != nullptr);
        const bool ok = std::fseek(f, static_cast<long>(lba * 512), SEEK_SET) == 0 &&
                        std::fread(dest, 512, count, f) == count;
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
// `cluster` sectors per cluster and an optional volume label.
std::string make_volume(const char* name, u32 mib, u32 offset, u32 cluster,
                        const char* label = "") {
    const std::string image = scratch + "/" + name;
    run("rm -f " + image + " && truncate -s " + std::to_string(mib + 1) + "M " + image);
    const std::string at = image + "@@" + std::to_string(offset * 512);
    std::string command = "mformat -i " + at + " -F -c " + std::to_string(cluster) + " -T " +
                          std::to_string(mib * 2048);
    if (label[0] != '\0') {
        command += " -v ";
        command += label;
    }
    run(command + " ::");
    return at;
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

void refuses_what_is_not_fat32() {
    const std::string image = scratch + "/fat16.img";
    run("rm -f " + image + " && truncate -s 16M " + image);
    run("mformat -i " + image + " -T 32768 ::");
    Disk fat16{image};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(fat16.device(), 0, 512), Fat32Error::NotFat32);

    run("rm -f " + scratch + "/blank.img && truncate -s 1M " + scratch + "/blank.img");
    Disk blank{scratch + "/blank.img"};
    CHECK_EQ(reader.mount(blank.device(), 0, 512), Fat32Error::NoSignature);

    const std::string volume = make_volume("geometry.img", 40, 0, 1);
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

    // A free cluster in the chain.
    disk.poke(entry, {0, 0, 0, 0});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(reader.read_file(file, out.data(), file.size), Fat32Error::BadChain);

    // A chain that ends before the file does.
    disk.poke(entry, {0xFF, 0xFF, 0xFF, 0x0F});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(reader.read_file(file, out.data(), file.size), Fat32Error::BadChain);

    // A chain that leaves the volume.
    disk.poke(entry, {0xFF, 0xFF, 0xFF, 0x0E});
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(reader.read_file(file, out.data(), file.size), Fat32Error::BadChain);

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

}

int main() {
    char dir[] = "/tmp/hombre-fat32-XXXXXX";
    if (mkdtemp(dir) == nullptr) {
        return 1;
    }
    scratch = dir;
    reads_a_file_at_a_partition_offset();
    reads_contiguous_clusters_in_few_requests();
    follows_a_fragmented_chain();
    finds_names_past_long_names_and_a_full_first_cluster();
    refuses_what_is_not_fat32();
    stops_at_a_broken_chain();
    lists_long_names_but_not_directories_labels_or_deleted_files();
    falls_back_to_the_short_name_when_the_long_names_checksum_is_bad();
    run("rm -f " + scratch + "/*.img " + scratch + "/payload && rmdir " + scratch);
    return check::finish("test_fat32_reader");
}
