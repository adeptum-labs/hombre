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

// Runs C/Version of the generated test disk, the way the kernel will: the
// disk is unpacked with the project's DMS code, read with its Amiga file
// system code, and the command runs on the translator with the real exec and
// dos. exec loads LIBS:hombretest.library through dos.
//
// The path of the disk comes in the environment, as HOMBRE_TEST_DISK (make
// test sets it); without it the test says so and passes.

#include "libs/dos/dos.hpp"
#include "libs/timer_device/timer_device.hpp"
#include "dms.hpp"
#include "guest_rig.hpp"
#include "ofs_writer.hpp"

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

using namespace guest_rig;
using namespace hombre;
using namespace hombre::m68k;

namespace {

constexpr u32 kStack = 0x8000;
constexpr u32 kFreeStart = 0x10000;
constexpr u64 kBlocks = 1000000;
constexpr usize kMaxImage = 80u * 22528u;  // an HD disk

Jit g_jit;
Exec g_exec;
TimerDevice g_timer;
Dos g_dos;
std::string g_console;

void console(void*, const u8* data, u32 bytes) {
    g_console.append(reinterpret_cast<const char*>(data), bytes);
}

std::vector<u8> read_file(const char* path) {
    std::vector<u8> data;
    std::FILE* f = std::fopen(path, "rb");
    CHECK(f != nullptr);
    u8 chunk[65536];
    usize got = 0;
    while ((got = std::fread(chunk, 1, sizeof chunk, f)) > 0) {
        data.insert(data.end(), chunk, chunk + got);
    }
    std::fclose(f);
    return data;
}

std::vector<u8> unpack_disk(const std::vector<u8>& dms) {
    CHECK(detect_disk_format(dms.data(), dms.size()) == DiskFormat::Dms);
    auto work = std::make_unique<DmsWork>();
    std::vector<u8> image(kMaxImage, 0);
    DmsInfo info{};
    CHECK(dms_unpack(dms.data(), dms.size(), image.data(), image.size(), *work, info) ==
          DmsError::Ok);
    image.resize(info.image_bytes);
    return image;
}

// The bytes of a file on the volume.
std::vector<u8> file_bytes(const AdfVolume& volume, const char* path) {
    DirEntry entry{};
    CHECK(adf_find(volume, path, entry) == FsError::Ok);
    CHECK(!entry.is_dir);
    std::vector<u8> out(entry.size);
    u32 got = 0;
    CHECK(adf_read(volume, entry, 0, out.data(), entry.size, got) == FsError::Ok);
    CHECK_EQ(got, entry.size);
    return out;
}

// The translator, exec and dos over one volume, with the log and the
// console captured.
class Rig : public GuestRig {
public:
    explicit Rig(const std::vector<u8>& image) : GuestRig(g_jit, g_exec), image_(image) {
        g_jit.set_address_mask(0x00FFFFFF);  // the 68000's 24-bit bus, as the kernel runs it
        g_console.clear();
        CHECK(g_exec.init(m, kFreeStart, kTestChipEnd, kTestGuestBytes));
        CHECK(g_timer.init(m, g_exec));
        CHECK(adf_mount(image_.data(), image_.size(), volume) == FsError::Ok);
        CHECK(g_dos.init(m, g_exec, volume, console, nullptr));
        m.cpu.a[7] = kStack;
    }

    AdfVolume volume{};

private:
    std::vector<u8> image_;
};

void version_command_prints_the_library_version(const std::vector<u8>& image) {
    Rig r(image);
    u32 result = 99;
    CHECK(g_dos.run_command("C:Version", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK(g_console == "Hombre test version 1\n");
    CHECK(g_lines.empty());
    // The library stays resident, and a second run finds it there.
    CHECK(g_dos.run_command("C:Version", "", result, kBlocks));
    CHECK_EQ(result, 0u);
    CHECK(g_console == "Hombre test version 1\nHombre test version 1\n");
    CHECK(g_lines.empty());
}

void version_command_fails_without_the_library(const std::vector<u8>& image) {
    AdfVolume source{};
    CHECK(adf_mount(image.data(), image.size(), source) == FsError::Ok);
    const std::vector<AdfFile> files = {{"C/Version", file_bytes(source, "C/Version")}};
    const std::vector<u8> bare = build_adf("HombreTest", false, files);
    Rig r(bare);
    u32 result = 0;
    CHECK(g_dos.run_command("C:Version", "", result, kBlocks));
    CHECK_EQ(result, 20u);
    CHECK(g_console == "Version: cannot open hombretest.library\n");
}

void the_other_files_are_unchanged(const std::vector<u8>& image) {
    Rig r(image);
    const std::vector<u8> startup = file_bytes(r.volume, "S/Startup-Sequence");
    CHECK(std::string(startup.begin(), startup.end()) ==
          "Echo \"Hombre test startup\"\nC:Version\n");
    const std::vector<u8> hello = file_bytes(r.volume, "Hello");
    CHECK(std::string(hello.begin(), hello.end()) == "Hello from the Hombre test disk.\n");
    const std::vector<u8> echo = file_bytes(r.volume, "C/Echo");
    CHECK_EQ(echo.size(), 600u);
    CHECK_EQ(echo[0], static_cast<u8>('A'));
    CHECK_EQ(echo[599], static_cast<u8>('A' + 599 % 26));
}

// What the corrupt-disk boot does: byte 100 of the file set to 0xFF. It
// lies in the first track's packed data, and the archive then fails with a
// track CRC error for track 0.
void the_corrupt_disk_byte_is_in_the_first_track(std::vector<u8> dms) {
    constexpr usize kFlipped = 100;
    constexpr usize kFirstTrack = 56;     // after the archive header
    constexpr usize kFirstTrackData = kFirstTrack + 20;  // after its header
    const usize packed = static_cast<usize>(dms[kFirstTrack + 6] << 8 | dms[kFirstTrack + 7]);
    CHECK(kFlipped >= kFirstTrackData);
    CHECK(kFlipped < kFirstTrackData + packed);
    CHECK(dms[kFlipped] != 0xFF);
    dms[kFlipped] = 0xFF;
    auto work = std::make_unique<DmsWork>();
    std::vector<u8> image(kMaxImage, 0);
    DmsInfo info{};
    CHECK(dms_unpack(dms.data(), dms.size(), image.data(), image.size(), *work, info) ==
          DmsError::TrackCrc);
    CHECK_EQ(info.failed_track, 0u);
}

}  // namespace

int main() {
    const char* path = std::getenv("HOMBRE_TEST_DISK");
    if (path == nullptr || *path == '\0') {
        std::printf("test_testdisk: skipping: set HOMBRE_TEST_DISK to the test disk\n");
        return 0;
    }
    const std::vector<u8> dms = read_file(path);
    const std::vector<u8> image = unpack_disk(dms);
    version_command_prints_the_library_version(image);
    version_command_fails_without_the_library(image);
    the_other_files_are_unchanged(image);
    the_corrupt_disk_byte_is_in_the_first_track(dms);
    return check::finish("test_testdisk");
}
