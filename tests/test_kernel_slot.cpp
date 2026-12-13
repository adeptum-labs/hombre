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
#include "kernel_slot.hpp"

#include <cstring>
#include <vector>

using namespace hombre;
using namespace hombre::kernel_slot;

namespace {

void put(std::vector<u8>& b, u64 at, u64 value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) {
        b[at + i] = static_cast<u8>(value >> (8 * i));
    }
}

// A kernel ELF the loaders accept: one segment at 1 MiB in the kernel
// window, the entry at its start, 0x1000 bytes of code after the headers.
std::vector<u8> kernel_elf(u64 paddr = 0x100000) {
    constexpr u64 header = 64;
    constexpr u64 phdr = 56;
    std::vector<u8> b(header + phdr + 0x1000, 0);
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
    for (u64 i = header + phdr; i < b.size(); ++i) {
        b[i] = static_cast<u8>(i * 7);
    }
    return b;
}

u32 crc_of(const std::vector<u8>& b) {
    return pc_partitions_detail::crc32(b.data(), b.size());
}

// HOMBRE.KRN as the dev link writes it: the header, the ELF, and zeroes up
// to the slot's full size, or cut at `size` bytes when given.
std::vector<u8> slot_file(const std::vector<u8>& elf, u32 size = kFileBytes) {
    std::vector<u8> file(size, 0);
    u8 header[kHeaderBytes];
    encode_header(header, static_cast<u32>(elf.size()), crc_of(elf));
    std::memcpy(file.data(), header, kHeaderBytes);
    const usize room = size - kHeaderBytes;
    std::memcpy(file.data() + kHeaderBytes, elf.data(), elf.size() < room ? elf.size() : room);
    return file;
}

// A loader around a file held in memory, which records what was asked.
struct FakeLoader {
    bool present = true;
    std::vector<u8> file;
    bool shift = false;
    bool key = false;
    bool fail_reads = false;
    bool no_memory = false;

    u32 reads = 0;
    u32 prompts = 0;
    u32 allocations = 0;
    u32 releases = 0;
    std::vector<u8> buffer;

    static FakeLoader& of(void* ctx) { return *static_cast<FakeLoader*>(ctx); }

    static bool find(void* ctx, u32& file_bytes) {
        FakeLoader& self = of(ctx);
        file_bytes = static_cast<u32>(self.file.size());
        return self.present;
    }

    static bool read(void* ctx, u32 offset, u8* out, u32 bytes) {
        FakeLoader& self = of(ctx);
        ++self.reads;
        if (self.fail_reads || offset > self.file.size() || bytes > self.file.size() - offset) {
            return false;
        }
        std::memcpy(out, self.file.data() + offset, bytes);
        return true;
    }

    static u8* allocate(void* ctx, u32 bytes) {
        FakeLoader& self = of(ctx);
        if (self.no_memory) {
            return nullptr;
        }
        ++self.allocations;
        self.buffer.assign(bytes, 0xEE);
        return self.buffer.data();
    }

    static void release(void* ctx, u8* buffer, u32 bytes) {
        FakeLoader& self = of(ctx);
        CHECK(buffer == self.buffer.data());
        CHECK_EQ(bytes, static_cast<u32>(self.buffer.size()));
        ++self.releases;
    }

    static bool shift_held(void* ctx) { return of(ctx).shift; }

    static bool wait_for_key(void* ctx) {
        FakeLoader& self = of(ctx);
        ++self.prompts;
        return self.key;
    }

    SlotIo io() { return SlotIo{this, &find, &read, &allocate, &release, &shift_held, &wait_for_key}; }
};

void encoded_header_checks() {
    u8 header[kHeaderBytes];
    encode_header(header, 0x123456, 0xCAFEF00D);
    u32 bytes = 0;
    u32 crc = 0;
    CHECK(check_header(header, kFileBytes, bytes, crc) == SlotError::Ok);
    CHECK_EQ(bytes, 0x123456u);
    CHECK_EQ(crc, 0xCAFEF00Du);
    CHECK(std::memcmp(header, "HOMBRKRN", 8) == 0);
    CHECK_EQ(header[8], 1);
    for (u32 i = 28; i < kHeaderBytes; ++i) {
        CHECK_EQ(header[i], 0);
    }
}

void every_changed_byte_is_refused() {
    for (u32 i = 0; i < 28; ++i) {
        u8 header[kHeaderBytes];
        encode_header(header, 0x1000, 0x11223344);
        header[i] ^= 0x01;
        u32 bytes = 1;
        u32 crc = 1;
        CHECK(check_header(header, kFileBytes, bytes, crc) != SlotError::Ok);
        CHECK_EQ(bytes, 0u);
        CHECK_EQ(crc, 0u);
    }
}

void sizes_out_of_range_are_refused() {
    u8 header[kHeaderBytes];
    u32 bytes = 0;
    u32 crc = 0;
    encode_header(header, 0, 0);
    CHECK(check_header(header, kFileBytes, bytes, crc) == SlotError::BadSize);
    encode_header(header, kElfMaxBytes + 1, 0);
    CHECK(check_header(header, kFileBytes + 1, bytes, crc) == SlotError::BadSize);
    encode_header(header, kElfMaxBytes, 0);
    CHECK(check_header(header, kFileBytes, bytes, crc) == SlotError::Ok);
}

void a_short_file_is_refused() {
    u8 header[kHeaderBytes];
    u32 bytes = 0;
    u32 crc = 0;
    encode_header(header, 0x1000, 0);
    CHECK(check_header(header, kHeaderBytes + 0x1000, bytes, crc) == SlotError::Ok);
    CHECK(check_header(header, kHeaderBytes + 0xFFF, bytes, crc) == SlotError::BadSize);
    CHECK(check_header(header, 100, bytes, crc) == SlotError::BadSize);
}

void a_cleared_header_has_no_magic() {
    const u8 header[kHeaderBytes] = {};
    u32 bytes = 0;
    u32 crc = 0;
    CHECK(check_header(header, kFileBytes, bytes, crc) == SlotError::NoMagic);
}

void another_version_is_refused() {
    u8 header[kHeaderBytes];
    encode_header(header, 0x1000, 0);
    header[8] = 2;
    detail::put32(header + 24, pc_partitions_detail::crc32(header, 24));
    u32 bytes = 0;
    u32 crc = 0;
    CHECK(check_header(header, kFileBytes, bytes, crc) == SlotError::BadVersion);
    header[8] = 1;
    header[20] = 1;
    detail::put32(header + 24, pc_partitions_detail::crc32(header, 24));
    CHECK(check_header(header, kFileBytes, bytes, crc) == SlotError::BadVersion);
}

void every_error_has_a_text() {
    for (u32 e = 0; e <= static_cast<u32>(SlotError::BadLayout); ++e) {
        const char* text = to_string(static_cast<SlotError>(e));
        CHECK(text != nullptr);
        CHECK(std::strcmp(text, "unknown error") != 0);
    }
    CHECK(std::strcmp(to_string(SlotError::BadCrc), "kernel CRC differs") == 0);
}

void a_valid_slot_is_booted() {
    const std::vector<u8> elf = kernel_elf();
    FakeLoader loader;
    loader.file = slot_file(elf);
    const Outcome out = choose_kernel(loader.io());
    CHECK(out.choice == Choice::Slot);
    CHECK(out.error == SlotError::Ok);
    CHECK(out.elf == loader.buffer.data());
    CHECK_EQ(out.elf_bytes, static_cast<u32>(elf.size()));
    CHECK(std::memcmp(out.elf, elf.data(), elf.size()) == 0);
    CHECK_EQ(loader.prompts, 1u);
    CHECK_EQ(loader.releases, 0u);
}

void no_slot_means_kernel_elf_without_a_prompt() {
    FakeLoader loader;
    loader.present = false;
    const Outcome out = choose_kernel(loader.io());
    CHECK(out.choice == Choice::NoSlot);
    CHECK(out.elf == nullptr);
    CHECK_EQ(loader.reads, 0u);
    CHECK_EQ(loader.prompts, 0u);
}

void shift_at_the_start_leaves_the_slot_unread() {
    FakeLoader loader;
    loader.file = slot_file(kernel_elf());
    loader.shift = true;
    const Outcome out = choose_kernel(loader.io());
    CHECK(out.choice == Choice::KernelElfChosen);
    CHECK(out.elf == nullptr);
    CHECK_EQ(loader.reads, 0u);
    CHECK_EQ(loader.prompts, 0u);
}

void without_a_shift_reading_the_slot_is_still_used() {
    FakeLoader loader;
    loader.file = slot_file(kernel_elf());
    SlotIo io = loader.io();
    io.shift_held = nullptr;
    CHECK(choose_kernel(io).choice == Choice::Slot);
}

void a_key_in_the_window_picks_kernel_elf() {
    FakeLoader loader;
    loader.file = slot_file(kernel_elf());
    loader.key = true;
    const Outcome out = choose_kernel(loader.io());
    CHECK(out.choice == Choice::KernelElfChosen);
    CHECK(out.elf == nullptr);
    CHECK_EQ(loader.prompts, 1u);
    CHECK_EQ(loader.releases, 1u);
}

// Runs choose_kernel over the file and expects KERNEL.ELF for `error`, with
// no prompt and nothing kept.
void expect_invalid(FakeLoader& loader, SlotError error) {
    const Outcome out = choose_kernel(loader.io());
    CHECK(out.choice == Choice::Invalid);
    CHECK(out.error == error);
    CHECK(out.elf == nullptr);
    CHECK_EQ(out.elf_bytes, 0u);
    CHECK_EQ(loader.prompts, 0u);
    CHECK_EQ(loader.releases, loader.allocations);
}

void a_corrupt_header_falls_back() {
    FakeLoader loader;
    loader.file = slot_file(kernel_elf());
    loader.file[13] ^= 0x40;
    expect_invalid(loader, SlotError::BadHeaderCrc);
    CHECK_EQ(loader.allocations, 0u);
}

void a_cleared_slot_falls_back() {
    FakeLoader loader;
    loader.file = slot_file(kernel_elf());
    std::memset(loader.file.data(), 0, kHeaderBytes);
    expect_invalid(loader, SlotError::NoMagic);
}

void a_corrupt_elf_falls_back() {
    FakeLoader loader;
    loader.file = slot_file(kernel_elf());
    loader.file[4096] ^= 0xFF;
    expect_invalid(loader, SlotError::BadCrc);
    CHECK_EQ(loader.allocations, 1u);
}

void a_file_shorter_than_its_header_says_falls_back() {
    const std::vector<u8> elf = kernel_elf();
    FakeLoader loader;
    loader.file = slot_file(elf, kHeaderBytes + static_cast<u32>(elf.size()) - 1);
    expect_invalid(loader, SlotError::BadSize);
}

void a_file_shorter_than_a_header_falls_back() {
    FakeLoader loader;
    loader.file.assign(100, 0);
    expect_invalid(loader, SlotError::NoMagic);
    CHECK_EQ(loader.reads, 0u);
}

void a_read_error_falls_back() {
    FakeLoader loader;
    loader.file = slot_file(kernel_elf());
    loader.fail_reads = true;
    expect_invalid(loader, SlotError::ReadError);
}

void a_read_error_in_the_elf_falls_back() {
    FakeLoader loader;
    loader.file = slot_file(kernel_elf());
    // The header reads, the ELF behind it does not.
    struct HeaderOnly {
        static bool read(void* ctx, u32 offset, u8* out, u32 bytes) {
            return offset == 0 && FakeLoader::read(ctx, offset, out, bytes);
        }
    };
    SlotIo io = loader.io();
    io.read = &HeaderOnly::read;
    const Outcome out = choose_kernel(io);
    CHECK(out.choice == Choice::Invalid);
    CHECK(out.error == SlotError::ReadError);
    CHECK(out.elf == nullptr);
    CHECK_EQ(loader.prompts, 0u);
    CHECK_EQ(loader.releases, 1u);
}

void no_memory_falls_back() {
    FakeLoader loader;
    loader.file = slot_file(kernel_elf());
    loader.no_memory = true;
    expect_invalid(loader, SlotError::NoMemory);
}

void an_elf_that_is_no_kernel_falls_back() {
    std::vector<u8> elf = kernel_elf();
    elf[18] = 3;  // EM_386
    FakeLoader loader;
    loader.file = slot_file(elf);
    expect_invalid(loader, SlotError::BadElf);
}

void a_kernel_past_the_window_falls_back() {
    FakeLoader loader;
    loader.file = slot_file(kernel_elf(kKernelWindowSize - 0x1000));
    expect_invalid(loader, SlotError::BadLayout);
}

}

int main() {
    encoded_header_checks();
    every_changed_byte_is_refused();
    sizes_out_of_range_are_refused();
    a_short_file_is_refused();
    a_cleared_header_has_no_magic();
    another_version_is_refused();
    every_error_has_a_text();
    a_valid_slot_is_booted();
    no_slot_means_kernel_elf_without_a_prompt();
    shift_at_the_start_leaves_the_slot_unread();
    without_a_shift_reading_the_slot_is_still_used();
    a_key_in_the_window_picks_kernel_elf();
    a_corrupt_header_falls_back();
    a_cleared_slot_falls_back();
    a_corrupt_elf_falls_back();
    a_file_shorter_than_its_header_says_falls_back();
    a_file_shorter_than_a_header_falls_back();
    a_read_error_falls_back();
    a_read_error_in_the_elf_falls_back();
    no_memory_falls_back();
    an_elf_that_is_no_kernel_falls_back();
    a_kernel_past_the_window_falls_back();
    return check::finish("test_kernel_slot");
}
