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

#include <type_traits>
#include <utility>

namespace hombre {

// A growable array of plain values that says no when memory runs out, where
// std::vector would panic. Growing moves the values, so a pointer to one is
// good only until the next insert.
template <typename T>
class NothrowArray {
    static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>);
    static_assert(alignof(T) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__);

public:
    constexpr NothrowArray() = default;
    ~NothrowArray() { release(); }

    NothrowArray(NothrowArray&& other) noexcept { swap(other); }
    NothrowArray& operator=(NothrowArray&& other) noexcept {
        if (this != &other) {
            release();
            swap(other);
        }
        return *this;
    }
    NothrowArray(const NothrowArray&) = delete;
    NothrowArray& operator=(const NothrowArray&) = delete;

    // Room for count values without growing. False when there is no memory,
    // with nothing changed.
    bool reserve(u32 count) {
        if (count <= room_) {
            return true;
        }
        u32 room = room_ < kFirst ? kFirst : room_;
        while (room < count) {
            if (room > 0x7FFFFFFFu / 2) {
                return false;
            }
            room *= 2;
        }
        T* grown = static_cast<T*>(TableMemory::take(sizeof(T) * usize{room}));
        if (grown == nullptr) {
            return false;
        }
        for (u32 i = 0; i < size_; ++i) {
            ::new (grown + i) T(values_[i]);
        }
        TableMemory::give(values_);
        values_ = grown;
        room_ = room;
        return true;
    }

    // Puts value before the one at index at, which is size() at most. False
    // when there is no memory.
    bool insert(u32 at, const T& value) {
        const T copy = value;
        if (!reserve(size_ + 1)) {
            return false;
        }
        for (u32 i = size_; i > at; --i) {
            ::new (values_ + i) T(values_[i - 1]);
        }
        ::new (values_ + at) T(copy);
        ++size_;
        return true;
    }

    bool push_back(const T& value) { return insert(size_, value); }

    // Makes the array count values long, new ones a copy of value. False
    // when there is no memory, with nothing changed.
    bool resize(u32 count, const T& value) {
        const T copy = value;
        if (!reserve(count)) {
            return false;
        }
        for (u32 i = size_; i < count; ++i) {
            ::new (values_ + i) T(copy);
        }
        size_ = count;
        return true;
    }

    void erase(u32 at) {
        for (u32 i = at + 1; i < size_; ++i) {
            values_[i - 1] = values_[i];
        }
        --size_;
    }

    void pop_back() { --size_; }

    // Takes out every value pred accepts; the others keep their order.
    template <typename Pred>
    void remove_if(Pred pred) {
        u32 kept = 0;
        for (u32 i = 0; i < size_; ++i) {
            if (!pred(values_[i])) {
                values_[kept++] = values_[i];
            }
        }
        size_ = kept;
    }

    // Makes the array a copy of other. False when there is no memory, with
    // nothing changed.
    bool assign(const NothrowArray& other) {
        if (!reserve(other.size_)) {
            return false;
        }
        for (u32 i = 0; i < other.size_; ++i) {
            ::new (values_ + i) T(other.values_[i]);
        }
        size_ = other.size_;
        return true;
    }

    // Empties the array and keeps its room.
    void clear() { size_ = 0; }

    u32 size() const { return size_; }
    bool empty() const { return size_ == 0; }

    T& operator[](u32 i) { return values_[i]; }
    const T& operator[](u32 i) const { return values_[i]; }
    T& back() { return values_[size_ - 1]; }

    T* begin() { return values_; }
    T* end() { return values_ + size_; }
    const T* begin() const { return values_; }
    const T* end() const { return values_ + size_; }

private:
    static constexpr u32 kFirst = 8;

    void swap(NothrowArray& other) {
        std::swap(values_, other.values_);
        std::swap(size_, other.size_);
        std::swap(room_, other.room_);
    }

    void release() {
        TableMemory::give(values_);
        values_ = nullptr;
        size_ = 0;
        room_ = 0;
    }

    T* values_ = nullptr;
    u32 size_ = 0;
    u32 room_ = 0;
};

}
