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

#include "nothrow_array.hpp"
#include "types.hpp"

namespace hombre {

// Where the structures of a table that grows lie in guest memory: the first
// ones in one block, further ones in chunks of kPerChunk that are added as the
// table grows and stay. A structure's number gives its address and back.
class GuestChunks {
public:
    static constexpr u32 kPerChunk = 32;

    // Starts over with first_count structures of stride bytes from first on.
    void reset(u32 first, u32 first_count, u32 stride) {
        first_ = first;
        first_count_ = first_count;
        stride_ = stride;
        by_number_.clear();
        by_address_.clear();
    }

    // The structures there are, numbered from 0.
    u32 count() const { return first_count_ + by_number_.size() * kPerChunk; }

    // The bytes of one chunk.
    u32 chunk_bytes() const { return kPerChunk * stride_; }

    // The address of structure number, which is below count().
    u32 address(u32 number) const {
        if (number < first_count_) {
            return first_ + number * stride_;
        }
        const u32 past = number - first_count_;
        return by_number_[past / kPerChunk] + past % kPerChunk * stride_;
    }

    // The number of the structure at the address, -1 where none starts.
    i64 number_at(u64 at) const {
        if (at >= first_ && at - first_ < u64{first_count_} * stride_) {
            return within(at - first_, 0);
        }
        // The last chunk that starts at or below the address.
        u32 lo = 0;
        u32 hi = by_address_.size();
        while (lo < hi) {
            const u32 mid = (lo + hi) / 2;
            if (by_address_[mid].at <= at) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if (lo == 0 || at - by_address_[lo - 1].at >= chunk_bytes()) {
            return -1;
        }
        return within(at - by_address_[lo - 1].at, by_address_[lo - 1].first);
    }

    // Room to add one more chunk without memory. False when there is none.
    bool reserve() {
        const u32 chunks = by_number_.size() + 1;
        return by_number_.reserve(chunks) && by_address_.reserve(chunks);
    }

    // Takes the chunk at the address as the next one, after reserve().
    void add(u32 at) {
        const Chunk chunk{at, count()};
        u32 place = 0;
        while (place < by_address_.size() && by_address_[place].at < at) {
            ++place;
        }
        (void)by_address_.insert(place, chunk);
        (void)by_number_.push_back(at);
    }

private:
    struct Chunk {
        u32 at;
        u32 first;  // the number of its first structure
    };

    i64 within(u64 offset, u32 first) const {
        return offset % stride_ == 0 ? static_cast<i64>(first + offset / stride_) : -1;
    }

    u32 first_ = 0;
    u32 first_count_ = 0;
    u32 stride_ = 1;
    NothrowArray<u32> by_number_;
    NothrowArray<Chunk> by_address_;
};

}
