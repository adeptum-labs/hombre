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

#include "check.hpp"
#include "m68k_jit.hpp"
#include "test_guest.hpp"

#include <initializer_list>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

// A machine of one processor that runs small programs, on a 68020 unless
// asked for a 68000. One rig at a time: they share the translator.

constexpr hombre::u32 kCode = 0x1000;
constexpr hombre::u32 kData = 0x4000;
constexpr hombre::u32 kStack = 0x8000;
constexpr hombre::u16 kX = 0x10;
constexpr hombre::u16 kN = 0x08;
constexpr hombre::u16 kZ = 0x04;
constexpr hombre::u16 kV = 0x02;
constexpr hombre::u16 kC = 0x01;

// Static storage, as the kernel keeps it.
inline hombre::m68k::Jit g_jit020;

// One memfd mapped twice, writable and executable.
class CodePages020 {
public:
    explicit CodePages020(hombre::usize bytes) : bytes_(bytes) {
        fd_ = memfd_create("m68k-jit020", 0);
        CHECK(fd_ >= 0);
        CHECK(ftruncate(fd_, static_cast<off_t>(bytes_)) == 0);
        void* rw = mmap(nullptr, bytes_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        void* rx = mmap(nullptr, bytes_, PROT_READ | PROT_EXEC, MAP_SHARED, fd_, 0);
        CHECK(rw != MAP_FAILED);
        CHECK(rx != MAP_FAILED);
        rw_ = static_cast<hombre::u8*>(rw);
        rx_ = static_cast<const hombre::u8*>(rx);
    }

    ~CodePages020() {
        munmap(rw_, bytes_);
        munmap(const_cast<hombre::u8*>(rx_), bytes_);
        close(fd_);
    }

    CodePages020(const CodePages020&) = delete;
    CodePages020& operator=(const CodePages020&) = delete;

    hombre::m68k::CodeRegion region() const { return {rw_, rx_, bytes_}; }

private:
    hombre::usize bytes_;
    int fd_ = -1;
    hombre::u8* rw_ = nullptr;
    const hombre::u8* rx_ = nullptr;
};

class Rig020 {
public:
    explicit Rig020(hombre::m68k::CpuModel model = hombre::m68k::CpuModel::M68020,
                    hombre::usize region_bytes = 1 << 20)
        : code_(region_bytes), memory_(kTestGuestBytes) {
        m.cpu = hombre::m68k::CpuState{};
        m.mem = hombre::m68k::GuestMemory{memory_.data(), kTestGuestBytes};
        m.jit = nullptr;
        CHECK(g_jit020.init(code_.region(), m));
        g_jit020.set_cpu_model(model);
        m.cpu.a[7] = kStack;
    }

    Rig020(const Rig020&) = delete;
    Rig020& operator=(const Rig020&) = delete;

    hombre::m68k::Machine m;

    hombre::m68k::CpuState& cpu() { return m.cpu; }

    void put8(hombre::u32 at, hombre::u32 v) { memory_[at] = static_cast<hombre::u8>(v); }

    void put16(hombre::u32 at, hombre::u32 v) {
        put8(at, v >> 8);
        put8(at + 1, v);
    }

    void put32(hombre::u32 at, hombre::u32 v) {
        put16(at, v >> 16);
        put16(at + 2, v);
    }

    hombre::u32 get8(hombre::u32 at) const { return memory_[at]; }
    hombre::u32 get16(hombre::u32 at) const { return (get8(at) << 8) | get8(at + 1); }
    hombre::u32 get32(hombre::u32 at) const { return (get16(at) << 16) | get16(at + 2); }

    // Writes the words at the address and returns the address after them.
    hombre::u32 code(hombre::u32 at, std::initializer_list<hombre::u16> words) {
        for (hombre::u16 w : words) {
            put16(at, w);
            at += 2;
        }
        return at;
    }

    // The words, then JMP $400.w (the Halt stub), at the address.
    hombre::u32 program(hombre::u32 at, std::initializer_list<hombre::u16> words) {
        at = code(at, words);
        return code(at, {0x4EF8, 0x0400});
    }

    hombre::m68k::ExitReason go(hombre::u32 pc = kCode, hombre::u64 max_blocks = 100000) {
        m.cpu.pc = pc;
        m.cpu.exit = hombre::m68k::ExitReason::None;
        return g_jit020.run(max_blocks);
    }

private:
    CodePages020 code_;
    std::vector<hombre::u8> memory_;
};
