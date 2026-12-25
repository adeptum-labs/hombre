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
#include "check.hpp"
#include "private_spaces.hpp"
#include "test_guest.hpp"

#include <initializer_list>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>
#include <vector>

// What the tests that run guest code set up alike.
namespace guest_rig {

using namespace hombre;
using namespace hombre::m68k;
using namespace hombre::ndk;

// The lines logged since the last rig was made.
inline std::vector<std::string> g_lines;

inline void capture(const char* line) {
    g_lines.push_back(line);
}

inline bool logged(const std::string& text) {
    for (const std::string& line : g_lines) {
        if (line == text) {
            return true;
        }
    }
    return false;
}

inline bool logged_containing(const std::string& text) {
    for (const std::string& line : g_lines) {
        if (line.find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}

// The d16 of a JSR d16(A6) to the vector at -offset.
inline u16 disp(u32 offset) {
    return static_cast<u16>(0x10000 - offset);
}

// One memfd mapped twice, writable and executable.
class CodePages {
public:
    explicit CodePages(usize bytes) : bytes_(bytes) {
        fd_ = memfd_create("code", 0);
        CHECK(fd_ >= 0);
        CHECK(ftruncate(fd_, static_cast<off_t>(bytes_)) == 0);
        void* rw = mmap(nullptr, bytes_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        void* rx = mmap(nullptr, bytes_, PROT_READ | PROT_EXEC, MAP_SHARED, fd_, 0);
        CHECK(rw != MAP_FAILED);
        CHECK(rx != MAP_FAILED);
        rw_ = static_cast<u8*>(rw);
        rx_ = static_cast<const u8*>(rx);
    }

    ~CodePages() {
        munmap(rw_, bytes_);
        munmap(const_cast<u8*>(rx_), bytes_);
        close(fd_);
    }

    CodePages(const CodePages&) = delete;
    CodePages& operator=(const CodePages&) = delete;

    CodeRegion region() const { return CodeRegion{rw_, rx_, bytes_}; }

private:
    usize bytes_;
    int fd_ = -1;
    u8* rw_ = nullptr;
    const u8* rx_ = nullptr;
};

// Guest memory and what reads and writes it: kTestGuestBytes of its own, or
// memory the test owns.
class GuestBytes {
public:
    GuestBytes() : memory_(kTestGuestBytes), guest_(memory_.data()) {}
    explicit GuestBytes(u8* guest) : guest_(guest) {}

    GuestBytes(const GuestBytes&) = delete;
    GuestBytes& operator=(const GuestBytes&) = delete;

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

    // Writes the words at the address and returns the address after them.
    u32 code(u32 at, std::initializer_list<u16> words) {
        for (u16 w : words) {
            put16(at, w);
            at += 2;
        }
        return at;
    }

    u32 str(u32 at, const std::string& s) {
        for (usize i = 0; i <= s.size(); ++i) {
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

    // Tag items (tag, data) from at on.
    u32 tags(u32 at, std::initializer_list<std::pair<u32, u32>> items) {
        u32 p = at;
        for (const auto& [tag, data] : items) {
            put32(p, tag);
            put32(p + 4, data);
            p += 8;
        }
        return at;
    }

private:
    std::vector<u8> memory_;

protected:
    u8* const guest_;
};

// A machine with the Jit initialised over it and the log captured. The rig
// of a test derives from it and initialises exec itself, after what has to be
// set before that, such as a task host.
class GuestRig : public GuestBytes {
public:
    GuestRig(Jit& jit, Exec& exec) : jit_(jit), exec_(exec) {
        start(GuestMemory{guest_, kTestGuestBytes});
    }

    // Over memory the test owns, which must outlive the rig.
    GuestRig(Jit& jit, Exec& exec, const GuestMemory& mem)
        : GuestBytes(mem.base), jit_(jit), exec_(exec) {
        start(mem);
    }

    // exec keeps the task, the loader and the hooks across init: the next
    // rig starts without them.
    ~GuestRig() {
        // While the task host still says which processor this is.
        jit_.set_reach_limit(0);
        exec_.set_private_host(PrivateHost{}, 0);
        exec_.set_this_task(0);
        exec_.set_segment_loader(SegmentLoader{nullptr, nullptr});
        exec_.set_idle_hook(IdleHook{nullptr, nullptr});
        exec_.set_task_host(TaskHost{});
        exec_.set_forbid_watch(ForbidWatch{});
        exec_.set_reply_handler(0, nullptr, nullptr);
        exec_.set_message_hook(MessageHook{nullptr, nullptr});
        exec_.set_high_figures_source(HighFiguresSource{});
        exec_.set_rescue_source(nullptr, nullptr);
        exec_.set_end_hook(nullptr, nullptr);
        g_log = nullptr;
    }

    Machine m;

    CpuState& cpu() { return m.cpu; }

    // Puts a patch on RawDoFmt that gives the character routine a '=' before
    // the text the function itself makes.
    void mark_formatted_text() {
        // MOVEM.L D0/A0-A1,-(SP) ; MOVEQ #'=',D0 ; JSR (A2) ;
        // MOVEM.L (SP)+,D0/A0-A1 ; JMP old.l
        const u32 patch = exec_.raw_alloc(32, MEMF_PUBLIC);
        CHECK(patch != 0);
        const u32 jump = code(
            patch, {0x48E7, 0x80C0, 0x703D, 0x4E92, 0x4CDF, 0x0301, 0x4EF9});
        LibraryCall args;
        args.a[1] = exec_.exec_base();
        args.a[0] = 0u - exec_lvo::RawDoFmt;
        args.d[0] = patch;
        u32 old = 0;
        CHECK(exec_.call_library(exec_.exec_base(), exec_lvo::SetFunction, args, old));
        put32(jump, old);
        jit_.flush();
    }

    // Makes a Task at the address, the one the test runs as.
    void run_as_task(u32 task) {
        for (u32 i = 0; i < TC_SIZE; ++i) {
            put8(task + i, 0);
        }
        put8(task + LN_TYPE, NT_TASK);
        put32(task + TC_SIGALLOC, 0x0000FFFF);
        exec_.set_this_task(task);
    }

    // JSR -offset(A6) with A6 = lib, from 68000 code written to at, on the
    // stack A7 has. The code after it ends the run with Halt.
    ExitReason call_to_halt(u32 at, u32 lib, u32 offset) {
        code(at, {0x4EAE, disp(offset), 0x4EF8, 0x0400});  // JSR -offset(A6) ; JMP $400.w
        return run_call(at, lib);
    }

    // The same from a subroutine, whose return address on top of the stack
    // ends the run with Returned.
    ExitReason call_to_return(u32 at, u32 stack, u32 lib, u32 offset) {
        code(at, {0x4EAE, disp(offset), 0x4E75});  // JSR -offset(A6) ; RTS
        put32(stack - 4, kReturnStub);
        m.cpu.a[7] = stack - 4;
        return run_call(at, lib);
    }

private:
    void start(const GuestMemory& mem) {
        m.cpu = CpuState{};
        m.mem = mem;
        m.jit = nullptr;
        CHECK(jit_.init(pages_.region(), m));
        g_lines.clear();
        g_log = capture;
    }

    ExitReason run_call(u32 at, u32 lib) {
        jit_.flush();
        m.cpu.a[6] = lib;
        m.cpu.pc = at;
        return jit_.run(1000000);
    }

    Jit& jit_;
    Exec& exec_;
    CodePages pages_{1 << 20};
};

}  // namespace guest_rig
