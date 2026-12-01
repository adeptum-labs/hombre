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
#include "table_memory.hpp"
#include "types.hpp"

#include <utility>

namespace hombre {

// Records that come and go at run time: each one lives in its own
// allocation, so a pointer to it stays good however many are added or
// removed around it. A removed record is emptied and its allocation kept for
// a later add: code that held it over the removal, as a patch run in the
// middle of a library may make it do, reads an empty or another record and
// never freed memory. Records keep the order they were added in. The list
// grows as needed up to its cap, which keeps a runaway program from taking
// all memory; 0 means no cap.
template <typename T>
class SlotList {
public:
    constexpr SlotList() = default;
    constexpr explicit SlotList(usize cap) : cap_(cap) {}
    ~SlotList() { release(); }

    SlotList(SlotList&& other) noexcept { swap(other); }
    SlotList& operator=(SlotList&& other) noexcept {
        if (this != &other) {
            release();
            swap(other);
        }
        return *this;
    }
    SlotList(const SlotList&) = delete;
    SlotList& operator=(const SlotList&) = delete;

    // A new default record at the end, or nullptr at the cap and where there
    // is no memory.
    T* add() {
        if (cap_ != 0 && size() >= cap_) {
            return nullptr;
        }
        // Room for every record in both arrays, so that retiring one never
        // needs memory.
        const u32 records = items_.size() + spare_.size() + (spare_.empty() ? 1 : 0);
        if (!items_.reserve(records) || !spare_.reserve(records)) {
            return nullptr;
        }
        T* item = nullptr;
        if (spare_.empty()) {
            void* block = TableMemory::take(sizeof(T));
            if (block == nullptr) {
                return nullptr;
            }
            item = ::new (block) T();
        } else {
            item = spare_.back();
            spare_.pop_back();
        }
        (void)items_.push_back(item);
        return item;
    }

    // Has the next add() give a record without needing memory. False at the
    // cap and where there is none.
    bool reserve() {
        if (full()) {
            return false;
        }
        if (spare_.empty()) {
            if (add() == nullptr) {
                return false;
            }
            retire(items_.size() - 1);
        }
        return true;
    }

    // Removes the record; one not in the list is ignored.
    void remove(const T* record) {
        for (u32 i = 0; i < items_.size(); ++i) {
            if (items_[i] == record) {
                retire(i);
                return;
            }
        }
    }

    template <typename Pred>
    T* find_if(Pred pred) {
        for (T* item : items_) {
            if (pred(*item)) {
                return item;
            }
        }
        return nullptr;
    }

    template <typename Pred>
    const T* find_if(Pred pred) const {
        for (const T* item : items_) {
            if (pred(*item)) {
                return item;
            }
        }
        return nullptr;
    }

    // Removes every record pred accepts.
    template <typename Pred>
    void remove_if(Pred pred) {
        for (u32 i = 0; i < items_.size();) {
            if (pred(*items_[i])) {
                retire(i);
            } else {
                ++i;
            }
        }
    }

    void clear() {
        while (!items_.empty()) {
            retire(items_.size() - 1);
        }
    }
    usize size() const { return items_.size(); }
    bool empty() const { return items_.empty(); }
    bool full() const { return cap_ != 0 && items_.size() >= cap_; }
    usize cap() const { return cap_; }

    T& operator[](usize i) { return *items_[static_cast<u32>(i)]; }
    const T& operator[](usize i) const { return *items_[static_cast<u32>(i)]; }

    // Iterates the records themselves, by position: adding or removing
    // records while iterating never leaves the iterator dangling, though it
    // may then skip a record.
    template <typename List, typename Value>
    class Iter {
    public:
        Iter(List* list, usize at) : list_(list), at_(at) {}
        Value& operator*() const { return (*list_)[at_]; }
        Value* operator->() const { return &(*list_)[at_]; }
        Iter& operator++() {
            ++at_;
            return *this;
        }
        // Two past the end are equal, however the list shrank meanwhile.
        bool operator==(const Iter& other) const {
            return at_ == other.at_ || (done() && other.done());
        }

    private:
        bool done() const { return at_ >= list_->size(); }

        List* list_;
        usize at_;
    };

    using iterator = Iter<SlotList, T>;
    using const_iterator = Iter<const SlotList, const T>;

    iterator begin() { return iterator(this, 0); }
    iterator end() { return iterator(this, kEnd); }
    const_iterator begin() const { return const_iterator(this, 0); }
    const_iterator end() const { return const_iterator(this, kEnd); }

private:
    static constexpr usize kEnd = ~usize{0};

    void retire(u32 at) {
        T* item = items_[at];
        items_.erase(at);
        *item = T{};
        (void)spare_.push_back(item);
    }

    void release() {
        for (NothrowArray<T*>* array : {&items_, &spare_}) {
            for (T* item : *array) {
                item->~T();
                TableMemory::give(item);
            }
            array->clear();
        }
    }

    void swap(SlotList& other) {
        std::swap(items_, other.items_);
        std::swap(spare_, other.spare_);
        std::swap(cap_, other.cap_);
    }

    NothrowArray<T*> items_;
    NothrowArray<T*> spare_;
    usize cap_ = 0;
};

}  // namespace hombre
