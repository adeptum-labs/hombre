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

#include "libs/exec/exec.hpp"
#include "hardware/rom_image.hpp"
#include "check.hpp"
#include "private_spaces.hpp"
#include "test_guest.hpp"

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <vector>

// A guest machine with exec in it, for the tests of exec and of patching.
namespace exec_rig {

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;

constexpr u32 kCode = 0x1000;
constexpr u32 kCall = 0x1800;
constexpr u32 kSub = 0x3000;
constexpr u32 kStack = 0x8000;
constexpr u32 kData = 0x9000;  // test structures up to 0xFFFF
constexpr u32 kFreeStart = 0x10000;
constexpr u32 kTaskMemEntry = 74;  // tc_MemEntry in a Task

// Static storage, as the kernel keeps them.
Jit g_jit;
Exec g_exec;
std::vector<std::string> g_lines;

void capture(const char* line) {
    g_lines.push_back(line);
}

bool logged(const std::string& text) {
    for (const std::string& line : g_lines) {
        if (line == text) {
            return true;
        }
    }
    return false;
}

bool logged_containing(const std::string& text) {
    for (const std::string& line : g_lines) {
        if (line.find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}

u16 disp(u32 offset) {
    return static_cast<u16>(0x10000 - offset);
}

// One memfd mapped twice for the code region, 16 MiB of guest memory, the
// Jit and exec initialised over them, the log captured.
class Rig {
public:
    explicit Rig(u32 first_free = kFreeStart, CpuModel model = CpuModel::M68000)
        : memory_(kTestGuestBytes) {
        guest_ = memory_.data();
        setup(first_free, model);
    }

    // Over memory the test owns: kTestGuestBytes of it readable and
    // writable from guest, such as the start of a reservation of the whole
    // 32-bit space.
    Rig(u8* guest, u32 first_free = kFreeStart, CpuModel model = CpuModel::M68000)
        : memory_(0) {
        guest_ = guest;
        setup(first_free, model);
    }

    // exec keeps the task, the loader and the idle hook across init: the next
    // rig starts without them.
    ~Rig() {
        // While the task host still says which processor this is.
        g_jit.set_reach_limit(0);
        g_exec.set_private_host(PrivateHost{}, 0);
        g_exec.set_this_task(0);
        g_exec.set_segment_loader(SegmentLoader{nullptr, nullptr});
        g_exec.set_idle_hook(IdleHook{nullptr, nullptr});
        g_exec.set_task_host(TaskHost{});
        g_exec.set_forbid_watch(ForbidWatch{});
        g_exec.set_reply_handler(0, nullptr, nullptr);
        m.reach = m68k::PrivateReach{};
        g_log = nullptr;
        munmap(rw_, kRegion);
        munmap(const_cast<u8*>(rx_), kRegion);
        close(fd_);
    }

    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    Machine m;

    CpuState& cpu() { return m.cpu; }
    u32 base() const { return g_exec.exec_base(); }

    void put8(u32 at, u32 v) { guest_[at] = static_cast<u8>(v); }

    void put16(u32 at, u32 v) {
        put8(at, v >> 8);
        put8(at + 1, v);
    }

    void put32(u32 at, u32 v) {
        put16(at, v >> 16);
        put16(at + 2, v);
    }

    u32 get8(u32 at) const { return guest_[at]; }
    u32 get16(u32 at) const { return (get8(at) << 8) | get8(at + 1); }
    u32 get32(u32 at) const { return (get16(at) << 16) | get16(at + 2); }

    u32 code(u32 at, std::initializer_list<u16> words) {
        for (u16 w : words) {
            put16(at, w);
            at += 2;
        }
        return at;
    }

    u32 str(u32 at, const char* s) {
        for (usize i = 0; i <= std::strlen(s); ++i) {
            put8(at + static_cast<u32>(i), static_cast<u8>(s[i]));
        }
        return at;
    }

    std::string read_str(u32 at) const {
        std::string s;
        while (guest_[at] != 0) {
            s += static_cast<char>(guest_[at++]);
        }
        return s;
    }

    ExitReason go(u32 pc = kCode, u64 max_blocks = 1000000) {
        m.cpu.pc = pc;
        return g_jit.run(max_blocks);
    }

    // JSR -offset(A6) with A6 = lib, from hand-written 68000 code.
    ExitReason call(u32 lib, u32 offset) {
        code(kCall, {0x4EAE, disp(offset), 0x4EF8, 0x0400});  // JSR -offset(A6) ; JMP $400.w
        g_jit.flush();
        m.cpu.a[6] = lib;
        return go(kCall);
    }

    ExitReason exec(u32 offset) { return call(base(), offset); }

    // The bytes between MH_LOWER and MH_UPPER of the memory headers whose
    // attributes contain every bit of attributes.
    u32 region_bytes(u32 attributes) const {
        u32 total = 0;
        for (u32 header : walk(g_exec.exec_base() + MemList)) {
            if ((get16(header + MH_ATTRIBUTES) & attributes) == attributes) {
                total += get32(header + MH_UPPER) - get32(header + MH_LOWER);
            }
        }
        return total;
    }

    // The free chunks of exec's first memory header, the fast memory, as
    // (address, bytes).
    std::vector<std::pair<u32, u32>> chunks() const {
        const u32 header = get32(g_exec.exec_base() + MemList + LH_HEAD);
        std::vector<std::pair<u32, u32>> out;
        for (u32 c = get32(header + MH_FIRST); c != 0 && out.size() < 1000; c = get32(c)) {
            out.emplace_back(c, get32(c + MC_BYTES));
        }
        return out;
    }

    // Builds an empty List at the address.
    void new_list(u32 list) {
        put32(list + LH_HEAD, list + LH_TAIL);
        put32(list + LH_TAIL, 0);
        put32(list + LH_TAILPRED, list + LH_HEAD);
        put8(list + LH_TYPE, 0);
    }

    // A Node with the priority and a name stored at name_at.
    void node(u32 at, i64 pri, u32 name_at, const char* name) {
        for (u32 i = 0; i < LN_SIZE; ++i) {
            put8(at + i, 0);
        }
        put8(at + LN_PRI, static_cast<u32>(pri) & 0xFF);
        put32(at + LN_NAME, str(name_at, name));
    }

    // The node addresses from head to tail, checking the back links.
    std::vector<u32> walk(u32 list) const {
        std::vector<u32> out;
        u32 pred = list;
        for (u32 n = get32(list + LH_HEAD); get32(n + LN_SUCC) != 0 && out.size() < 1000;
             n = get32(n + LN_SUCC)) {
            CHECK_EQ(get32(n + LN_PRED), pred);
            out.push_back(n);
            pred = n;
        }
        CHECK_EQ(get32(list + LH_TAILPRED), pred);
        return out;
    }

private:
    void setup(u32 first_free, CpuModel model) {
        fd_ = memfd_create("exec", 0);
        CHECK(fd_ >= 0);
        CHECK(ftruncate(fd_, static_cast<off_t>(kRegion)) == 0);
        void* rw = mmap(nullptr, kRegion, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        void* rx = mmap(nullptr, kRegion, PROT_READ | PROT_EXEC, MAP_SHARED, fd_, 0);
        CHECK(rw != MAP_FAILED);
        CHECK(rx != MAP_FAILED);
        rw_ = static_cast<u8*>(rw);
        rx_ = static_cast<const u8*>(rx);
        m.cpu = CpuState{};
        m.mem = GuestMemory{guest_, kTestGuestBytes};
        m.jit = nullptr;
        CHECK(g_jit.init(CodeRegion{rw_, rx_, kRegion}, m));
        g_jit.set_cpu_model(model);
        g_lines.clear();
        g_log = capture;
        CHECK(g_exec.init(m, first_free, kTestChipEnd, kTestGuestBytes));
        CHECK(install_system_vectors(m.mem));
        m.cpu.a[7] = kStack;
    }

    static constexpr usize kRegion = 1 << 20;
    u8* guest_ = nullptr;
    std::vector<u8> memory_;
    int fd_ = -1;
    u8* rw_ = nullptr;
    const u8* rx_ = nullptr;
};

}  // namespace exec_rig
