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

#include "table_memory.hpp"
#include "types.hpp"

#include <new>
#include <utility>

namespace hombre {

// A record for each processor, by number. That of processor 0 lies in the
// table itself, so it is there before there is any memory to be had, for what
// may fail that early; the others are made by reserve(), once, when the
// machine has told how many there are.
template <typename T>
class PerCore {
public:
    constexpr PerCore() = default;
    ~PerCore() { release(); }

    PerCore(PerCore&& other) noexcept { swap(other); }
    PerCore& operator=(PerCore&& other) noexcept {
        if (this != &other) {
            swap(other);
        }
        return *this;
    }
    PerCore(const PerCore&) = delete;
    PerCore& operator=(const PerCore&) = delete;

    // Has every processor below count have a record. Where there are too few,
    // those of all but processor 0 are made anew. False, changing nothing,
    // when there is no memory. One caller at a time, while no other processor
    // looks at the table; an interrupt may.
    bool reserve(u32 count) {
        if (count <= size()) {
            return true;
        }
        const u32 more = count - 1;
        void* const block =
            TableMemory::take(sizeof(T) * usize{more} + (alignof(T) > kGiven ? alignof(T) : 0));
        if (block == nullptr) {
            return false;
        }
        T* const made = aligned(block);
        for (u32 i = 0; i < more; ++i) {
            ::new (made + i) T{};
        }
        release();
        block_ = block;
        __atomic_store_n(&more_, made, __ATOMIC_RELEASE);
        __atomic_store_n(&more_count_, more, __ATOMIC_RELEASE);
        return true;
    }

    // How many processors have a record, 1 at least.
    u32 size() const { return 1 + __atomic_load_n(&more_count_, __ATOMIC_ACQUIRE); }

    // The record of a processor below size().
    T& operator[](u32 core) { return core == 0 ? first_ : more_[core - 1]; }
    const T& operator[](u32 core) const { return core == 0 ? first_ : more_[core - 1]; }

    // The record of any processor, nullptr where there is none.
    T* get(u32 core) { return core < size() ? &(*this)[core] : nullptr; }
    const T* get(u32 core) const { return core < size() ? &(*this)[core] : nullptr; }

    // Calls fn with every record, in order.
    template <typename Fn>
    void for_each(Fn&& fn) {
        for (u32 core = 0; core < size(); ++core) {
            fn((*this)[core]);
        }
    }

    // Makes every record as new, with no one else looking.
    void clear() {
        for_each([](T& record) { record = T{}; });
    }

private:
    // What every block of TableMemory is aligned to.
    static constexpr usize kGiven = __STDCPP_DEFAULT_NEW_ALIGNMENT__;

    static T* aligned(void* block) {
        const usize at = reinterpret_cast<usize>(block);
        return reinterpret_cast<T*>((at + alignof(T) - 1) & ~(usize{alignof(T)} - 1));
    }

    void swap(PerCore& other) {
        std::swap(first_, other.first_);
        std::swap(more_, other.more_);
        std::swap(block_, other.block_);
        std::swap(more_count_, other.more_count_);
    }

    void release() {
        if (block_ == nullptr) {
            return;
        }
        const u32 count = more_count_;
        __atomic_store_n(&more_count_, 0u, __ATOMIC_SEQ_CST);
        for (u32 i = 0; i < count; ++i) {
            more_[i].~T();
        }
        TableMemory::give(block_);
        more_ = nullptr;
        block_ = nullptr;
    }

    T first_{};
    T* more_ = nullptr;
    void* block_ = nullptr;
    u32 more_count_ = 0;
};

}
