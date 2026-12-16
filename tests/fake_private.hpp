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
#include "private_spaces.hpp"

#include <sys/mman.h>
#include <unistd.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace fake_private {

using namespace hombre;

// 4 GiB of address space standing for the guest: the first 16 MiB are the
// rig's memory, the rest is unmapped as the kernel leaves it.
struct Reservation {
    explicit Reservation(u32 memory_bytes) {
        void* at = mmap(nullptr, kBytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE,
                        -1, 0);
        CHECK(at != MAP_FAILED);
        base = static_cast<u8*>(at);
        CHECK(mprotect(base, memory_bytes, PROT_READ | PROT_WRITE) == 0);
    }
    ~Reservation() { munmap(base, kBytes); }
    Reservation(const Reservation&) = delete;
    Reservation& operator=(const Reservation&) = delete;

    static constexpr u64 kBytes = 4ull << 30;
    u8* base = nullptr;
};

// The machine's side of private memory: 2 MiB blocks of a memfd, shown in
// a reservation as the kernel's tables show them, or only recorded when
// there is no reservation. Blocks start full of 0xEE, so that a block
// handed out uncleared shows.
class FakeMmu {
public:
    static constexpr u64 kFirstPhys = 0x100000000ull;

    FakeMmu(u32 blocks, u8* guest) : blocks_(blocks), guest_(guest) {
        fd_ = memfd_create("private", 0);
        CHECK(fd_ >= 0);
        CHECK(ftruncate(fd_, static_cast<off_t>(bytes())) == 0);
        void* view = mmap(nullptr, bytes(), PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        CHECK(view != MAP_FAILED);
        view_ = static_cast<u8*>(view);
        std::memset(view_, 0xEE, bytes());
        for (u32 i = blocks; i-- > 0;) {
            free_.push_back(kFirstPhys + u64{i} * kPrivateUnit);
        }
    }
    ~FakeMmu() {
        munmap(view_, bytes());
        close(fd_);
    }
    FakeMmu(const FakeMmu&) = delete;
    FakeMmu& operator=(const FakeMmu&) = delete;

    PrivateHost host() {
        return PrivateHost{this, &take, &give, &left, &create, &map, &unmap, &destroy, &install};
    }

    u32 taken() const { return blocks_ - static_cast<u32>(free_.size()); }
    // The block unit of space shows, 0 for none.
    u64 phys_at(u32 space, u32 unit) const {
        const auto found = spaces_[space].find(unit);
        return found == spaces_[space].end() ? 0 : found->second;
    }

    // "create S", "unmap S FIRST COUNT", "destroy S" and "install S", in
    // order.
    std::vector<std::string> calls;
    bool refuse_create = false;

private:
    u64 bytes() const { return u64{blocks_} * kPrivateUnit; }
    static FakeMmu& of(void* ctx) { return *static_cast<FakeMmu*>(ctx); }
    u8* at(u32 unit) const { return guest_ + kPrivateWindowStart + u64{unit} * kPrivateUnit; }

    void show(u32 unit, u64 phys) {
        if (guest_ != nullptr) {
            CHECK(mmap(at(unit), kPrivateUnit, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd_,
                       static_cast<off_t>(phys - kFirstPhys)) == at(unit));
        }
    }

    void hide(u32 unit) {
        if (guest_ != nullptr) {
            CHECK(mmap(at(unit), kPrivateUnit, PROT_NONE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1,
                       0) == at(unit));
        }
    }

    static u64 take(void* ctx) {
        FakeMmu& f = of(ctx);
        if (f.free_.empty()) {
            return 0;
        }
        const u64 phys = f.free_.back();
        f.free_.pop_back();
        std::memset(f.view_ + (phys - kFirstPhys), 0, kPrivateUnit);
        return phys;
    }

    // A block goes back only once no space shows it.
    static void give(void* ctx, u64 phys) {
        FakeMmu& f = of(ctx);
        for (const auto& space : f.spaces_) {
            for (const auto& [unit, shown] : space) {
                CHECK(shown != phys);
            }
        }
        f.free_.push_back(phys);
    }

    static u32 left(void* ctx) { return static_cast<u32>(of(ctx).free_.size()); }

    static bool create(void* ctx, u32 space) {
        FakeMmu& f = of(ctx);
        f.calls.push_back("create " + std::to_string(space));
        f.spaces_[space].clear();
        return !f.refuse_create;
    }

    static void map(void* ctx, u32 space, u32 unit, u64 phys) {
        FakeMmu& f = of(ctx);
        f.spaces_[space][unit] = phys;
        if (f.shown_ == space) {
            f.show(unit, phys);
        }
    }

    static void unmap(void* ctx, u32 space, u32 first, u32 count) {
        FakeMmu& f = of(ctx);
        f.calls.push_back("unmap " + std::to_string(space) + " " + std::to_string(first) + " " +
                          std::to_string(count));
        for (u32 unit = first; unit < first + count; ++unit) {
            f.spaces_[space].erase(unit);
            if (f.shown_ == space) {
                f.hide(unit);
            }
        }
    }

    static void destroy(void* ctx, u32 space) {
        FakeMmu& f = of(ctx);
        f.calls.push_back("destroy " + std::to_string(space));
        if (f.shown_ == space) {
            for (const auto& [unit, phys] : f.spaces_[space]) {
                f.hide(unit);
            }
            f.shown_ = PrivateSpaces::kNoSpace;
        }
        f.spaces_[space].clear();
    }

    static void install(void* ctx, u32 space) {
        FakeMmu& f = of(ctx);
        f.calls.push_back("install " + std::to_string(space));
        if (f.shown_ == space) {
            return;
        }
        if (f.shown_ != PrivateSpaces::kNoSpace) {
            for (const auto& [unit, phys] : f.spaces_[f.shown_]) {
                f.hide(unit);
            }
        }
        f.shown_ = space;
        for (const auto& [unit, phys] : f.spaces_[space]) {
            f.show(unit, phys);
        }
    }

    u32 blocks_;
    u8* guest_;
    int fd_ = -1;
    u8* view_ = nullptr;
    std::vector<u64> free_;
    std::map<u32, u64> spaces_[PrivateSpaces::kMaxSpaces];
    u32 shown_ = PrivateSpaces::kNoSpace;
};

// A reach over a reservation whose first window unit the test made
// readable and writable; ctx is the reservation's base.
inline u8* unit_reach(void* ctx, u32 addr, u32 bytes) {
    if (addr < kPrivateWindowStart || u64{addr - kPrivateWindowStart} + bytes > kPrivateUnit) {
        return nullptr;
    }
    return static_cast<u8*>(ctx) + addr;
}

// A reach for natives over a plain buffer standing for the window's first
// bytes, for tests whose translated code never touches the window.
inline u8* buffer_reach(void* ctx, u32 addr, u32 bytes) {
    std::vector<u8>& buffer = *static_cast<std::vector<u8>*>(ctx);
    if (addr < kPrivateWindowStart || u64{addr - kPrivateWindowStart} + bytes > buffer.size()) {
        return nullptr;
    }
    return buffer.data() + (addr - kPrivateWindowStart);
}

}
