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

#include "archive/archive_source.hpp"
#include "amiga_fs_write.hpp"
#include "check.hpp"
#include "high_store.hpp"
#include "libs/dos/dos.hpp"
#include "libs/timer_device/timer_device.hpp"
#include "ofs_writer.hpp"
#include "test_guest.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;

namespace {

constexpr u32 kCall = 0x1800;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;
constexpr u32 kFreeStart = 0x10000;

Jit g_jit;
Exec g_exec;
TimerDevice g_timer;
Dos g_dos;
std::vector<std::string> g_lines;

void capture(const char* line) {
    g_lines.push_back(line);
}

void console(void*, const u8*, u32) {}

bool logged(const std::string& text) {
    return std::find(g_lines.begin(), g_lines.end(), text) != g_lines.end();
}

std::vector<u8> load(const char* path) {
    std::FILE* f = std::fopen(path, "rb");
    CHECK(f != nullptr);
    if (f == nullptr) {
        return {};
    }
    std::fseek(f, 0, SEEK_END);
    const long end = std::ftell(f);
    std::rewind(f);
    std::vector<u8> data(end > 0 ? static_cast<usize>(end) : 0);
    if (!data.empty()) {
        CHECK(std::fread(data.data(), 1, data.size(), f) == data.size());
    }
    std::fclose(f);
    return data;
}

struct HeapBlocks {
    u32 out = 0;
    u32 limit = 0;  // 0: no limit
    std::vector<void*> live;  // what RAM: still holds when the test ends is freed with us
    ~HeapBlocks() {
        for (void* block : live) {
            std::free(block);
        }
    }
    static u64 take(void* ctx) {
        if (static_cast<HeapBlocks*>(ctx)->limit != 0 &&
            static_cast<HeapBlocks*>(ctx)->out >= static_cast<HeapBlocks*>(ctx)->limit) {
            return 0;
        }
        void* block = std::aligned_alloc(4096, 2u << 20);
        if (block == nullptr) {
            return 0;
        }
        ++static_cast<HeapBlocks*>(ctx)->out;
        static_cast<HeapBlocks*>(ctx)->live.push_back(block);
        return static_cast<u64>(reinterpret_cast<usize>(block));
    }
    static void give(void* ctx, u64 phys) {
        void* block = reinterpret_cast<void*>(static_cast<usize>(phys));
        std::vector<void*>& live = static_cast<HeapBlocks*>(ctx)->live;
        live.erase(std::find(live.begin(), live.end(), block));
        std::free(block);
        --static_cast<HeapBlocks*>(ctx)->out;
    }
    static u8* at(void*, u64 phys) { return reinterpret_cast<u8*>(static_cast<usize>(phys)); }
    static u64 free_bytes(void*) { return 64ull << 20; }
    HighBlockSource source() { return HighBlockSource{this, &take, &give, &at, &free_bytes}; }
};

BlockSource image_source(std::vector<u8>& bytes) {
    BlockSource source{};
    source.ctx = &bytes;
    source.read = [](void* ctx, u32 block, u8* out) {
        const std::vector<u8>& data = *static_cast<std::vector<u8>*>(ctx);
        if ((static_cast<usize>(block) + 1) * 512 > data.size()) {
            return false;
        }
        std::memcpy(out, data.data() + static_cast<usize>(block) * 512, 512);
        return true;
    };
    source.write = [](void* ctx, u32 block, const u8* data) {
        std::vector<u8>& image = *static_cast<std::vector<u8>*>(ctx);
        if ((static_cast<usize>(block) + 1) * 512 > image.size()) {
            return false;
        }
        std::memcpy(image.data() + static_cast<usize>(block) * 512, data, 512);
        return true;
    };
    return source;
}

// A DOS over one floppy disk, with the archive memory of the test.
class Rig {
public:
    // block_limit: the blocks the high pool has, shared by RAM: and the
    // archive cache; 0 leaves RAM: in guest memory. with_dh0 adds a hard
    // disk partition in DH0:.
    explicit Rig(u32 block_limit = 0, bool with_dh0 = false)
        : memory_(kTestGuestBytes),
          image_(1760 * 512),
          partition_image_(with_dh0 ? 1760 * 512 : 0) {
        fd_ = memfd_create("dos", 0);
        CHECK(fd_ >= 0);
        CHECK(ftruncate(fd_, static_cast<off_t>(kRegion)) == 0);
        void* rw = mmap(nullptr, kRegion, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        void* rx = mmap(nullptr, kRegion, PROT_READ | PROT_EXEC, MAP_SHARED, fd_, 0);
        CHECK(rw != MAP_FAILED);
        CHECK(rx != MAP_FAILED);
        rw_ = static_cast<u8*>(rw);
        rx_ = static_cast<const u8*>(rx);
        m.cpu = CpuState{};
        m.mem = GuestMemory{memory_.data(), kTestGuestBytes};
        m.jit = nullptr;
        CHECK(g_jit.init(CodeRegion{rw_, rx_, kRegion}, m));
        g_lines.clear();
        g_log = capture;
        CHECK(g_exec.init(m, kFreeStart, std::min(kTestChipEnd, kTestGuestBytes),
                          kTestGuestBytes));
        CHECK(g_timer.init(m, g_exec));
        const BlockSource source = image_source(image_);
        CHECK(adf_format(source, 0, static_cast<u32>(image_.size() / 512), 2, 0, "Boot",
                         AmigaDate{1000, 0, 0}) == FsError::Ok);
        CHECK(adf_mount_partition(source, 0, static_cast<u32>(image_.size() / 512), 2, volume) ==
              FsError::Ok);
        Drives drives;
        drives.volume[0] = &volume;
        if (with_dh0) {
            const BlockSource part_source = image_source(partition_image_);
            CHECK(adf_format(part_source, 0, static_cast<u32>(partition_image_.size() / 512), 2, 0,
                             "Work", AmigaDate{1000, 0, 0}) == FsError::Ok);
            CHECK(adf_mount_partition(part_source, 0,
                                      static_cast<u32>(partition_image_.size() / 512), 2,
                                      partition_volume) == FsError::Ok);
            drives.volume[kFloppyDrives] = &partition_volume;
            std::strcpy(drives.info[kFloppyDrives].device, "DH0");
        }
        blocks.limit = block_limit;
        g_dos.set_archive_memory(blocks.source());
        if (block_limit != 0) {
            CHECK(high.init(blocks.source()));
            g_dos.set_high_store(&high);
        }
        CHECK(g_dos.init(m, g_exec, drives, console, nullptr));
        m.cpu.a[7] = kStack;
    }

    ~Rig() {
        // What is mounted goes before the memory it lives in.
        for (VolumeId v = keep_mounted ? kNoVolume : g_dos.next_archive_volume(kNoVolume);
             v != kNoVolume; v = g_dos.next_archive_volume(kNoVolume)) {
            CHECK(g_dos.unmount_archive(v));
        }
        g_dos.set_high_store(nullptr);
        g_exec.set_this_task(0);
        g_exec.set_segment_loader(SegmentLoader{nullptr, nullptr});
        g_exec.set_task_host(TaskHost{});
        g_log = nullptr;
        munmap(rw_, kRegion);
        munmap(const_cast<u8*>(rx_), kRegion);
        close(fd_);
    }

    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    // Leaves the archives to the Dos that outlives the rig.
    bool keep_mounted = false;
    Machine m;
    AdfVolume volume{};
    AdfVolume partition_volume{};
    HeapBlocks blocks;
    HighStore high;

    void put8(u32 at, u32 v) { memory_[at] = static_cast<u8>(v); }
    void put16(u32 at, u32 v) {
        put8(at, v >> 8);
        put8(at + 1, v);
    }
    u32 get32(u32 at) const {
        return (static_cast<u32>(memory_[at]) << 24) |
               (static_cast<u32>(memory_[at + 1]) << 16) |
               (static_cast<u32>(memory_[at + 2]) << 8) | static_cast<u32>(memory_[at + 3]);
    }
    void put_string(u32 at, const char* s) {
        u32 i = 0;
        for (; s[i] != '\0'; ++i) {
            put8(at + i, static_cast<u8>(s[i]));
        }
        put8(at + i, 0);
    }
    std::string read_str(u32 at) const {
        std::string s;
        while (memory_[at] != 0 && s.size() < 4096) {
            s += static_cast<char>(memory_[at++]);
        }
        return s;
    }
    u32 call(u32 lvo, u32 d1 = 0, u32 d2 = 0, u32 d3 = 0) {
        put16(kCall, 0x4EAE);
        put16(kCall + 2, static_cast<u16>(0x10000 - lvo));
        put16(kCall + 4, 0x4EF8);
        put16(kCall + 6, 0x0400);
        g_jit.flush();
        m.cpu.d[1] = d1;
        m.cpu.d[2] = d2;
        m.cpu.d[3] = d3;
        m.cpu.a[6] = g_dos.dos_base();
        m.cpu.a[7] = kStack;
        m.cpu.pc = kCall;
        CHECK(g_jit.run(1000000) == ExitReason::Halt);
        return m.cpu.d[0];
    }
    std::string name_from_lock(u32 lock) {
        const u32 buf = kData + 0x200;
        CHECK_EQ(call(dos_lvo::NameFromLock, lock, buf, 64), DOSTRUE);
        return read_str(buf);
    }

private:
    static constexpr usize kRegion = 1 << 20;
    std::vector<u8> memory_;
    std::vector<u8> image_;
    std::vector<u8> partition_image_;
    int fd_ = -1;
    u8* rw_ = nullptr;
    const u8* rx_ = nullptr;
};

std::string file_text(const char* path) {
    u8 data[256]{};
    u32 got = 0;
    u32 error = 0;
    if (!g_dos.read_file(path, data, sizeof data, got, error)) {
        return "<" + std::to_string(error) + ">";
    }
    return std::string(reinterpret_cast<const char*>(data), got);
}

void collect(void* ctx, const char* name, bool is_dir) {
    static_cast<std::vector<std::string>*>(ctx)->push_back(std::string(name) + (is_dir ? "/" : ""));
}

std::vector<std::string> listing(const char* path) {
    std::vector<std::string> out;
    u32 error = 0;
    CHECK(g_dos.list_dir(path, collect, &out, error));
    return out;
}

// An archive read from memory that claims to lie in a file of DF0:.
class GuardedSource final : public ArchiveSource {
public:
    GuardedSource(const std::vector<u8>& data, u32 header) : data_(data), header_(header) {}
    u64 size() const override { return data_.size(); }
    Status read(u64 pos, u8* dst, u32 n) override {
        if (pos + n > data_.size()) {
            return Status::Error;
        }
        std::memcpy(dst, data_.data() + pos, n);
        return Status::Ok;
    }
    bool present() const override { return true; }
    void describe(char* out, u32 cap) const override { std::snprintf(out, cap, "DF0:x"); }
    bool date(DosStamp&) const override { return false; }
    bool dos_file(u32& volume, u32& header_block) const override {
        volume = 0;
        header_block = header_;
        return true;
    }

private:
    const std::vector<u8>& data_;
    u32 header_;
};

const std::vector<u8>* g_hello = nullptr;
const std::vector<u8>* g_second = nullptr;

Dos::MountResult mount(const std::vector<u8>& data, const char* name, i32 unit = -1,
                       char kind = 0) {
    return g_dos.mount_archive(new SpanSource(data.data(), data.size()), name, unit, kind);
}

void mounts_reads_and_unmounts() {
    Rig r;
    const Dos::MountResult first = mount(*g_hello, "subdir.lzh");
    CHECK(first.error == ArchiveError::None);
    CHECK_EQ(first.vol, Dos::kVolFirstArchive);
    CHECK(std::strcmp(first.device, "LH0") == 0);
    CHECK(std::strcmp(first.volume, "subdir") == 0);
    CHECK_EQ(first.files, 1u);
    CHECK(std::any_of(g_lines.begin(), g_lines.end(), [](const std::string& line) {
        return line.rfind("archive: LH0: mounted subdir from ", 0) == 0 &&
               line.find(", 1 files") != std::string::npos;
    }));

    // The files read through the device and through the volume name.
    CHECK(file_text("LH0:subdir/subdir2/hello.txt") == "hello world\n");
    CHECK(file_text("subdir:subdir/subdir2/hello.txt") == "hello world\n");
    CHECK(file_text("LH0:subdir/missing") == "<" + std::to_string(ERROR_OBJECT_NOT_FOUND) + ">");
    const std::vector<std::string> root = listing("LH0:");
    CHECK_EQ(root.size(), 1u);
    CHECK(root[0] == "subdir/");

    Dos::VolumeInfo info;
    CHECK(g_dos.volume_info("LH0:", info));
    CHECK(info.writable);
    CHECK_EQ(info.block_bytes, 512u);
    CHECK(info.blocks >= 1u);

    CHECK(g_dos.has_disk(first.vol));
    CHECK(std::strcmp(g_dos.volume_name(first.vol), "subdir") == 0);
    CHECK(std::strcmp(g_dos.device_name(first.vol), "LH0") == 0);
    const u32 serial = g_dos.disk_serial(first.vol);
    CHECK(serial != 0u);

    // The write layer takes new files and hides deleted ones.
    u32 error = 0;
    const u8 note[] = {'h', 'e', 'j'};
    CHECK(g_dos.write_file("LH0:note", note, sizeof note, error));
    CHECK(file_text("LH0:note") == "hej");
    CHECK(g_dos.delete_object("LH0:subdir/subdir2/hello.txt", error));
    CHECK(file_text("LH0:subdir/subdir2/hello.txt") ==
          "<" + std::to_string(ERROR_OBJECT_NOT_FOUND) + ">");

    // A lock holds the volume until it is released.
    const u32 lock = g_dos.lock_path("LH0:subdir");
    CHECK(lock != 0u);
    CHECK(g_dos.archive_busy(first.vol).locks == 1u);
    CHECK(!g_dos.unmount_archive(first.vol));
    CHECK(g_dos.has_disk(first.vol));
    CHECK(g_dos.unlock_path(lock));
    CHECK(!g_dos.archive_busy(first.vol).any());
    CHECK(g_dos.unmount_archive(first.vol));
    CHECK(logged("archive: LH0: unmounted"));
    CHECK(!g_dos.has_disk(first.vol));
    CHECK(file_text("LH0:note").rfind("<", 0) == 0);

    // The id is free again, and the next mount gets a new serial.
    const Dos::MountResult again = mount(*g_hello, "subdir.lzh");
    CHECK_EQ(again.vol, first.vol);
    CHECK(g_dos.disk_serial(again.vol) != serial);
    CHECK(file_text("LH0:note").rfind("<", 0) == 0);
    CHECK(file_text("LH0:subdir/subdir2/hello.txt") == "hello world\n");
}

void units_and_names() {
    Rig r;
    const Dos::MountResult a = mount(*g_hello, "subdir.lzh");
    const Dos::MountResult b = mount(*g_second, "Second Disk.LHA");
    CHECK(std::strcmp(a.device, "LH0") == 0);
    CHECK(std::strcmp(b.device, "LH1") == 0);
    CHECK(std::strcmp(b.volume, "Second Disk") == 0);
    CHECK(a.vol != b.vol);
    CHECK(g_dos.archive_by_device("LH1:") == b.vol);
    CHECK(g_dos.archive_by_device("LH1") == b.vol);
    CHECK(g_dos.archive_by_device("LH7") == kNoVolume);

    // A wanted unit that is free is used; a taken one falls back.
    const Dos::MountResult c = mount(*g_hello, "x.lzh", 5, 'H');
    CHECK(std::strcmp(c.device, "LH5") == 0);
    const Dos::MountResult d = mount(*g_hello, "y.lzh", 0, 'H');
    CHECK(std::strcmp(d.device, "LH2") == 0);
    CHECK(logged("archive: LH0: unit 0 is taken, mounted as LH2"));
    const Dos::MountResult wrong = mount(*g_hello, "z.lzh", 3, 'Z');
    CHECK(wrong.error == ArchiveError::None);
    CHECK(std::strcmp(wrong.device, "LH3") == 0);
    CHECK(logged("archive: LZ3: unit 3 is not the kind of archive, mounted as LH3"));

    // Not an archive: nothing mounts and the source is gone.
    const std::vector<u8> junk(100, 'x');
    const Dos::MountResult bad = mount(junk, "junk.lha");
    CHECK(bad.error == ArchiveError::NotArchive);
    CHECK_EQ(bad.vol, kNoVolume);

    // The disks list drives first, then archives by unit.
    VolumeId v = g_dos.next_disk_volume(kNoVolume);
    CHECK_EQ(v, 0u);
    u32 drives = 0;
    while (v != kNoVolume && v < Dos::kMaxDrives) {
        ++drives;
        v = g_dos.next_disk_volume(v);
    }
    CHECK_EQ(drives, Dos::kMaxDrives);
    std::vector<std::string> order;
    for (; v != kNoVolume; v = g_dos.next_disk_volume(v)) {
        order.push_back(g_dos.device_name(v));
    }
    CHECK_EQ(order.size(), 5u);
    CHECK(order[0] == "LH0" && order[1] == "LH1" && order[2] == "LH2" && order[3] == "LH3" &&
          order[4] == "LH5");

    // Two volumes of one name: the lowest unit answers.
    const Dos::MountResult same = mount(*g_second, "Second Disk.lha");
    CHECK(std::strcmp(same.volume, "Second Disk") == 0);
    CHECK(file_text("Second Disk:subdir/subdir2/hello.txt").rfind("<", 0) == 0 ||
          file_text("Second Disk:subdir/subdir2/hello.txt") == "hello world\n");
}


// An archive whose volume is called like an assign (SYS:) leaves the assign alone.
void archive_name_does_not_shadow_an_assign() {
    Rig r;
    const Dos::MountResult mounted = mount(*g_hello, "Sys.lzh");
    CHECK(mounted.error == ArchiveError::None);
    CHECK(std::strcmp(mounted.volume, "Sys") == 0);
    CHECK(file_text("LH0:subdir/subdir2/hello.txt") == "hello world\n");
    CHECK(file_text("SYS:subdir/subdir2/hello.txt") != "hello world\n");
    CHECK(file_text("Sys:subdir/subdir2/hello.txt") != "hello world\n");
}

// A path to an archive whose volume name is taken names its device; the
// text locks the same file again.
void archive_paths_name_shadowed_archives_by_device() {
    for (const char* name : {"Sys", "Libs", "Dh0"}) {
        Rig r(0, std::strcmp(name, "Dh0") == 0);
        if (std::strcmp(name, "Libs") == 0) {
            const u32 ram = g_dos.lock_path("RAM:");
            CHECK(ram != 0);
            r.put_string(kData, "LIBS");
            CHECK_EQ(r.call(dos_lvo::AssignLock, kData, ram), DOSTRUE);
        }
        const std::string file = std::string(name) + ".lzh";
        const Dos::MountResult mounted = mount(*g_hello, file.c_str());
        CHECK(mounted.error == ArchiveError::None);
        CHECK(std::strcmp(mounted.volume, name) == 0);
        CHECK(std::strcmp(mounted.device, "LH0") == 0);

        const u32 lock = g_dos.lock_path("LH0:subdir/subdir2/hello.txt");
        CHECK(lock != 0);
        const std::string path = r.name_from_lock(lock);
        CHECK(path == "LH0:subdir/subdir2/hello.txt");
        CHECK(g_dos.unlock_path(lock));
        const u32 again = g_dos.lock_path(path.c_str());
        CHECK(again != 0);
        CHECK(r.name_from_lock(again) == path);
        CHECK(g_dos.unlock_path(again));
        CHECK(file_text(path.c_str()) == "hello world\n");
    }

    Rig r;
    const Dos::MountResult plain = mount(*g_hello, "Plain.lzh");
    CHECK(plain.error == ArchiveError::None);
    CHECK(std::strcmp(plain.volume, "Plain") == 0);
    const u32 lock = g_dos.lock_path("LH0:subdir/subdir2/hello.txt");
    CHECK(lock != 0);
    const std::string path = r.name_from_lock(lock);
    CHECK(path == "Plain:subdir/subdir2/hello.txt");
    CHECK(g_dos.unlock_path(lock));
    const u32 again = g_dos.lock_path(path.c_str());
    CHECK(again != 0);
    CHECK(r.name_from_lock(again) == path);
    CHECK(g_dos.unlock_path(again));
    CHECK(file_text(path.c_str()) == "hello world\n");
}

// GetDeviceProc and volume_of_name pick a drive device or assign before an
// archive volume of the same name.
void device_proc_and_volume_names_follow_resolve() {
    Rig r(0, true);
    const u32 ram = g_dos.lock_path("RAM:");
    CHECK(ram != 0);
    r.put_string(kData, "LIBS");
    CHECK_EQ(r.call(dos_lvo::AssignLock, kData, ram), DOSTRUE);
    const Dos::MountResult sys = mount(*g_hello, "Sys.lzh");
    const Dos::MountResult libs = mount(*g_hello, "Libs.lzh");
    const Dos::MountResult dh0 = mount(*g_hello, "Dh0.lzh");
    CHECK(sys.error == ArchiveError::None);
    CHECK(libs.error == ArchiveError::None);
    CHECK(dh0.error == ArchiveError::None);

    r.put_string(kData + 0x80, "LIBS:");
    u32 dp = r.call(dos_lvo::GetDeviceProc, kData + 0x80, 0);
    CHECK(dp != 0);
    CHECK((r.get32(dp + dvp_Flags) & DVPF_ASSIGN) != 0);
    CHECK_EQ(r.get32(r.get32(dp + dvp_DevNode) + dol_Type), DLT_DIRECTORY);
    CHECK(r.get32(dp + dvp_DevNode) != g_dos.archive_slot(libs.vol)->volume_node);
    r.call(dos_lvo::FreeDeviceProc, dp);

    r.put_string(kData + 0x80, "DH0:");
    dp = r.call(dos_lvo::GetDeviceProc, kData + 0x80, 0);
    CHECK(dp != 0);
    CHECK_EQ(r.get32(dp + dvp_Flags), 0u);
    CHECK_EQ(r.get32(r.get32(dp + dvp_DevNode) + dol_Type), DLT_DEVICE);
    CHECK(r.get32(dp + dvp_DevNode) != g_dos.archive_slot(dh0.vol)->volume_node);
    r.call(dos_lvo::FreeDeviceProc, dp);

    r.put_string(kData + 0x80, "LH0:");
    dp = r.call(dos_lvo::GetDeviceProc, kData + 0x80, 0);
    CHECK(dp != 0);
    CHECK_EQ(r.get32(dp + dvp_Flags), 0u);
    CHECK_EQ(r.get32(dp + dvp_DevNode), g_dos.archive_slot(sys.vol)->device_node);
    r.call(dos_lvo::FreeDeviceProc, dp);

    r.put_string(kData, "DH0:");
    r.put_string(kData + 0x40, "Work2");
    CHECK_EQ(r.call(dos_lvo::Relabel, kData, kData + 0x40), DOSTRUE);
    CHECK(std::strcmp(g_dos.volume_name(kFloppyDrives), "Work2") == 0);
    CHECK(std::strcmp(g_dos.volume_name(dh0.vol), "Dh0") == 0);
}

void archive_file_is_kept() {
    Rig r;
    u32 error = 0;
    const u8 first[] = {'x'};
    CHECK(g_dos.write_file("DF0:x", first, sizeof first, error));
    DirEntry file{};
    CHECK(adf_find(r.volume, "x", file) == FsError::Ok);
    const Dos::MountResult mounted =
        g_dos.mount_archive(new GuardedSource(*g_hello, file.header_block), "guarded.lzh", -1);
    CHECK(mounted.error == ArchiveError::None);
    const u8 more[] = {'y'};
    // The archive file cannot be deleted or rewritten, but reads and renames go.
    CHECK(!g_dos.delete_object("DF0:x", error));
    CHECK_EQ(error, ERROR_OBJECT_IN_USE);
    CHECK(!g_dos.write_file("DF0:x", more, sizeof more, error));
    CHECK_EQ(error, ERROR_OBJECT_IN_USE);
    CHECK(file_text("DF0:x") == "x");
    CHECK(g_dos.rename_path("DF0:x", "DF0:z", error));
    CHECK(file_text("DF0:z") == "x");
    CHECK(!g_dos.delete_object("DF0:z", error));
    CHECK(g_dos.unmount_archive(mounted.vol));
    CHECK(g_dos.write_file("DF0:z", more, sizeof more, error));
    CHECK(file_text("DF0:z") == "y");
}

void cache_gives_way_to_ram() {
    // Two blocks: RAM: takes one for its table and data, the cache the other.
    Rig r(2);
    const Dos::MountResult mounted = mount(*g_second, "Second.lha");
    CHECK(mounted.error == ArchiveError::None);
    CHECK(std::strcmp(mounted.device, "LH0") == 0);
    std::vector<u8> data(65536);
    u32 got = 0;
    u32 error = 0;
    const std::vector<std::string> names = listing("LH0:");
    CHECK(!names.empty());
    CHECK(g_dos.read_file((std::string("LH0:") + names[0]).c_str(), data.data(), 65536, got,
                          error));
    CHECK_EQ(r.blocks.out, 2u);
    // RAM: needs more than its one block holds: the cache is trimmed.
    std::vector<u8> big(3u << 20, 0x5A);
    CHECK(g_dos.write_file("RAM:big", big.data(), static_cast<u32>(big.size()), error));
    CHECK(r.blocks.out <= 2u);
    std::vector<u8> back(big.size());
    CHECK(g_dos.read_file("RAM:big", back.data(), static_cast<u32>(back.size()), got, error));
    CHECK_EQ(got, big.size());
    CHECK(back == big);
    // With RAM: holding both blocks the cache has no room: a read says so,
    // and works again once the file is gone.
    CHECK(!g_dos.read_file((std::string("LH0:") + names[0]).c_str(), data.data(), 65536, got,
                           error));
    CHECK(g_dos.delete_object("RAM:big", error));
    CHECK(g_dos.read_file((std::string("LH0:") + names[0]).c_str(), data.data(), 65536, got,
                          error));
}

// What was written into an archive volume goes back with the volume.
void unmount_gives_back_the_write_layer() {
    Rig r(64);
    const u32 before = r.blocks.out;
    const Dos::MountResult mounted = mount(*g_second, "Second.lha");
    CHECK(mounted.error == ArchiveError::None);
    std::vector<u8> big(3u << 20, 0x5A);
    u32 error = 0;
    CHECK(g_dos.write_file("LH0:big", big.data(), static_cast<u32>(big.size()), error));
    CHECK(r.blocks.out > before);
    CHECK(g_dos.unmount_archive(mounted.vol));
    CHECK_EQ(r.blocks.out, before);
}

// Dos is destroyed after the machine it ran on: an archive still mounted
// with written data must not give memory back to that machine.
void archive_with_written_data_outlives_the_machine() {
    Rig r;
    CHECK(mount(*g_second, "Second.lha").error == ArchiveError::None);
    std::vector<u8> data(100000, 0x5A);
    u32 error = 0;
    CHECK(g_dos.write_file("LH0:kept", data.data(), static_cast<u32>(data.size()), error));
    r.keep_mounted = true;
}
}

int main() {
    const std::vector<u8> hello = load("tests/fixtures/lha/lha_amiga_122/subdir.lzh");
    const std::vector<u8> second = load("tests/fixtures/lha/lha_amiga_122/lh5.lzh");
    g_hello = &hello;
    g_second = &second;
    mounts_reads_and_unmounts();
    unmount_gives_back_the_write_layer();
    units_and_names();
    archive_name_does_not_shadow_an_assign();
    archive_paths_name_shadowed_archives_by_device();
    device_proc_and_volume_names_follow_resolve();
    archive_file_is_kept();
    cache_gives_way_to_ram();
    archive_with_written_data_outlives_the_machine();
    return check::finish("test_archive_dos");
}
