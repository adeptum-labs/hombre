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
// most. Spaces and stores take memory for their books as they are made,
// as many as memory allows; a call that finds none answers 0 and changes
// nothing. Callers hold the library lock, and nothing else reads the
// books.
class PrivateSpaces {
public:
    // A store's size is a ULONG: 4 GiB at most.
    static constexpr u32 kMaxStoreUnits = 2048;

    constexpr PrivateSpaces() = default;
    // Frees the books; the blocks and tables are the host's to reclaim.
    ~PrivateSpaces() { reset(PrivateHost{}, 0); }
    PrivateSpaces(const PrivateSpaces&) = delete;
    PrivateSpaces& operator=(const PrivateSpaces&) = delete;

    // Forgets every space and store, giving nothing back to the old host
    // (end_all first does that), and works with host from now on; a key
    // may hold limit_units. A host without take_block turns it off.
    void reset(const PrivateHost& host, u32 limit_units);
    bool enabled() const { return host_.take_block != nullptr; }
    u32 spaces() const { return spaces_.size(); }

    // The functions of exec, for the key of the calling task.
    u32 alloc(u64 key, u32 bytes, u32 flags);
    void free(u64 key, u32 address);
    u32 create_store(u64 key, u32 bytes, u32 flags);
    void delete_store(u64 key, u32 handle);
    u32 map(u64 key, u32 handle, u32 offset, u32 bytes, u32 address);
    bool unmap(u64 key, u32 address, u32 bytes);
    PrivateFigures figures(u64 key) const;
    // The units all keys hold, mapped or not.
    u32 units_held() const;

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
    struct Space;
    // A store, in a block of its own that never moves. After it in the
    // block come its units' blocks (units u64), then where each unit shows
    // (units u16, kHidden where it does not).
    struct Store {
        Space* space = nullptr;
        u32 handle = 0;
        u32 units = 0;
        bool anonymous = false;  // from alloc

        u64* phys() { return reinterpret_cast<u64*>(this + 1); }
        const u64* phys() const { return reinterpret_cast<const u64*>(this + 1); }
        u16* places() { return reinterpret_cast<u16*>(phys() + units); }
        const u16* places() const { return reinterpret_cast<const u16*>(phys() + units); }
    };
    // A key's space, in a block of its own that never moves.
    struct Space {
        u64 key = 0;
        void* tables = nullptr;       // the host's, from create
        u32 units = 0;                // held by its stores, shown or not
        NothrowArray<Store*> stores;  // by handle
        // What shows at each unit of the window: which store, nullptr for
        // a free unit, and which of its units.
        Store* shown[kPrivateUnits]{};
        u16 shown_unit[kPrivateUnits]{};
    };
    static constexpr u16 kHidden = 0xFFFF;
    static constexpr u32 kNone = 0xFFFFFFFFu;
    static_assert(sizeof(Store) % alignof(u64) == 0);
    static_assert(kPrivateUnits <= kHidden && kMaxStoreUnits <= 0x10000u);

    static u32 units_for(u32 bytes);
    static u32 handle_place(const Space& s, u32 handle);
    static Store* store_of(const Space& s, u32 handle);
    static u32 find_run(const Space& s, u32 units);
    u32 key_place(u64 key) const;
    Space* space_of(u64 key) const;
    Space* make_space(u64 key, bool& made);
    void drop_empty_space(Space* s);
    u32 new_handle(const Space& s);
    Store* make_store(Space& s, u32 units, bool anonymous);
    void give_blocks(const Store& st);
    void drop_store(Store* st);
    void show(Store* st, u32 from, u32 count, u32 first);
    void hide(Space& s, u32 first, u32 count);
    void hide_store(Store* st);

    PrivateHost host_{};
    u32 limit_ = 0;
    NothrowArray<Space*> spaces_;  // by key
    u32 next_handle_ = 1;
};

}
