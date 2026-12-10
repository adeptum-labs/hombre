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

// The volumes are made by mtools (mformat, mcopy, mdel, mdir, mtype), as
// tools/make_image.sh makes the boot image's ESP. fsck.fat says whether the
// volume a writer left is still a sound FAT volume.

#include "check.hpp"
#include "fat_writer.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace hombre;

namespace {

std::string scratch;

constexpr u16 kDosDate = 23585;  // 2026-01-01
constexpr u16 kDosTime = 24576;  // 12:00:00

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

std::vector<u8> load(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "rb");
    CHECK(f != nullptr);
    std::vector<u8> data;
    u8 buffer[4096];
    for (;;) {
        const std::size_t got = std::fread(buffer, 1, sizeof buffer, f);
        data.insert(data.end(), buffer, buffer + got);
        if (got != sizeof buffer) {
            break;
        }
    }
    std::fclose(f);
    return data;
}

std::vector<u8> run_capture(const std::string& command, const std::string& name) {
    const std::string path = scratch + "/" + name;
    run(command + " > " + path);
    return load(path);
}

void fsck_clean(const std::string& image) {
    CHECK_EQ(std::system(("/usr/sbin/fsck.fat -n " + image).c_str()), 0);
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

// The disk image is read and written where it lies, so large sparse images
// cost nothing. `unit` is the size of the logical sector the reader asks
// for; fail_after counts writes, so an interrupted save can be played.
struct Disk {
    std::string path;
    u32 writes = 0;
    u32 fail_after = ~0u;
    u32 unit = 512;

    static bool read(void* ctx, u64 lba, u32 count, void* dest) {
        Disk* disk = static_cast<Disk*>(ctx);
        FILE* f = std::fopen(disk->path.c_str(), "rb");
        CHECK(f != nullptr);
        const bool ok = std::fseek(f, static_cast<long>(lba * disk->unit), SEEK_SET) == 0 &&
                        std::fread(dest, disk->unit, count, f) == count;
        std::fclose(f);
        return ok;
    }

    static bool write(void* ctx, u64 lba, u32 count, const void* src) {
        Disk* disk = static_cast<Disk*>(ctx);
        if (disk->writes++ >= disk->fail_after) {
            return false;
        }
        FILE* f = std::fopen(disk->path.c_str(), "r+b");
        CHECK(f != nullptr);
        const bool ok = std::fseek(f, static_cast<long>(lba * disk->unit), SEEK_SET) == 0 &&
                        std::fwrite(src, disk->unit, count, f) == count;
        std::fclose(f);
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

    Fat32Device device() { return Fat32Device{&Disk::read, this, &Disk::write}; }
};

// A FAT32 volume of `mib` MiB at sector `offset` of its disk image, with
// `cluster` sectors per cluster.
std::string make_volume(const char* name, u32 mib, u32 offset, u32 cluster) {
    const std::string image = scratch + "/" + name;
    run("rm -f " + image + " && truncate -s " + std::to_string(mib + 1) + "M " + image);
    const std::string at = image + "@@" + std::to_string(offset * 512);
    run("mformat -i " + at + " -F -c " + std::to_string(cluster) + " -T " +
        std::to_string(mib * 2048) + " ::");
    return at;
}

// A FAT16 volume of `mib` MiB at the start of its disk image.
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

u32 u32_at(const std::vector<u8>& bytes, u32 at) {
    return static_cast<u32>(bytes[at]) | static_cast<u32>(bytes[at + 1]) << 8 |
           static_cast<u32>(bytes[at + 2]) << 16 | static_cast<u32>(bytes[at + 3]) << 24;
}

u64 fat_entry_at(const FatGeometry& geometry, const Disk& disk, u32 cluster, u32 fat) {
    const u64 byte = u64{cluster} * 4;
    return (geometry.partition_lba + geometry.fat_start + u64{fat} * geometry.fat_size +
            byte / geometry.sector_bytes) * disk.unit +
           byte % geometry.sector_bytes;
}

// The FAT32 entry of a cluster in the first FAT copy, read straight from
// the image.
u32 fat_entry(Disk& disk, const FatGeometry& geometry, u32 cluster) {
    const std::vector<u8> bytes = disk.peek(fat_entry_at(geometry, disk, cluster, 0), 4);
    return u32_at(bytes, 0) & 0x0FFFFFFFu;
}

// Writes a chain entry into every FAT copy, as the volume's own writer does.
void set_fat_entry(Disk& disk, const FatGeometry& geometry, u32 cluster, u32 value) {
    const std::vector<u8> bytes = {static_cast<u8>(value), static_cast<u8>(value >> 8),
                                   static_cast<u8>(value >> 16), static_cast<u8>(value >> 24)};
    for (u32 fat = 0; fat < geometry.fats; ++fat) {
        disk.poke(fat_entry_at(geometry, disk, cluster, fat), bytes);
    }
}

std::vector<u8> read_all(Fat32Reader& reader, const Fat32File& file, Fat32Error& error) {
    std::vector<u8> data(file.size);
    error = reader.read_file(file, data.data(), file.size);
    return data;
}

void creates_a_file_fsck_accepts() {
    const std::string volume = make_volume("create.img", 64, 0, 1);
    Disk disk{scratch + "/create.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    FatWriter writer;
    Fat32File file;
    CHECK_EQ(writer.create_file(reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file),
             FatWriteError::Ok);
    CHECK_EQ(file.size, 16384u);
    CHECK_EQ(file.attributes, 0x20u);
    CHECK(file.first_cluster >= 2u);

    Fat32File found;
    CHECK_EQ(reader.find_in_root("hombre.cfg", found), Fat32Error::Ok);
    CHECK_EQ(found.first_cluster, file.first_cluster);
    CHECK_EQ(found.size, 16384u);
    fsck_clean(scratch + "/create.img");

    const std::vector<u8> listing = run_capture("mdir -i " + volume + " ::/HOMBRE.CFG", "mdir.txt");
    CHECK(std::string(listing.begin(), listing.end()).find("16384") != std::string::npos);
    const std::vector<u8> body = run_capture("mtype -i " + volume + " ::/HOMBRE.CFG", "mtype.bin");
    CHECK_EQ(body.size(), 16384u);
    CHECK(std::all_of(body.begin(), body.end(), [](u8 b) { return b == 0; }));
}

void creates_on_fat16() {
    const std::string volume = make_fat16_volume("create16.img", 16, 4);
    Disk disk{volume};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    CHECK(reader.geometry().fat16);
    FatWriter writer;
    Fat32File file;
    CHECK_EQ(writer.create_file(reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file),
             FatWriteError::Ok);
    CHECK_EQ(file.size, 16384u);
    CHECK(file.first_cluster < 65536u);
    fsck_clean(volume);
    const std::vector<u8> body = run_capture("mtype -i " + volume + " ::/HOMBRE.CFG", "type16.bin");
    CHECK_EQ(body.size(), 16384u);
    CHECK(std::all_of(body.begin(), body.end(), [](u8 b) { return b == 0; }));
}

void creates_with_4096_byte_sectors() {
    const std::string image = scratch + "/fat4k.img";
    Disk disk{image};
    disk.unit = 4096;
    Fat32Reader reader;
    // mtools may read -S as the hard and -M as the soft sector size, so
    // both spellings that make the sector 4096 bytes are tried. Without
    // such a volume there is nothing here to write.
    const char* formats[] = {
        " -S 4096 -c 1 -T 16384",
        " -S 4096 -M 4096 -c 1 -T 16384",
    };
    bool mounted = false;
    for (const char* format : formats) {
        run("rm -f " + image + " && truncate -s 64M " + image);
        if (std::system(("mformat -i " + image + format + " ::").c_str()) != 0) {
            continue;
        }
        if (reader.mount(disk.device(), 0, 4096) == Fat32Error::Ok) {
            mounted = true;
            break;
        }
    }
    if (!mounted) {
        std::printf("no 4096 byte sector volume from mformat, test skipped\n");
        return;
    }
    FatWriter writer;
    Fat32File file;
    CHECK_EQ(writer.create_file(reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file),
             FatWriteError::Ok);
    const std::vector<u8> data = pattern(8192, 61);
    CHECK_EQ(writer.write(reader, file, 4096, data.data(), static_cast<u32>(data.size())),
             FatWriteError::Ok);
    std::vector<u8> expected(16384, 0);
    std::copy(data.begin(), data.end(), expected.begin() + 4096);
    Fat32Error error = Fat32Error::Ok;
    CHECK(read_all(reader, file, error) == expected);
    CHECK_EQ(error, Fat32Error::Ok);
    CHECK(run_capture("mtype -i " + image + " ::/HOMBRE.CFG", "type4k.bin") == expected);
}

void write_then_read_back() {
    const std::string volume = make_volume("overwrite.img", 64, 0, 1);
    Disk disk{scratch + "/overwrite.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    FatWriter writer;
    Fat32File file;
    CHECK_EQ(writer.create_file(reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file),
             FatWriteError::Ok);
    const std::vector<u8> data = pattern(8192, 62);
    CHECK_EQ(writer.write(reader, file, 8192, data.data(), static_cast<u32>(data.size())),
             FatWriteError::Ok);

    std::vector<u8> out(data.size());
    u32 got = 0;
    CHECK_EQ(reader.read_at(file, 8192, out.data(), static_cast<u32>(out.size()), got),
             Fat32Error::Ok);
    CHECK_EQ(got, 8192u);
    CHECK(out == data);
    std::vector<u8> expected(16384, 0);
    std::copy(data.begin(), data.end(), expected.begin() + 8192);
    CHECK(run_capture("mtype -i " + volume + " ::/HOMBRE.CFG", "typed.bin") == expected);
    fsck_clean(scratch + "/overwrite.img");
}

void writes_a_fragmented_file_in_place() {
    const std::string volume = make_volume("fragwrite.img", 64, 0, 1);
    put_file(volume, "A.BIN", pattern(1024, 70));
    put_file(volume, "B.BIN", pattern(512, 71));
    put_file(volume, "C.BIN", pattern(1024, 72));
    run("mdel -i " + volume + " ::/B.BIN");
    // B's one cluster is the hole; the file's other two clusters land
    // after C.
    put_file(volume, "HOMBRE.CFG", pattern(1536, 73));
    Disk disk{scratch + "/fragwrite.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    Fat32File file;
    CHECK_EQ(reader.find_in_root("HOMBRE.CFG", file), Fat32Error::Ok);
    CHECK_EQ(file.size, 1536u);
    // Whatever mcopy did, make the three cluster chain jump: move its last
    // cluster to the far end of the volume and free the middle one.
    const FatGeometry geometry = reader.geometry();
    const u32 first = file.first_cluster;
    const u32 second = fat_entry(disk, geometry, first);
    const u32 third = fat_entry(disk, geometry, second);
    CHECK(third >= 2u && third - 2 < geometry.cluster_count);
    CHECK(fat_entry(disk, geometry, third) >= 0x0FFFFFF8u);
    const u32 far = geometry.cluster_count + 1;
    CHECK(fat_entry(disk, geometry, far) == 0);
    set_fat_entry(disk, geometry, first, far);
    set_fat_entry(disk, geometry, far, third);
    set_fat_entry(disk, geometry, second, 0);
    reader.forget_cache();
    CHECK(fat_entry(disk, geometry, first) != first + 1);
    FatWriter writer;
    const std::vector<u8> data = pattern(1536, 74);
    CHECK_EQ(writer.write(reader, file, 0, data.data(), static_cast<u32>(data.size())),
             FatWriteError::Ok);
    Fat32Error error = Fat32Error::Ok;
    CHECK(read_all(reader, file, error) == data);
    CHECK_EQ(error, Fat32Error::Ok);
    fsck_clean(scratch + "/fragwrite.img");
}

void finds_a_run_past_a_small_hole() {
    const std::string volume = make_volume("hole.img", 64, 0, 1);
    put_file(volume, "A.BIN", pattern(512, 80));
    put_file(volume, "B.BIN", pattern(512, 81));
    put_file(volume, "C.BIN", pattern(512, 82));
    Disk disk{scratch + "/hole.img"};
    Fat32Reader finder;
    CHECK_EQ(finder.mount(disk.device(), 0, 512), Fat32Error::Ok);
    Fat32File hole;
    CHECK_EQ(finder.find_in_root("B.BIN", hole), Fat32Error::Ok);
    run("mdel -i " + volume + " ::/B.BIN");
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    FatWriter writer;
    Fat32File file;
    CHECK_EQ(writer.create_file(reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file),
             FatWriteError::Ok);
    // B's one free cluster cannot hold the file, so it lands past it
    // instead of splitting across the hole.
    CHECK(file.first_cluster > hole.first_cluster);
    fsck_clean(scratch + "/hole.img");
}

void sets_fsinfo_free_count_unknown() {
    make_volume("fsinfo.img", 64, 0, 1);
    Disk disk{scratch + "/fsinfo.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    FatWriter writer;
    Fat32File file;
    CHECK_EQ(writer.create_file(reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file),
             FatWriteError::Ok);
    const FatGeometry geometry = reader.geometry();
    CHECK(!geometry.fat16);
    CHECK(geometry.fsinfo_sector != 0);
    const std::vector<u8> fsinfo =
        disk.peek((geometry.partition_lba + geometry.fsinfo_sector) * disk.unit, 512);
    CHECK_EQ(u32_at(fsinfo, 488), 0xFFFFFFFFu);
}

void refuses_what_it_cannot_do() {
    make_volume("refuse.img", 64, 0, 1);
    Disk disk{scratch + "/refuse.img"};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    FatWriter writer;
    Fat32File file;
    CHECK_EQ(writer.create_file(reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file),
             FatWriteError::Ok);
    CHECK_EQ(writer.create_file(reader, "HOMBRE.CFG", 512, kDosDate, kDosTime, file),
             FatWriteError::Exists);
    CHECK_EQ(writer.create_file(reader, "TOOLONGNAME.CFG", 512, kDosDate, kDosTime, file),
             FatWriteError::BadName);
    const std::vector<u8> data = pattern(512, 90);
    CHECK_EQ(writer.write(reader, file, 100, data.data(), static_cast<u32>(data.size())),
             FatWriteError::BadRange);
    CHECK_EQ(writer.write(reader, file, 16384, data.data(), static_cast<u32>(data.size())),
             FatWriteError::BadRange);

    Disk read_only{scratch + "/refuse.img"};
    Fat32Device read_only_device{&Disk::read, &read_only};
    Fat32Reader read_only_reader;
    CHECK_EQ(read_only_reader.mount(read_only_device, 0, 512), Fat32Error::Ok);
    CHECK_EQ(writer.create_file(read_only_reader, "OTHER.CFG", 512, kDosDate, kDosTime, file),
             FatWriteError::ReadOnly);

    // One free cluster is left, so a 32 cluster file fits nowhere.
    const std::string full = make_fat16_volume("full.img", 16, 1);
    Disk full_disk{full};
    Fat32Reader full_reader;
    CHECK_EQ(full_reader.mount(full_disk.device(), 0, 512), Fat32Error::Ok);
    const u32 clusters = full_reader.geometry().cluster_count;
    put_file(full, "FILL.BIN", pattern((clusters - 2) * 512, 91));
    CHECK_EQ(full_reader.mount(full_disk.device(), 0, 512), Fat32Error::Ok);
    CHECK_EQ(writer.create_file(full_reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file),
             FatWriteError::NoSpace);
    fsck_clean(full);
}

// With FAT mirroring off the first FAT need not be the one in use, so no
// cluster it shows as free can be trusted.
void refuses_a_volume_that_does_not_mirror_its_fats() {
    make_volume("unmirrored.img", 64, 0, 1);
    Disk disk{scratch + "/unmirrored.img"};
    disk.poke(40, {0x81, 0x00});
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    FatWriter writer;
    Fat32File file;
    CHECK_EQ(writer.create_file(reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file),
             FatWriteError::ReadOnly);
    CHECK_EQ(disk.writes, 0u);
}

// Empty files in every slot of a FAT16 root: nothing new fits, and the
// clusters taken for the attempt are given back.
void a_full_root_loses_no_clusters() {
    const std::string volume = make_fat16_volume("fullroot.img", 16, 4);
    Disk disk{volume};
    Fat32Reader reader;
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    const FatGeometry geometry = reader.geometry();
    for (u32 i = 0; i < geometry.root_entries; ++i) {
        char name[12];
        std::snprintf(name, sizeof(name), "F%07u", i % 10000000);
        std::vector<u8> entry(32, 0);
        std::copy(name, name + 8, entry.begin());
        std::copy_n("BIN", 3, entry.begin() + 8);
        entry[11] = 0x20;
        disk.poke(u64{geometry.partition_lba + geometry.root_start} * 512 + i * 32, entry);
    }
    CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
    FatWriter writer;
    Fat32File file;
    CHECK_EQ(writer.create_file(reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file),
             FatWriteError::RootFull);
    fsck_clean(volume);
}

void interrupted_create_never_leaves_a_broken_entry() {
    const std::string image = scratch + "/interrupted.img";
    make_volume("interrupted.img", 64, 0, 1);
    Disk probe{image};
    {
        Fat32Reader reader;
        CHECK_EQ(reader.mount(probe.device(), 0, 512), Fat32Error::Ok);
        FatWriter writer;
        Fat32File file;
        CHECK_EQ(writer.create_file(reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file),
                 FatWriteError::Ok);
    }
    const u32 writes = probe.writes;
    CHECK(writes > 0u);
    for (u32 k = 0; k <= writes; ++k) {
        make_volume("interrupted.img", 64, 0, 1);
        Disk disk{image};
        disk.fail_after = k;
        {
            Fat32Reader reader;
            CHECK_EQ(reader.mount(disk.device(), 0, 512), Fat32Error::Ok);
            FatWriter writer;
            Fat32File file;
            const FatWriteError error =
                writer.create_file(reader, "HOMBRE.CFG", 16384, kDosDate, kDosTime, file);
            if (k < writes) {
                CHECK(error != FatWriteError::Ok);
            } else {
                CHECK_EQ(error, FatWriteError::Ok);
            }
        }
        Disk check_disk{image};
        Fat32Reader check;
        CHECK_EQ(check.mount(check_disk.device(), 0, 512), Fat32Error::Ok);
        Fat32File file;
        const Fat32Error found = check.find_in_root("HOMBRE.CFG", file);
        if (found == Fat32Error::NotFound) {
            continue;
        }
        CHECK_EQ(found, Fat32Error::Ok);
        CHECK_EQ(file.size, 16384u);
        Fat32Error error = Fat32Error::Ok;
        const std::vector<u8> data = read_all(check, file, error);
        CHECK_EQ(error, Fat32Error::Ok);
        CHECK_EQ(data.size(), 16384u);
        CHECK(std::all_of(data.begin(), data.end(), [](u8 b) { return b == 0; }));
    }
}

}

int main() {
    char dir[] = "/tmp/hombre-fat-writer-XXXXXX";
    if (mkdtemp(dir) == nullptr) {
        return 1;
    }
    scratch = dir;
    creates_a_file_fsck_accepts();
    creates_on_fat16();
    creates_with_4096_byte_sectors();
    write_then_read_back();
    writes_a_fragmented_file_in_place();
    finds_a_run_past_a_small_hole();
    sets_fsinfo_free_count_unknown();
    refuses_what_it_cannot_do();
    refuses_a_volume_that_does_not_mirror_its_fats();
    a_full_root_loses_no_clusters();
    interrupted_create_never_leaves_a_broken_entry();
    run("rm -f " + scratch + "/*.img " + scratch + "/payload " + scratch + "/mdir.txt " +
        scratch + "/mtype.bin " + scratch + "/type16.bin " + scratch + "/type4k.bin " +
        scratch + "/typed.bin && rmdir " + scratch);
    return check::finish("test_fat_writer");
}
