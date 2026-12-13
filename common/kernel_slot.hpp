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

#pragma once

#include "elf.hpp"
#include "kernel_image.hpp"
#include "pc_partitions.hpp"
#include "types.hpp"

namespace hombre::kernel_slot {

// HOMBRE.KRN: a kernel the dev link saved, preferred by both loaders over
// KERNEL.ELF. A 512-byte header, then the ELF. The header's last write
// makes the file valid; until then, or when the ELF's CRC does not match,
// the loaders use KERNEL.ELF.
inline constexpr char kFileName[] = "HOMBRE.KRN";
inline constexpr u32 kHeaderBytes = 512;
inline constexpr u32 kElfMaxBytes = 12u << 20;
inline constexpr u32 kFileBytes = kHeaderBytes + kElfMaxBytes;
inline constexpr u32 kVersion = 1;
inline constexpr u8 kMagic[8] = {'H', 'O', 'M', 'B', 'R', 'K', 'R', 'N'};

namespace detail {

// The header bytes its own CRC covers.
inline constexpr u32 kCheckedBytes = 24;

inline void put32(u8* out, u32 value) {
    out[0] = static_cast<u8>(value);
    out[1] = static_cast<u8>(value >> 8);
    out[2] = static_cast<u8>(value >> 16);
    out[3] = static_cast<u8>(value >> 24);
}

}

// Bytes 0..7 magic, 8 version, 12 ELF bytes, 16 ELF CRC-32, 20 zero, 24 the
// CRC-32 of bytes 0..23; the rest zero. Little-endian. A header with
// elf_bytes 0 is never valid: it is what clearing the slot leaves, although
// clearing writes an all-zero sector.
inline void encode_header(u8 (&out)[kHeaderBytes], u32 elf_bytes, u32 elf_crc) {
    for (u32 i = 0; i < kHeaderBytes; ++i) {
        out[i] = 0;
    }
    for (u32 i = 0; i < sizeof kMagic; ++i) {
        out[i] = kMagic[i];
    }
    detail::put32(out + 8, kVersion);
    detail::put32(out + 12, elf_bytes);
    detail::put32(out + 16, elf_crc);
    detail::put32(out + 24, pc_partitions_detail::crc32(out, detail::kCheckedBytes));
}

// Why a loader does not boot HOMBRE.KRN. The first five concern the header,
// the rest the ELF behind it.
enum class SlotError : u8 {
    Ok,
    NoMagic,
    BadVersion,
    BadHeaderCrc,
    BadSize,
    ReadError,
    NoMemory,
    BadCrc,
    BadElf,
    BadLayout,
};

inline const char* to_string(SlotError e) {
    switch (e) {
    case SlotError::Ok:
        return "ok";
    case SlotError::NoMagic:
        return "no header";
    case SlotError::BadVersion:
        return "unknown version";
    case SlotError::BadHeaderCrc:
        return "header CRC differs";
    case SlotError::BadSize:
        return "bad size";
    case SlotError::ReadError:
        return "read error";
    case SlotError::NoMemory:
        return "no memory";
    case SlotError::BadCrc:
        return "kernel CRC differs";
    case SlotError::BadElf:
        return "not a kernel ELF";
    case SlotError::BadLayout:
        return "kernel outside the kernel window";
    }
    return "unknown error";
}

// Checks the header of a file of file_bytes and gives the ELF's size and
// CRC from it.
inline SlotError check_header(const u8* header, u32 file_bytes, u32& elf_bytes, u32& elf_crc) {
    using pc_partitions_detail::le32;
    elf_bytes = 0;
    elf_crc = 0;
    for (u32 i = 0; i < sizeof kMagic; ++i) {
        if (header[i] != kMagic[i]) {
            return SlotError::NoMagic;
        }
    }
    if (le32(header + 24) != pc_partitions_detail::crc32(header, detail::kCheckedBytes)) {
        return SlotError::BadHeaderCrc;
    }
    if (le32(header + 8) != kVersion || le32(header + 20) != 0) {
        return SlotError::BadVersion;
    }
    const u32 bytes = le32(header + 12);
    if (bytes == 0 || bytes > kElfMaxBytes || file_bytes < kHeaderBytes ||
        bytes > file_bytes - kHeaderBytes) {
        return SlotError::BadSize;
    }
    elf_bytes = bytes;
    elf_crc = le32(header + 16);
    return SlotError::Ok;
}

// What a loader boots, as choose_kernel decides it.
enum class Choice : u8 {
    NoSlot,          // no HOMBRE.KRN: KERNEL.ELF, with nothing to say
    Slot,            // the ELF from HOMBRE.KRN
    Invalid,         // HOMBRE.KRN is unusable: KERNEL.ELF
    KernelElfChosen, // Shift or a key asked for KERNEL.ELF
};

// How a loader reaches HOMBRE.KRN, its memory and its keys.
struct SlotIo {
    void* ctx;
    // Looks HOMBRE.KRN up; false when it is missing or cannot be opened.
    bool (*find)(void* ctx, u32& file_bytes);
    // Reads exactly `bytes` at `offset` of the file; false otherwise.
    bool (*read)(void* ctx, u32 offset, u8* out, u32 bytes);
    // Room for `bytes`, or nullptr.
    u8* (*allocate)(void* ctx, u32 bytes);
    // Gives back what allocate returned.
    void (*release)(void* ctx, u8* buffer, u32 bytes);
    // True while Shift is held; nullptr where the loader cannot tell.
    bool (*shift_held)(void* ctx);
    // Shows the prompt and waits up to 1 s; true when a key, or Shift,
    // asks for KERNEL.ELF.
    bool (*wait_for_key)(void* ctx);
};

struct Outcome {
    Choice choice = Choice::NoSlot;
    SlotError error = SlotError::Ok; // why, for Invalid
    u8* elf = nullptr;               // the ELF, for Slot
    u32 elf_bytes = 0;
};

// Checks a whole ELF read from the slot: its CRC, and that a loader can
// place it as a kernel.
inline SlotError check_elf(const u8* elf, u32 elf_bytes, u32 elf_crc) {
    if (pc_partitions_detail::crc32(elf, elf_bytes) != elf_crc) {
        return SlotError::BadCrc;
    }
    ElfImage image{};
    if (parse_elf(elf, elf_bytes, image) != ElfError::Ok) {
        return SlotError::BadElf;
    }
    if (check_kernel_layout(image) != KernelLayoutError::Ok) {
        return SlotError::BadLayout;
    }
    return SlotError::Ok;
}

// Decides between HOMBRE.KRN and KERNEL.ELF, the same way in both loaders:
//   - no slot, or Shift held from the start: KERNEL.ELF, the slot unread;
//   - the slot read and checked whole (header, size, CRC, an ELF a loader
//     can place), else KERNEL.ELF;
//   - only then the prompt, where a key or Shift picks KERNEL.ELF.
// Whatever the slot fails on, the result is KERNEL.ELF, and the memory the
// slot took is given back.
inline Outcome choose_kernel(const SlotIo& io) {
    Outcome out{};
    u32 file_bytes = 0;
    if (!io.find(io.ctx, file_bytes)) {
        return out;
    }
    if (io.shift_held != nullptr && io.shift_held(io.ctx)) {
        out.choice = Choice::KernelElfChosen;
        return out;
    }
    out.choice = Choice::Invalid;
    u8 header[kHeaderBytes];
    if (file_bytes < kHeaderBytes || !io.read(io.ctx, 0, header, kHeaderBytes)) {
        out.error = file_bytes < kHeaderBytes ? SlotError::NoMagic : SlotError::ReadError;
        return out;
    }
    u32 elf_bytes = 0;
    u32 elf_crc = 0;
    out.error = check_header(header, file_bytes, elf_bytes, elf_crc);
    if (out.error != SlotError::Ok) {
        return out;
    }
    u8* elf = io.allocate(io.ctx, elf_bytes);
    if (elf == nullptr) {
        out.error = SlotError::NoMemory;
        return out;
    }
    out.error = io.read(io.ctx, kHeaderBytes, elf, elf_bytes) ? check_elf(elf, elf_bytes, elf_crc)
                                                               : SlotError::ReadError;
    if (out.error == SlotError::Ok && io.wait_for_key(io.ctx)) {
        out.choice = Choice::KernelElfChosen;
    } else if (out.error == SlotError::Ok) {
        out.choice = Choice::Slot;
        out.elf = elf;
        out.elf_bytes = elf_bytes;
        return out;
    }
    io.release(io.ctx, elf, elf_bytes);
    return out;
}

}
