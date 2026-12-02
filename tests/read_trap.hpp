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

#include "types.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

#if defined(__linux__) && defined(__x86_64__)
#define HOMBRE_READ_TRAP 1
#include <signal.h>
#include <sys/mman.h>
#include <ucontext.h>
#else
#define HOMBRE_READ_TRAP 0
#endif

namespace hombre {

// Memory that counts the reads made from it while armed, for code that must
// treat video memory as write only, and notes where it was written. Armed,
// the pages admit no access: each access faults, is counted as a read unless
// the processor reports a write, and runs on a single step with the pages
// open, after which they close again. Only available where the processor reports the kind of a fault, as
// on x86-64 Linux; elsewhere supported() is false and nothing is counted.
class ReadTrap {
public:
    static constexpr bool supported() { return HOMBRE_READ_TRAP != 0; }

#if HOMBRE_READ_TRAP
    explicit ReadTrap(usize bytes) {
        const usize page = 4096;
        size_ = (bytes + page - 1) / page * page;
        void* mapped = mmap(nullptr, size_, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS,
                            -1, 0);
        if (mapped == MAP_FAILED) {
            std::abort();
        }
        base_ = static_cast<u8*>(mapped);
        install();
    }

    ~ReadTrap() {
        disarm();
        munmap(base_, size_);
    }

    ReadTrap(const ReadTrap&) = delete;
    ReadTrap& operator=(const ReadTrap&) = delete;

    u8* base() const { return base_; }
    usize size() const { return size_; }

    // From now on reads are counted and writes pass, noted.
    void arm() {
        reads_ = 0;
        writes_ = 0;
        trap_base_ = base_;
        trap_size_ = size_;
        mprotect(base_, size_, PROT_NONE);
    }

    void disarm() {
        trap_base_ = nullptr;
        mprotect(base_, size_, PROT_READ | PROT_WRITE);
    }

    u64 reads() const { return reads_; }

    // The writes made while armed, and the first address of each of the
    // first kWriteLog of them.
    static constexpr u64 kWriteLog = 1 << 16;
    u64 writes() const { return writes_; }
    const u8* written(u64 index) const { return written_[index]; }

private:
    static constexpr u64 kWriteFault = 2;
    static constexpr u64 kTrapFlag = 0x100;

    static void on_fault(int, siginfo_t* info, void* context) {
        u8* at = static_cast<u8*>(info->si_addr);
        if (trap_base_ == nullptr || at < trap_base_ || at >= trap_base_ + trap_size_) {
            signal(SIGSEGV, SIG_DFL);
            return;
        }
        greg_t* registers = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        if ((registers[REG_ERR] & kWriteFault) == 0) {
            reads_ = reads_ + 1;
        } else {
            if (writes_ < kWriteLog) {
                written_[writes_] = at;
            }
            writes_ = writes_ + 1;
        }
        mprotect(trap_base_, trap_size_, PROT_READ | PROT_WRITE);
        registers[REG_EFL] |= kTrapFlag;
    }

    static void on_step(int, siginfo_t*, void* context) {
        greg_t* registers = static_cast<ucontext_t*>(context)->uc_mcontext.gregs;
        registers[REG_EFL] &= ~static_cast<greg_t>(kTrapFlag);
        if (trap_base_ != nullptr) {
            mprotect(trap_base_, trap_size_, PROT_NONE);
        }
    }

    static void install() {
        static bool installed = false;
        if (installed) {
            return;
        }
        installed = true;
        struct sigaction action{};
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_SIGINFO | SA_NODEFER;
        action.sa_sigaction = &on_fault;
        sigaction(SIGSEGV, &action, nullptr);
        action.sa_sigaction = &on_step;
        sigaction(SIGTRAP, &action, nullptr);
    }

    u8* base_ = nullptr;
    usize size_ = 0;
    static inline u8* volatile trap_base_ = nullptr;
    static inline volatile usize trap_size_ = 0;
    static inline volatile u64 reads_ = 0;
    static inline volatile u64 writes_ = 0;
    static inline const u8* written_[kWriteLog]{};
#else
    explicit ReadTrap(usize) {}
    u8* base() const { return nullptr; }
    usize size() const { return 0; }
    void arm() {}
    void disarm() {}
    u64 reads() const { return 0; }
    u64 writes() const { return 0; }
    const u8* written(u64) const { return nullptr; }
#endif
};

}
