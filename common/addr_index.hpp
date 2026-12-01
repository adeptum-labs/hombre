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

// Finds the number a guest address stands for: an open-addressing hash that
// doubles as it fills. Several numbers may share an address, as when a
// program adds one task twice; the lowest answers for it. The caller
// serialises all calls.
class AddrIndex {
public:
    constexpr AddrIndex() = default;
    ~AddrIndex() { TableMemory::give(entries_); }

    AddrIndex(AddrIndex&& other) noexcept { swap(other); }
    AddrIndex& operator=(AddrIndex&& other) noexcept {
        swap(other);
        return *this;
    }
    AddrIndex(const AddrIndex&) = delete;
    AddrIndex& operator=(const AddrIndex&) = delete;

    // Room for that many entries, so that none of those adds needs memory.
    // False when there is none, with nothing changed.
    bool reserve(u32 entries) {
        if (entries > kMaxEntries) {
            return false;
        }
        u32 room = room_ == 0 ? kFirst : room_;
        // Half the places stay empty, which ends every search soon.
        while (room / 2 < entries) {
            room *= 2;
        }
        if (room == room_) {
            return true;
        }
        Entry* grown = static_cast<Entry*>(TableMemory::take(sizeof(Entry) * usize{room}));
        if (grown == nullptr) {
            return false;
        }
        for (u32 i = 0; i < room; ++i) {
            ::new (grown + i) Entry{};
        }
        Entry* const old = entries_;
        const u32 old_room = room_;
        entries_ = grown;
        room_ = room;
        for (u32 i = 0; i < old_room; ++i) {
            if (old[i].id1 != 0) {
                place(old[i]);
            }
        }
        TableMemory::give(old);
        return true;
    }

    // False when there is no memory to grow into.
    bool add(u32 addr, u32 id) {
        if (!reserve(count_ + 1)) {
            return false;
        }
        place({addr, id + 1});
        ++count_;
        return true;
    }

    // Takes the one entry of addr and id out; none changes nothing.
    void erase(u32 addr, u32 id) {
        if (room_ == 0) {
            return;
        }
        const u32 mask = room_ - 1;
        u32 hole = home(addr);
        while (entries_[hole].id1 != 0 &&
               (entries_[hole].addr != addr || entries_[hole].id1 != id + 1)) {
            hole = (hole + 1) & mask;
        }
        if (entries_[hole].id1 == 0) {
            return;
        }
        // The entries a search reaches only past the hole move back into it.
        for (u32 i = (hole + 1) & mask; entries_[i].id1 != 0; i = (i + 1) & mask) {
            if (((i - home(entries_[i].addr)) & mask) >= ((i - hole) & mask)) {
                entries_[hole] = entries_[i];
                hole = i;
            }
        }
        entries_[hole] = Entry{};
        --count_;
    }

    // The lowest number of addr, -1 for none.
    i32 find(u32 addr) const {
        if (count_ == 0) {
            return -1;
        }
        const u32 mask = room_ - 1;
        u32 found = 0;
        for (u32 i = home(addr); entries_[i].id1 != 0; i = (i + 1) & mask) {
            if (entries_[i].addr == addr && (found == 0 || entries_[i].id1 < found)) {
                found = entries_[i].id1;
            }
        }
        return static_cast<i32>(found) - 1;
    }

    u32 size() const { return count_; }

    // Empties the index and keeps its room.
    void clear() {
        for (u32 i = 0; i < room_; ++i) {
            entries_[i] = Entry{};
        }
        count_ = 0;
    }

private:
    struct Entry {
        u32 addr = 0;
        u32 id1 = 0;  // the number plus one, 0 for an empty place
    };

    static constexpr u32 kFirst = 16;
    static constexpr u32 kMaxEntries = 1u << 29;

    // Addresses share their low bits, so the high bits of a product with
    // the golden ratio spread them.
    u32 home(u32 addr) const {
        const u32 mixed = addr * 0x9E3779B9u;
        return (mixed ^ mixed >> 16) & (room_ - 1);
    }

    void place(const Entry& entry) {
        u32 i = home(entry.addr);
        while (entries_[i].id1 != 0) {
            i = (i + 1) & (room_ - 1);
        }
        entries_[i] = entry;
    }

    void swap(AddrIndex& other) {
        std::swap(entries_, other.entries_);
        std::swap(room_, other.room_);
        std::swap(count_, other.count_);
    }

    Entry* entries_ = nullptr;
    u32 room_ = 0;  // a power of two
    u32 count_ = 0;
};

}
