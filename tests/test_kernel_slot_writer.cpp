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

// HOMBRE.KRN written on FAT volumes made by mtools, as the boot stick's is,
// with the writes cut or lost at every point: what a loader then finds is
// KERNEL.ELF's fallback, the slot as it was, or the new kernel whole.

#include "check.hpp"
#include "kernel_slot_writer.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace hombre;
using namespace hombre::kernel_slot;

namespace {

std::string scratch;

void run(const std::string& command) {
    if (std::system(command.c_str()) != 0) {
        std::fprintf(stderr, "command failed: %s\n", command.c_str());
        std::abort();
    }
}

void put(std::vector<u8>& b, u64 at, u64 value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) {
        b[at + i] = static_cast<u8>(value >> (8 * i));
    }
}

// A kernel ELF the loaders accept, one segment at 1 MiB in the kernel
// window, with `extra` bytes after it that differ by `seed`.
std::vector<u8> kernel_elf(u32 extra, u32 seed) {
    constexpr u64 header = 64;
    constexpr u64 phdr = 56;
    constexpr u64 paddr = 0x100000;
    std::vector<u8> b(header + phdr + 0x1000 + extra, 0);
    b[0] = 0x7F;
    b[1] = 'E';
    b[2] = 'L';
    b[3] = 'F';
    b[4] = 2;
    b[5] = 1;
    b[6] = 1;
    put(b, 16, 2, 2);
    put(b, 18, 62, 2);
    put(b, 20, 1, 4);
    put(b, 24, kKernelBase + paddr, 8);
    put(b, 32, header, 8);
    put(b, 52, header, 2);
    put(b, 54, phdr, 2);
    put(b, 56, 1, 2);
    put(b, header + 0, 1, 4);
    put(b, header + 4, 5, 4);
    put(b, header + 8, header + phdr, 8);
    put(b, header + 16, kKernelBase + paddr, 8);
    put(b, header + 24, paddr, 8);
    put(b, header + 32, 0x1000, 8);
    put(b, header + 40, 0x2000, 8);
    put(b, header + 48, 0x1000, 8);
    u32 x = seed * 2654435761u + 1;
    for (u64 i = header + phdr; i < b.size(); ++i) {
        x = x * 1103515245u + 12345u;
        b[i] = static_cast<u8>(x >> 16);
    }
    return b;
}

u32 crc_of(const std::vector<u8>& b) {
    return pc_partitions_detail::crc32(b.data(), b.size());
}

// The disk image, read and written where it lies. fail_after cuts the
// writes there, as a pulled stick does; drop_after lets them succeed
// without storing anything, as a medium that loses writes does.
struct Disk {
    std::string path;
    u32 unit = 512;
    u32 writes = 0;
    u32 fail_after = ~0u;
    u32 drop_after = ~0u;
    u32 flushes = 0;
    u32 forgets = 0;
    u32 serial = 0;
    Fat32Reader* reader = nullptr;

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
        const u32 index = disk->writes++;
        if (index >= disk->fail_after) {
            return false;
        }
        if (index >= disk->drop_after) {
            return true;
        }
        FILE* f = std::fopen(disk->path.c_str(), "r+b");
        CHECK(f != nullptr);
        const bool ok = std::fseek(f, static_cast<long>(lba * disk->unit), SEEK_SET) == 0 &&
                        std::fwrite(src, disk->unit, count, f) == count;
        std::fclose(f);
        return ok;
    }

    Fat32Device device() { return Fat32Device{&Disk::read, this, &Disk::write}; }

    static const char* mount(void* ctx) {
        Disk* disk = static_cast<Disk*>(ctx);
        u32 serial = 0;
        if (disk->reader->mount(disk->device(), 0, disk->unit) != Fat32Error::Ok ||
            !disk->reader->volume_serial(serial)) {
            return "the boot volume cannot be read";
        }
        return serial == disk->serial ? nullptr : "the boot volume is not the one booted from";
    }

    static bool flush(void* ctx) {
        ++static_cast<Disk*>(ctx)->flushes;
        return true;
    }

    static void forget(void* ctx) { ++static_cast<Disk*>(ctx)->forgets; }

    SlotVolume volume() {
        SlotVolume v;
        v.ctx = this;
        v.mount = &Disk::mount;
        v.flush = &Disk::flush;
        v.forget = &Disk::forget;
        return v;
    }
};

// A FAT32 volume of `mib` MiB with `cluster` sectors per cluster, and its
// serial.
u32 make_volume(const std::string& image, u32 cluster, u32 mib = 64) {
    run("rm -f " + image + " && truncate -s " + std::to_string(mib + 1) + "M " + image);
    run("mformat -i " + image + " -F -N 1234abcd -c " + std::to_string(cluster) + " -T " +
        std::to_string(mib * 2048) + " ::");
    return 0x1234abcdu;
}

struct Rig {
    Disk disk;
    Fat32Reader reader;
    FatWriter writer;
    SlotWriter slot;

    Rig(const std::string& image, u32 serial, u32 slice) : slot(slice) {
        disk.path = image;
        disk.serial = serial;
        disk.reader = &reader;
    }

    // Calls write until it is done, as boot_store's caller does.
    SlotWrite write_all(const std::vector<u8>& elf, const char*& error, u32* calls = nullptr) {
        const u32 crc = crc_of(elf);
        for (u32 n = 1;; ++n) {
            const SlotWrite result = slot.write(reader, writer, disk.volume(), elf.data(),
                                                static_cast<u32>(elf.size()), crc, error);
            if (result != SlotWrite::More) {
                if (calls != nullptr) {
                    *calls = n;
                }
                return result;
            }
            CHECK(n < 100000u);
        }
    }
};

// What a loader makes of the volume, and the ELF it would start.
struct Found {
    Choice choice = Choice::NoSlot;
    SlotError error = SlotError::Ok;
    std::vector<u8> elf;
};

struct LoaderView {
    Disk disk;
    Fat32Reader reader;
    Fat32File file{};
    std::vector<u8> buffer;
};

Found look(const std::string& image, u32 unit = 512) {
    LoaderView view;
    view.disk.path = image;
    view.disk.unit = unit;
    CHECK_EQ(view.reader.mount(view.disk.device(), 0, unit), Fat32Error::Ok);
    SlotIo io{};
    io.ctx = &view;
    io.find = [](void* ctx, u32& bytes) {
        LoaderView& v = *static_cast<LoaderView*>(ctx);
        if (v.reader.find_in_root(kFileName, v.file) != Fat32Error::Ok) {
            return false;
        }
        bytes = v.file.size;
        return true;
    };
    io.read = [](void* ctx, u32 offset, u8* out, u32 bytes) {
        LoaderView& v = *static_cast<LoaderView*>(ctx);
        u32 got = 0;
        return v.reader.read_at(v.file, offset, out, bytes, got) == Fat32Error::Ok &&
               got == bytes;
    };
    io.allocate = [](void* ctx, u32 bytes) {
        LoaderView& v = *static_cast<LoaderView*>(ctx);
        v.buffer.assign(bytes, 0);
        return v.buffer.data();
    };
    io.release = [](void*, u8*, u32) {};
    io.shift_held = nullptr;
    io.wait_for_key = [](void*) { return false; };
    const Outcome out = choose_kernel(io);
    Found found;
    found.choice = out.choice;
    found.error = out.error;
    if (out.choice == Choice::Slot) {
        found.elf.assign(out.elf, out.elf + out.elf_bytes);
    }
    return found;
}

void copy_image(const std::string& from, const std::string& to) {
    run("cp --sparse=always " + from + " " + to);
}

void fsck_clean(const std::string& image) {
    CHECK_EQ(std::system(("/usr/sbin/fsck.fat -n " + image + " > /dev/null").c_str()), 0);
}

void writes_a_slot_a_loader_starts() {
    const std::string image = scratch + "/slot.img";
    const u32 serial = make_volume(image, 8, 320);
    const std::vector<u8> elf = kernel_elf(70000, 1);
    Rig rig(image, serial, 16384);
    const char* error = nullptr;
    u32 calls = 0;
    CHECK(rig.write_all(elf, error, &calls) == SlotWrite::Done);
    CHECK(error == nullptr);
    // The first sector, the ELF in slices, its check in slices, the header.
    CHECK(calls > 4u);
    CHECK(rig.disk.forgets >= 3u);
    CHECK(!rig.slot.busy());
    const Found found = look(image);
    CHECK(found.choice == Choice::Slot);
    CHECK(found.elf == elf);
    fsck_clean(image);

    // A second save rewrites the same file in place.
    const std::vector<u8> next = kernel_elf(5000, 2);
    const u32 writes = rig.disk.writes;
    CHECK(rig.write_all(next, error) == SlotWrite::Done);
    CHECK(rig.disk.writes - writes < 30u);
    CHECK(look(image).elf == next);
    fsck_clean(image);
}

void clearing_leaves_kernel_elf() {
    const std::string image = scratch + "/clear.img";
    const u32 serial = make_volume(image, 1);
    Rig rig(image, serial, SlotWriter::kSliceBytes);
    const char* error = nullptr;
    // Nothing to clear is no failure, and makes no file.
    CHECK(rig.slot.clear(rig.reader, rig.writer, rig.disk.volume(), error));
    CHECK_EQ(rig.disk.writes, 0u);
    CHECK(look(image).choice == Choice::NoSlot);
    CHECK(rig.write_all(kernel_elf(3000, 3), error) == SlotWrite::Done);
    CHECK(rig.slot.clear(rig.reader, rig.writer, rig.disk.volume(), error));
    const Found found = look(image);
    CHECK(found.choice == Choice::Invalid);
    CHECK(found.error == SlotError::NoMagic);
}

void refuses_what_it_must_not_write() {
    const std::string image = scratch + "/refuse.img";
    const u32 serial = make_volume(image, 1);
    const char* error = nullptr;
    {
        // Another volume than the one booted from.
        Rig rig(image, serial + 1, SlotWriter::kSliceBytes);
        CHECK(rig.write_all(kernel_elf(100, 4), error) == SlotWrite::Failed);
        CHECK(std::strcmp(error, "the boot volume is not the one booted from") == 0);
        CHECK(!rig.slot.clear(rig.reader, rig.writer, rig.disk.volume(), error));
        CHECK_EQ(rig.disk.writes, 0u);
    }
    Rig rig(image, serial, SlotWriter::kSliceBytes);
    CHECK(rig.slot.write(rig.reader, rig.writer, rig.disk.volume(), nullptr, 10, 0, error) ==
          SlotWrite::Failed);
    const std::vector<u8> elf = kernel_elf(100, 4);
    CHECK(rig.slot.write(rig.reader, rig.writer, rig.disk.volume(), elf.data(), 0, 0, error) ==
          SlotWrite::Failed);
    CHECK(rig.slot.write(rig.reader, rig.writer, rig.disk.volume(), elf.data(),
                         kElfMaxBytes + 1, 0, error) == SlotWrite::Failed);
    CHECK_EQ(rig.disk.writes, 0u);
    // A HOMBRE.KRN of another size is left alone.
    run("printf 'not a slot' > " + scratch + "/small && mcopy -i " + image + " " + scratch +
        "/small ::/HOMBRE.KRN");
    CHECK(rig.write_all(elf, error) == SlotWrite::Failed);
    CHECK(std::strcmp(error, "HOMBRE.KRN has the wrong size") == 0);
    CHECK(!rig.slot.clear(rig.reader, rig.writer, rig.disk.volume(), error));
    CHECK_EQ(rig.disk.writes, 0u);
    run("rm -f " + scratch + "/small");
}

void a_full_volume_says_so() {
    const std::string image = scratch + "/full.img";
    run("rm -f " + image + " && truncate -s 9M " + image);
    run("mformat -i " + image + " -N 1234abcd -c 1 -T 18432 ::");
    Rig rig(image, 0x1234abcdu, SlotWriter::kSliceBytes);
    const char* error = nullptr;
    CHECK(rig.write_all(kernel_elf(100, 5), error) == SlotWrite::Failed);
    CHECK(std::strcmp(error, "no room for HOMBRE.KRN (12.5 MiB)") == 0);
    CHECK(look(image).choice == Choice::NoSlot);
}

void other_arguments_start_over() {
    const std::string image = scratch + "/over.img";
    const u32 serial = make_volume(image, 1);
    Rig rig(image, serial, 4096);
    const std::vector<u8> first = kernel_elf(40000, 6);
    const std::vector<u8> second = kernel_elf(20000, 7);
    const char* error = nullptr;
    CHECK(rig.slot.write(rig.reader, rig.writer, rig.disk.volume(), first.data(),
                         static_cast<u32>(first.size()), crc_of(first), error) ==
          SlotWrite::More);
    CHECK(rig.slot.write(rig.reader, rig.writer, rig.disk.volume(), first.data(),
                         static_cast<u32>(first.size()), crc_of(first), error) ==
          SlotWrite::More);
    CHECK(look(image).choice == Choice::Invalid);
    CHECK(rig.write_all(second, error) == SlotWrite::Done);
    CHECK(look(image).elf == second);
    // A CRC that does not match the ELF is found out by the read-back.
    CHECK(rig.slot.write(rig.reader, rig.writer, rig.disk.volume(), first.data(),
                         static_cast<u32>(first.size()), crc_of(first) ^ 1, error) ==
          SlotWrite::More);
    SlotWrite result = SlotWrite::More;
    while (result == SlotWrite::More) {
        result = rig.slot.write(rig.reader, rig.writer, rig.disk.volume(), first.data(),
                                static_cast<u32>(first.size()), crc_of(first) ^ 1, error);
    }
    CHECK(result == SlotWrite::Failed);
    CHECK(std::strcmp(error, "HOMBRE.KRN reads back wrong") == 0);
    CHECK(look(image).choice == Choice::Invalid);
}

// Plays a save over an old slot cut after each write in turn, then with
// each write from some point on lost: the loader finds the old kernel, no
// valid slot, or the new kernel whole, and a save reported done is the
// new kernel.
void a_cut_or_lost_write_never_boots_a_broken_kernel() {
    const std::string base = scratch + "/base.img";
    const std::string image = scratch + "/cut.img";
    const u32 serial = make_volume(base, 1);
    const std::vector<u8> old_elf = kernel_elf(9000, 8);
    const std::vector<u8> new_elf = kernel_elf(13000, 9);
    const char* error = nullptr;
    {
        Rig rig(base, serial, 4096);
        CHECK(rig.write_all(old_elf, error) == SlotWrite::Done);
    }
    u32 total = 0;
    {
        copy_image(base, image);
        Rig rig(image, serial, 4096);
        CHECK(rig.write_all(new_elf, error) == SlotWrite::Done);
        total = rig.disk.writes;
        CHECK(look(image).elf == new_elf);
    }
    CHECK(total > 10u);
    for (u32 mode = 0; mode < 2; ++mode) {
        for (u32 k = 0; k <= total; ++k) {
            copy_image(base, image);
            Rig rig(image, serial, 4096);
            if (mode == 0) {
                rig.disk.fail_after = k;
            } else {
                rig.disk.drop_after = k;
            }
            const SlotWrite result = rig.write_all(new_elf, error);
            const Found found = look(image);
            if (result == SlotWrite::Done) {
                CHECK(found.choice == Choice::Slot);
                CHECK(found.elf == new_elf);
            } else {
                CHECK(result == SlotWrite::Failed);
                CHECK(error != nullptr);
                CHECK(found.choice != Choice::Slot || found.elf == old_elf ||
                      found.elf == new_elf);
            }
            CHECK((result == SlotWrite::Done) == (k == total));
            fsck_clean(image);
        }
    }
}

void writes_on_4096_byte_sectors() {
    const std::string image = scratch + "/slot4k.img";
    Disk probe;
    probe.path = image;
    probe.unit = 4096;
    Fat32Reader reader;
    // -S takes a size code, 5 for 4096 bytes, in the mtools at hand; the
    // others are tried for mtools that take the size itself.
    const char* formats[] = {
        " -S 5 -c 1 -T 16384",
        " -S 4096 -c 1 -T 16384",
        " -S 4096 -M 4096 -c 1 -T 16384",
    };
    bool mounted = false;
    for (const char* format : formats) {
        run("rm -f " + image + " && truncate -s 64M " + image);
        if (std::system(("mformat -i " + image + " -N 1234abcd" + format + " ::" +
                         " 2> /dev/null").c_str()) != 0) {
            continue;
        }
        if (reader.mount(probe.device(), 0, 4096) == Fat32Error::Ok) {
            mounted = true;
            break;
        }
    }
    if (!mounted) {
        std::printf("no 4096 byte sector volume from mformat, test skipped\n");
        return;
    }
    u32 serial = 0;
    CHECK(reader.volume_serial(serial));
    Rig rig(image, serial, 8192);
    rig.disk.unit = 4096;
    const std::vector<u8> elf = kernel_elf(20000, 10);
    const char* error = nullptr;
    CHECK(rig.write_all(elf, error) == SlotWrite::Done);
    const Found found = look(image, 4096);
    CHECK(found.choice == Choice::Slot);
    CHECK(found.elf == elf);
    // A short ELF ends in the second sector: its only sector past the
    // first is a partial one.
    const std::vector<u8> tiny = kernel_elf(0, 11);
    CHECK(tiny.size() + kHeaderBytes < 2 * 4096);
    CHECK(rig.write_all(tiny, error) == SlotWrite::Done);
    CHECK(look(image, 4096).elf == tiny);
}

}

int main() {
    char dir[] = "/tmp/hombre-slot-writer-XXXXXX";
    if (mkdtemp(dir) == nullptr) {
        return 1;
    }
    scratch = dir;
    writes_a_slot_a_loader_starts();
    clearing_leaves_kernel_elf();
    refuses_what_it_must_not_write();
    a_full_volume_says_so();
    other_arguments_start_over();
    a_cut_or_lost_write_never_boots_a_broken_kernel();
    writes_on_4096_byte_sectors();
    run("rm -f " + scratch + "/*.img && rmdir " + scratch);
    return check::finish("test_kernel_slot_writer");
}
