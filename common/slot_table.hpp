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

#include <utility>

namespace hombre {

// Records found by a number that stays theirs, in a table that grows as
// numbers are asked for. The records lie in chunks that are never moved and
// never freed while the table lives, so a pointer to one stays good however
// the table grows.
//
// One caller at a time grows or changes the table. get() and size() may be
// called meanwhile from any processor and from an interrupt: a record is
// there for them only once it is whole.
template <typename T>
class SlotTable {
    static_assert(alignof(T) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__);

public:
    static constexpr u32 kChunk = 64;
    static constexpr u32 kChunks = 1024;
    // Memory runs out long before the numbers do.
    static constexpr u32 kMaxIds = kChunk * kChunks;

    constexpr SlotTable() = default;
    ~SlotTable() { release(); }

    SlotTable(SlotTable&& other) noexcept { swap(other); }
    SlotTable& operator=(SlotTable&& other) noexcept {
        if (this != &other) {
            release();
            swap(other);
        }
        return *this;
    }
    SlotTable(const SlotTable&) = delete;
    SlotTable& operator=(const SlotTable&) = delete;

    // Has every number up to id name a record, a new one value-initialised.
    // False when there is no memory or id is past the numbers, with nothing
    // changed. Interrupt code allocates nothing, so it may not call this.
    bool reserve(u32 id) {
        if (id < size_) {
            return true;
        }
        if (id >= kMaxIds) {
            return false;
        }
        for (u32 k = size_ / kChunk; k <= id / kChunk; ++k) {
            if (chunks_[k] != nullptr) {
                continue;
            }
            T* chunk = static_cast<T*>(TableMemory::take(sizeof(T) * kChunk));
            if (chunk == nullptr) {
                return false;
            }
            for (u32 i = 0; i < kChunk; ++i) {
                ::new (chunk + i) T{};
            }
            __atomic_store_n(&chunks_[k], chunk, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&size_, id + 1, __ATOMIC_RELEASE);
        return true;
    }

    // The record numbered id, nullptr where there is none.
    T* get(u32 id) {
        return id < size() ? __atomic_load_n(&chunks_[id / kChunk], __ATOMIC_ACQUIRE) +
                                 id % kChunk
                           : nullptr;
    }
    const T* get(u32 id) const { return const_cast<SlotTable*>(this)->get(id); }

    // The record numbered id, which is below size().
    T& operator[](u32 id) { return chunks_[id / kChunk][id % kChunk]; }
    const T& operator[](u32 id) const { return chunks_[id / kChunk][id % kChunk]; }

    // One more than the highest number with a record.
    u32 size() const { return __atomic_load_n(&size_, __ATOMIC_ACQUIRE); }

    // Gives up every record and its memory. For a start again, with no one
    // else looking and no pointer to a record left.
    void reset() { release(); }

    // Makes every record as new and keeps them all. For a start again, with
    // no one else looking.
    void clear() {
        for (u32 id = 0; id < size_; ++id) {
            (*this)[id] = T{};
        }
    }

private:
    void swap(SlotTable& other) {
        for (u32 k = 0; k < kChunks; ++k) {
            std::swap(chunks_[k], other.chunks_[k]);
        }
        std::swap(size_, other.size_);
    }

    void release() {
        for (T*& chunk : chunks_) {
            if (chunk == nullptr) {
                continue;
            }
            for (u32 i = 0; i < kChunk; ++i) {
                chunk[i].~T();
            }
            TableMemory::give(chunk);
            chunk = nullptr;
        }
        size_ = 0;
    }

    T* chunks_[kChunks]{};
    u32 size_ = 0;
};

}
