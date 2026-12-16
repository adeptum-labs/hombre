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

// Where private memory shows in the guest: from 2 GiB up to the 256 MiB
// kept for Zorro III boards and autoconfig, in units of 2 MiB.
inline constexpr u32 kPrivateWindowStart = 0x80000000u;
inline constexpr u32 kPrivateWindowEnd = 0xF0000000u;
inline constexpr u32 kPrivateUnit = 2u << 20;
inline constexpr u32 kPrivateUnits = (kPrivateWindowEnd - kPrivateWindowStart) / kPrivateUnit;

inline bool in_private_window(u32 addr) {
    return addr >= kPrivateWindowStart && addr < kPrivateWindowEnd;
}

// The machine's side of private memory: 2 MiB blocks of memory the guest
// cannot otherwise reach, and the page tables that show them. Each space
// has tables of its own: create makes them, the other calls name them,
// and after destroy they are named no more.
struct PrivateHost {
    void* ctx = nullptr;
    // A cleared block, 0 when none is left; one given back; how many are
    // left.
    u64 (*take_block)(void* ctx) = nullptr;
    void (*give_block)(void* ctx, u64 phys) = nullptr;
    u32 (*blocks_left)(void* ctx) = nullptr;
    // Empty tables for a new space; nullptr when there is no memory for
    // them.
    void* (*create)(void* ctx) = nullptr;
    // Shows the block at the unit of the tables, where nothing showed.
    void (*map)(void* ctx, void* tables, u32 unit, u64 phys) = nullptr;
    // Hides count units from first, and returns once no processor can
    // reach them any more.
    void (*unmap)(void* ctx, void* tables, u32 first, u32 count) = nullptr;
    // Takes the tables off every processor and frees them, with the same
    // guarantee.
    void (*destroy)(void* ctx, void* tables) = nullptr;
    // Makes the calling processor show the tables.
    void (*install)(void* ctx, void* tables) = nullptr;
};

// What PrivateInfo tells, in units.
struct PrivateFigures {
    u32 window_units = kPrivateUnits;
    u32 free_window_units = 0;
    u32 largest_free_run = 0;
    u32 pool_units = 0;
    u32 program_units = 0;
    u32 program_limit = 0;
};

// The private memory of every key: a program, or a task that runs none.
// Each key with private memory has a space, the window's units, which show
// units of its stores. A store is up to 4 GiB of the key's memory that
// shows wholly, partly or not at all; what alloc gives is a store that
// always shows where alloc put it. A store's unit shows in one place at
// most. Callers hold the library lock.
class PrivateSpaces {
public:
    static constexpr u32 kMaxSpaces = 64;
    static constexpr u32 kMaxStores = 4096;
    static constexpr u32 kMaxStoreUnits = 2048;

    constexpr PrivateSpaces() = default;
    // Frees the tables of the books; the blocks are the host's to reclaim.
    ~PrivateSpaces() { reset(PrivateHost{}, 0); }
    PrivateSpaces(const PrivateSpaces&) = delete;
    PrivateSpaces& operator=(const PrivateSpaces&) = delete;

    // Forgets every space and store, giving nothing back to the old host
    // (end_all first does that), and works with host from now on; a key
    // may hold limit_units. A host without take_block turns it off.
    void reset(const PrivateHost& host, u32 limit_units);
    bool enabled() const { return host_.take_block != nullptr; }
    u32 spaces() const { return used_; }

    // The functions of exec, for the key of the calling task.
    u32 alloc(u64 key, u32 bytes, u32 flags);
    void free(u64 key, u32 address);
    u32 create_store(u64 key, u32 bytes, u32 flags);
    void delete_store(u64 key, u32 handle);
    u32 map(u64 key, u32 handle, u32 offset, u32 bytes, u32 address);
    bool unmap(u64 key, u32 address, u32 bytes);
    PrivateFigures figures(u64 key) const;

    // Whether every byte of [address, address + bytes) shows for key.
    bool reaches(u64 key, u32 address, u32 bytes) const;
    // Installs key's space on the calling processor, if it has one, and
    // returns how far its translated code may reach: kPrivateWindowEnd, or
    // 0 for the end of guest memory.
    u32 enter(u64 key);
    // Takes away all of key's private memory; the units it held.
    u32 end(u64 key);
    void end_all();

private:
    struct Space {
        u64 key = 0;
        u32* window = nullptr;   // kPrivateUnits entries, 0 for a free unit
        void* tables = nullptr;  // the host's, from create
        u32 units = 0;           // held by its stores, shown or not
        bool used = false;
    };
    struct Store {
        u32 handle = 0;  // 0 for a free entry
        u32 space = 0;
        u32 units = 0;
        bool anonymous = false;  // from alloc
        u64* phys = nullptr;     // units blocks, then units u16 places
    };
    static constexpr u16 kHidden = 0xFFFF;
    static constexpr u32 kNone = 0xFFFFFFFFu;

    // A window entry names the store and its unit: (store + 1) << 11 | unit.
    static u32 entry(u32 store, u32 unit) { return (store + 1) << 11 | unit; }
    static u32 store_in(u32 entry) { return (entry >> 11) - 1; }
    static u32 unit_in(u32 entry) { return entry & 0x7FF; }
    static u16* places(Store& s) { return reinterpret_cast<u16*>(s.phys + s.units); }
    static const u16* places(const Store& s) {
        return reinterpret_cast<const u16*>(s.phys + s.units);
    }
    static u32 units_for(u32 bytes);

    u32 space_of(u64 key) const;
    u32 make_space(u64 key);
    void drop_space(u32 space);
    u32 store_of(u32 space, u32 handle) const;
    u32 make_store(u32 space, u32 units, bool anonymous);
    void drop_store(u32 store);
    u32 find_run(const Space& s, u32 units) const;
    void show(u32 space, u32 store, u32 from, u32 count, u32 first);
    void hide(u32 space, u32 first, u32 count);
    void hide_store(u32 store);

    PrivateHost host_{};
    u32 limit_ = 0;
    Space spaces_[kMaxSpaces]{};
    u32 used_ = 0;
    NothrowArray<Store> stores_;
    u32 next_handle_ = 1;
};

}
