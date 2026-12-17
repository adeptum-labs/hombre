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

#include "private_spaces.hpp"

#include "table_memory.hpp"

namespace hombre {

void PrivateSpaces::reset(const PrivateHost& host, u32 limit_units) {
    for (Space* s : spaces_) {
        for (Store* st : s->stores) {
            TableMemory::give(st);
        }
        s->~Space();
        TableMemory::give(s);
    }
    spaces_.clear();
    host_ = host;
    limit_ = limit_units;
}

u32 PrivateSpaces::units_for(u32 bytes) {
    return static_cast<u32>((u64{bytes} + kPrivateUnit - 1) / kPrivateUnit);
}

// Where key is in spaces_, or where it would go.
u32 PrivateSpaces::key_place(u64 key) const {
    u32 low = 0;
    u32 high = spaces_.size();
    while (low < high) {
        const u32 mid = low + (high - low) / 2;
        if (spaces_[mid]->key < key) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    return low;
}

PrivateSpaces::Space* PrivateSpaces::space_of(u64 key) const {
    const u32 at = key_place(key);
    return at < spaces_.size() && spaces_[at]->key == key ? spaces_[at] : nullptr;
}

// The key's space, made when it has none; made says whether this call made
// it. nullptr when there is no memory for it, with nothing changed. The
// room in spaces_ comes first, so that nothing fails once the host has
// made the tables.
PrivateSpaces::Space* PrivateSpaces::make_space(u64 key, bool& made) {
    made = false;
    const u32 at = key_place(key);
    if (at < spaces_.size() && spaces_[at]->key == key) {
        return spaces_[at];
    }
    if (!spaces_.reserve(spaces_.size() + 1)) {
        return nullptr;
    }
    void* memory = TableMemory::take(sizeof(Space));
    if (memory == nullptr) {
        return nullptr;
    }
    void* tables = host_.create(host_.ctx);
    if (tables == nullptr) {
        TableMemory::give(memory);
        return nullptr;
    }
    Space* s = ::new (memory) Space{};
    s->key = key;
    s->tables = tables;
    // Cannot fail: the room is there.
    (void)spaces_.insert(at, s);
    made = true;
    return s;
}

// Gives back a space with no stores: its tables off every processor, then
// its books.
void PrivateSpaces::drop_empty_space(Space* s) {
    const u32 at = key_place(s->key);
    host_.destroy(host_.ctx, s->tables);
    s->~Space();
    TableMemory::give(s);
    spaces_.erase(at);
}

// Where handle is in the space's stores, or where it would go.
u32 PrivateSpaces::handle_place(const Space& s, u32 handle) {
    u32 low = 0;
    u32 high = s.stores.size();
    while (low < high) {
        const u32 mid = low + (high - low) / 2;
        if (s.stores[mid]->handle < handle) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    return low;
}

PrivateSpaces::Store* PrivateSpaces::store_of(const Space& s, u32 handle) {
    const u32 at = handle_place(s, handle);
    return handle != 0 && at < s.stores.size() && s.stores[at]->handle == handle ? s.stores[at]
                                                                                   : nullptr;
}

// The next handle the space does not hold: once the count wraps, those it
// still holds are passed over. A space holds far fewer stores than there
// are handles, so the search ends.
u32 PrivateSpaces::new_handle(const Space& s) {
    for (;;) {
        const u32 handle = next_handle_;
        next_handle_ = next_handle_ == 0xFFFFFFFFu ? 1 : next_handle_ + 1;
        if (store_of(s, handle) == nullptr) {
            return handle;
        }
    }
}

// A new store of the space, its blocks taken and hidden; nullptr when the
// limit, the pool or memory for its books says no, with nothing changed.
PrivateSpaces::Store* PrivateSpaces::make_store(Space& s, u32 units, bool anonymous) {
    if (units == 0 || units > kMaxStoreUnits || units > limit_ || s.units > limit_ - units) {
        return nullptr;
    }
    if (!s.stores.reserve(s.stores.size() + 1)) {
        return nullptr;
    }
    void* memory = TableMemory::take(sizeof(Store) + usize{units} * (sizeof(u64) + sizeof(u16)));
    if (memory == nullptr) {
        return nullptr;
    }
    Store* st = ::new (memory) Store{&s, 0, units, anonymous};
    u64* phys = st->phys();
    for (u32 u = 0; u < units; ++u) {
        phys[u] = host_.take_block(host_.ctx);
        if (phys[u] == 0) {
            for (u32 v = 0; v < u; ++v) {
                host_.give_block(host_.ctx, phys[v]);
            }
            TableMemory::give(memory);
            return nullptr;
        }
    }
    u16* places = st->places();
    for (u32 u = 0; u < units; ++u) {
        places[u] = kHidden;
    }
    st->handle = new_handle(s);
    // Cannot fail: the room is there.
    (void)s.stores.insert(handle_place(s, st->handle), st);
    s.units += units;
    return st;
}

void PrivateSpaces::give_blocks(const Store& st) {
    const u64* phys = st.phys();
    for (u32 u = 0; u < st.units; ++u) {
        host_.give_block(host_.ctx, phys[u]);
    }
}

// Gives the store's blocks and books back: callers hide it first.
void PrivateSpaces::drop_store(Store* st) {
    Space& s = *st->space;
    give_blocks(*st);
    s.units -= st->units;
    s.stores.erase(handle_place(s, st->handle));
    TableMemory::give(st);
}

u32 PrivateSpaces::find_run(const Space& s, u32 units) {
    u32 run = 0;
    for (u32 u = 0; u < kPrivateUnits; ++u) {
        run = s.shown[u] == nullptr ? run + 1 : 0;
        if (run == units) {
            return u + 1 - units;
        }
    }
    return kNone;
}

void PrivateSpaces::show(Store* st, u32 from, u32 count, u32 first) {
    Space& s = *st->space;
    u16* places = st->places();
    const u64* phys = st->phys();
    for (u32 i = 0; i < count; ++i) {
        s.shown[first + i] = st;
        s.shown_unit[first + i] = static_cast<u16>(from + i);
        places[from + i] = static_cast<u16>(first + i);
        host_.map(host_.ctx, s.tables, first + i, phys[from + i]);
    }
}

// The host hides the units, everywhere, before the books say they are
// free: no block goes back while a processor may still reach it.
void PrivateSpaces::hide(Space& s, u32 first, u32 count) {
    host_.unmap(host_.ctx, s.tables, first, count);
    for (u32 u = first; u < first + count; ++u) {
        if (s.shown[u] != nullptr) {
            s.shown[u]->places()[s.shown_unit[u]] = kHidden;
            s.shown[u] = nullptr;
        }
    }
}

// Hides each run of the store's shown units with one call.
void PrivateSpaces::hide_store(Store* st) {
    const u16* places = st->places();
    for (u32 u = 0; u < st->units;) {
        if (places[u] == kHidden) {
            ++u;
            continue;
        }
        u32 n = 1;
        while (u + n < st->units && places[u + n] == places[u] + n) {
            ++n;
        }
        hide(*st->space, places[u], n);
        u += n;
    }
}

u32 PrivateSpaces::alloc(u64 key, u32 bytes, u32 flags) {
    const u32 units = units_for(bytes);
    if (!enabled() || flags != 0 || units == 0 || units > kPrivateUnits) {
        return 0;
    }
    bool made = false;
    Space* s = make_space(key, made);
    if (s == nullptr) {
        return 0;
    }
    const u32 first = find_run(*s, units);
    Store* st = first == kNone ? nullptr : make_store(*s, units, true);
    if (st == nullptr) {
        if (made) {
            drop_empty_space(s);
        }
        return 0;
    }
    show(st, 0, units, first);
    return kPrivateWindowStart + first * kPrivateUnit;
}

void PrivateSpaces::free(u64 key, u32 address) {
    Space* s = space_of(key);
    if (s == nullptr || !in_private_window(address) ||
        (address - kPrivateWindowStart) % kPrivateUnit != 0) {
        return;
    }
    const u32 unit = (address - kPrivateWindowStart) / kPrivateUnit;
    Store* st = s->shown[unit];
    if (st == nullptr || !st->anonymous || s->shown_unit[unit] != 0) {
        return;
    }
    hide_store(st);
    drop_store(st);
}

u32 PrivateSpaces::create_store(u64 key, u32 bytes, u32 flags) {
    const u32 units = units_for(bytes);
    if (!enabled() || flags != 0 || units == 0) {
        return 0;
    }
    bool made = false;
    Space* s = make_space(key, made);
    if (s == nullptr) {
        return 0;
    }
    const Store* st = make_store(*s, units, false);
    if (st == nullptr) {
        if (made) {
            drop_empty_space(s);
        }
        return 0;
    }
    return st->handle;
}

void PrivateSpaces::delete_store(u64 key, u32 handle) {
    const Space* s = space_of(key);
    Store* st = s == nullptr ? nullptr : store_of(*s, handle);
    if (st == nullptr || st->anonymous) {
        return;
    }
    hide_store(st);
    drop_store(st);
}

u32 PrivateSpaces::map(u64 key, u32 handle, u32 offset, u32 bytes, u32 address) {
    const Space* s = space_of(key);
    Store* st = s == nullptr ? nullptr : store_of(*s, handle);
    if (st == nullptr || st->anonymous || bytes == 0 || offset % kPrivateUnit != 0 ||
        bytes % kPrivateUnit != 0 || address % kPrivateUnit != 0) {
        return 0;
    }
    const u32 from = offset / kPrivateUnit;
    const u32 count = bytes / kPrivateUnit;
    if (u64{from} + count > st->units) {
        return 0;
    }
    const u16* places = st->places();
    for (u32 u = from; u < from + count; ++u) {
        if (places[u] != kHidden) {
            return 0;
        }
    }
    u32 first = 0;
    if (address == 0) {
        first = find_run(*s, count);
        if (first == kNone) {
            return 0;
        }
    } else {
        if (!in_private_window(address) || u64{address} + bytes > kPrivateWindowEnd) {
            return 0;
        }
        first = (address - kPrivateWindowStart) / kPrivateUnit;
        for (u32 u = first; u < first + count; ++u) {
            if (s->shown[u] != nullptr) {
                return 0;
            }
        }
    }
    show(st, from, count, first);
    return kPrivateWindowStart + first * kPrivateUnit;
}

bool PrivateSpaces::unmap(u64 key, u32 address, u32 bytes) {
    Space* s = space_of(key);
    if (s == nullptr || bytes == 0 || address % kPrivateUnit != 0 ||
        bytes % kPrivateUnit != 0 || !in_private_window(address) ||
        u64{address} + bytes > kPrivateWindowEnd) {
        return false;
    }
    const u32 first = (address - kPrivateWindowStart) / kPrivateUnit;
    const u32 count = bytes / kPrivateUnit;
    for (u32 u = first; u < first + count; ++u) {
        if (s->shown[u] != nullptr && s->shown[u]->anonymous) {
            return false;
        }
    }
    for (u32 u = first; u < first + count;) {
        if (s->shown[u] == nullptr) {
            ++u;
            continue;
        }
        u32 n = 1;
        while (u + n < first + count && s->shown[u + n] != nullptr) {
            ++n;
        }
        hide(*s, u, n);
        u += n;
    }
    return true;
}

u32 PrivateSpaces::units_held() const {
    u32 total = 0;
    for (const Space* s : spaces_) {
        total += s->units;
    }
    return total;
}

PrivateFigures PrivateSpaces::figures(u64 key) const {
    PrivateFigures f;
    f.pool_units = enabled() ? host_.blocks_left(host_.ctx) : 0;
    f.program_limit = limit_;
    const Space* s = space_of(key);
    if (s == nullptr) {
        f.free_window_units = kPrivateUnits;
        f.largest_free_run = kPrivateUnits;
        return f;
    }
    f.program_units = s->units;
    u32 run = 0;
    for (u32 u = 0; u < kPrivateUnits; ++u) {
        if (s->shown[u] != nullptr) {
            run = 0;
            continue;
        }
        ++f.free_window_units;
        ++run;
        if (run > f.largest_free_run) {
            f.largest_free_run = run;
        }
    }
    return f;
}

bool PrivateSpaces::reaches(u64 key, u32 address, u32 bytes) const {
    if (spaces_.empty() || !in_private_window(address) ||
        u64{address} + bytes > kPrivateWindowEnd) {
        return false;
    }
    const Space* s = space_of(key);
    if (s == nullptr) {
        return false;
    }
    const u32 last = bytes == 0 ? address : address + bytes - 1;
    for (u32 u = (address - kPrivateWindowStart) / kPrivateUnit;
         u <= (last - kPrivateWindowStart) / kPrivateUnit; ++u) {
        if (s->shown[u] == nullptr) {
            return false;
        }
    }
    return true;
}

u32 PrivateSpaces::enter(u64 key) {
    const Space* s = space_of(key);
    if (s == nullptr) {
        return 0;
    }
    host_.install(host_.ctx, s->tables);
    return kPrivateWindowEnd;
}

u32 PrivateSpaces::end(u64 key) {
    const u32 at = key_place(key);
    if (at == spaces_.size() || spaces_[at]->key != key) {
        return 0;
    }
    Space* s = spaces_[at];
    const u32 units = s->units;
    // The tables go first, from every processor: then nothing reaches the
    // blocks any more.
    host_.destroy(host_.ctx, s->tables);
    for (Store* st : s->stores) {
        give_blocks(*st);
        TableMemory::give(st);
    }
    s->~Space();
    TableMemory::give(s);
    spaces_.erase(at);
    return units;
}

void PrivateSpaces::end_all() {
    while (!spaces_.empty()) {
        end(spaces_.back()->key);
    }
}

}
