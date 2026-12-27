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

#include "../../../nothrow_array.hpp"
#include "../../../table_memory.hpp"
#include "../../../types.hpp"

#include <algorithm>
#include <utility>

// What the toolkit keeps of a program's data. How much there is is up to the
// program, so taking the memory may fail and says so. Copies share one block:
// a drawing can hold on to what it draws, whatever becomes of the object
// meanwhile, without needing memory for it.

namespace hombre::sombrero {

// One T that all copies of the handle share; it goes with the last of them.
template <typename T>
class Shared {
public:
    constexpr Shared() = default;
    Shared(const Shared& other) : block_(other.block_) {
        if (block_ != nullptr) {
            ++block_->uses;
        }
    }
    Shared(Shared&& other) noexcept : block_(std::exchange(other.block_, nullptr)) {}
    Shared& operator=(Shared other) noexcept {
        std::swap(block_, other.block_);
        return *this;
    }
    ~Shared() {
        if (block_ != nullptr && --block_->uses == 0) {
            block_->~Block();
            TableMemory::give(block_);
        }
    }

    // A default T. Null when there is no memory.
    static Shared make() {
        Shared out;
        if (void* room = TableMemory::take(sizeof(Block)); room != nullptr) {
            out.block_ = ::new (room) Block();
        }
        return out;
    }

    explicit operator bool() const { return block_ != nullptr; }
    T& operator*() const { return block_->value; }
    T* operator->() const { return &block_->value; }

private:
    struct Block {
        u32 uses = 1;
        T value{};
    };
    Block* block_ = nullptr;
};

// Characters that do not change once they are there.
class Chars {
public:
    constexpr Chars() = default;
    Chars(const Chars& other) : block_(other.block_), length_(other.length_) {
        if (block_ != nullptr) {
            ++block_->uses;
        }
    }
    Chars(Chars&& other) noexcept
        : block_(std::exchange(other.block_, nullptr)), length_(std::exchange(other.length_, 0)) {}
    Chars& operator=(Chars other) noexcept {
        std::swap(block_, other.block_);
        std::swap(length_, other.length_);
        return *this;
    }
    ~Chars() {
        if (block_ != nullptr && --block_->uses == 0) {
            TableMemory::give(block_);
        }
    }

    // Room for length characters, for the caller to fill in before it
    // copies the handle. False when there is no memory, with nothing changed.
    bool start(u32 length, u8*& to) {
        to = nullptr;
        Chars fresh;
        if (length != 0) {
            fresh.block_ =
                static_cast<Block*>(TableMemory::take(sizeof(Block) + usize{length}));
            if (fresh.block_ == nullptr) {
                return false;
            }
            fresh.block_->uses = 1;
            fresh.length_ = length;
            to = fresh.characters();
        }
        *this = std::move(fresh);
        return true;
    }
    // Copies of the characters from from.
    bool copy(const u8* from, u32 length) {
        Chars fresh;
        u8* to = nullptr;
        if (!fresh.start(length, to)) {
            return false;
        }
        for (u32 i = 0; i < length; ++i) {
            to[i] = from[i];
        }
        *this = std::move(fresh);
        return true;
    }
    // Leaves only the first length characters, in this handle alone.
    void cut(u32 length) { length_ = std::min(length_, length); }

    const u8* data() const { return block_ != nullptr ? characters() : nullptr; }
    u32 size() const { return length_; }
    bool empty() const { return length_ == 0; }
    u8 operator[](u32 i) const { return characters()[i]; }
    bool operator==(const Chars& other) const {
        return length_ == other.length_ &&
               (block_ == other.block_ || std::equal(data(), data() + length_, other.data()));
    }

private:
    struct Block {
        u32 uses;
    };
    u8* characters() const { return reinterpret_cast<u8*>(block_ + 1); }
    Block* block_ = nullptr;
    u32 length_ = 0;
};

}
