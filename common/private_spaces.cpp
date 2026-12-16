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
    for (Space& s : spaces_) {
        if (s.window != nullptr) {
            TableMemory::give(s.window);
        }
        s = Space{};
    }
    for (u32 i = 0; i < stores_.size(); ++i) {
        if (stores_[i].phys != nullptr) {
            TableMemory::give(stores_[i].phys);
        }
    }
    stores_.clear();
    used_ = 0;
    host_ = host;
    limit_ = limit_units;
}

u32 PrivateSpaces::units_for(u32 bytes) {
    return static_cast<u32>((u64{bytes} + kPrivateUnit - 1) / kPrivateUnit);
}

u32 PrivateSpaces::space_of(u64 key) const {
    for (u32 i = 0; used_ != 0 && i < kMaxSpaces; ++i) {
        if (spaces_[i].used && spaces_[i].key == key) {
            return i;
        }
    }
    return kNone;
}

u32 PrivateSpaces::make_space(u64 key) {
    const u32 found = space_of(key);
    if (found != kNone) {
        return found;
    }
    for (u32 i = 0; i < kMaxSpaces; ++i) {
        if (spaces_[i].used) {
            continue;
        }
        u32* window = static_cast<u32*>(TableMemory::take(sizeof(u32) * kPrivateUnits));
        if (window == nullptr) {
            return kNone;
        }
        void* tables = host_.create(host_.ctx);
        if (tables == nullptr) {
            TableMemory::give(window);
            return kNone;
        }
        __builtin_memset(window, 0, sizeof(u32) * kPrivateUnits);
        spaces_[i] = Space{key, window, tables, 0, true};
        ++used_;
        return i;
    }
    return kNone;
}

void PrivateSpaces::drop_space(u32 space) {
    TableMemory::give(spaces_[space].window);
    spaces_[space] = Space{};
    --used_;
}

u32 PrivateSpaces::store_of(u32 space, u32 handle) const {
    for (u32 i = 0; handle != 0 && i < stores_.size(); ++i) {
        if (stores_[i].handle == handle && stores_[i].space == space) {
            return i;
        }
    }
    return kNone;
}

u32 PrivateSpaces::make_store(u32 space, u32 units, bool anonymous) {
    Space& s = spaces_[space];
    if (units == 0 || units > kMaxStoreUnits || units > limit_ || s.units > limit_ - units) {
        return kNone;
    }
    u32 at = 0;
    while (at < stores_.size() && stores_[at].handle != 0) {
        ++at;
    }
    if (at == stores_.size() && (at == kMaxStores || !stores_.push_back(Store{}))) {
        return kNone;
    }
    u64* phys = static_cast<u64*>(TableMemory::take(units * (sizeof(u64) + sizeof(u16))));
    if (phys == nullptr) {
        return kNone;
    }
    for (u32 u = 0; u < units; ++u) {
        phys[u] = host_.take_block(host_.ctx);
        if (phys[u] == 0) {
            for (u32 v = 0; v < u; ++v) {
                host_.give_block(host_.ctx, phys[v]);
            }
            TableMemory::give(phys);
            return kNone;
        }
    }
    stores_[at] = Store{next_handle_, space, units, anonymous, phys};
    next_handle_ = next_handle_ == 0xFFFFFFFFu ? 1 : next_handle_ + 1;
    u16* p = places(stores_[at]);
    for (u32 u = 0; u < units; ++u) {
        p[u] = kHidden;
    }
    s.units += units;
    return at;
}

// Gives the store's blocks back: callers hide it first.
void PrivateSpaces::drop_store(u32 store) {
    Store& st = stores_[store];
    for (u32 u = 0; u < st.units; ++u) {
        host_.give_block(host_.ctx, st.phys[u]);
    }
    TableMemory::give(st.phys);
    spaces_[st.space].units -= st.units;
    st = Store{};
}

u32 PrivateSpaces::find_run(const Space& s, u32 units) const {
    u32 run = 0;
    for (u32 u = 0; u < kPrivateUnits; ++u) {
        run = s.window[u] == 0 ? run + 1 : 0;
        if (run == units) {
            return u + 1 - units;
        }
    }
    return kNone;
}

void PrivateSpaces::show(u32 space, u32 store, u32 from, u32 count, u32 first) {
    Store& st = stores_[store];
    u16* p = places(st);
    for (u32 i = 0; i < count; ++i) {
        spaces_[space].window[first + i] = entry(store, from + i);
        p[from + i] = static_cast<u16>(first + i);
        host_.map(host_.ctx, spaces_[space].tables, first + i, st.phys[from + i]);
    }
}

// The host hides the units, everywhere, before the books say they are
// free: no block goes back while a processor may still reach it.
void PrivateSpaces::hide(u32 space, u32 first, u32 count) {
    host_.unmap(host_.ctx, spaces_[space].tables, first, count);
    u32* window = spaces_[space].window;
    for (u32 u = first; u < first + count; ++u) {
        if (window[u] != 0) {
            places(stores_[store_in(window[u])])[unit_in(window[u])] = kHidden;
            window[u] = 0;
        }
    }
}

// Hides each run of the store's shown units with one call.
void PrivateSpaces::hide_store(u32 store) {
    const Store& st = stores_[store];
    const u16* p = places(st);
    for (u32 u = 0; u < st.units;) {
        if (p[u] == kHidden) {
            ++u;
            continue;
        }
        u32 n = 1;
        while (u + n < st.units && p[u + n] == p[u] + n) {
            ++n;
        }
        hide(st.space, p[u], n);
        u += n;
    }
}

u32 PrivateSpaces::alloc(u64 key, u32 bytes, u32 flags) {
    const u32 units = units_for(bytes);
    if (!enabled() || flags != 0 || units == 0 || units > kPrivateUnits) {
        return 0;
    }
    const u32 space = make_space(key);
    if (space == kNone) {
        return 0;
    }
    const u32 first = find_run(spaces_[space], units);
    if (first == kNone) {
        return 0;
    }
    const u32 store = make_store(space, units, true);
    if (store == kNone) {
        return 0;
    }
    show(space, store, 0, units, first);
    return kPrivateWindowStart + first * kPrivateUnit;
}

void PrivateSpaces::free(u64 key, u32 address) {
    const u32 space = space_of(key);
    if (space == kNone || !in_private_window(address) ||
        (address - kPrivateWindowStart) % kPrivateUnit != 0) {
        return;
    }
    const u32 e = spaces_[space].window[(address - kPrivateWindowStart) / kPrivateUnit];
    if (e == 0 || !stores_[store_in(e)].anonymous || unit_in(e) != 0) {
        return;
    }
    hide_store(store_in(e));
    drop_store(store_in(e));
}

u32 PrivateSpaces::create_store(u64 key, u32 bytes, u32 flags) {
    const u32 units = units_for(bytes);
    if (!enabled() || flags != 0 || units == 0) {
        return 0;
    }
    const u32 space = make_space(key);
    if (space == kNone) {
        return 0;
    }
    const u32 store = make_store(space, units, false);
    return store == kNone ? 0 : stores_[store].handle;
}

void PrivateSpaces::delete_store(u64 key, u32 handle) {
    const u32 space = space_of(key);
    const u32 store = space == kNone ? kNone : store_of(space, handle);
    if (store == kNone || stores_[store].anonymous) {
        return;
    }
    hide_store(store);
    drop_store(store);
}

u32 PrivateSpaces::map(u64 key, u32 handle, u32 offset, u32 bytes, u32 address) {
    const u32 space = space_of(key);
    const u32 store = space == kNone ? kNone : store_of(space, handle);
    if (store == kNone || stores_[store].anonymous || bytes == 0 || offset % kPrivateUnit != 0 ||
        bytes % kPrivateUnit != 0 || address % kPrivateUnit != 0) {
        return 0;
    }
    const Store& st = stores_[store];
    const u32 from = offset / kPrivateUnit;
    const u32 count = bytes / kPrivateUnit;
    if (u64{from} + count > st.units) {
        return 0;
    }
    for (u32 u = from; u < from + count; ++u) {
        if (places(st)[u] != kHidden) {
            return 0;
        }
    }
    u32 first = 0;
    if (address == 0) {
        first = find_run(spaces_[space], count);
        if (first == kNone) {
            return 0;
        }
    } else {
        if (!in_private_window(address) || u64{address} + bytes > kPrivateWindowEnd) {
            return 0;
        }
        first = (address - kPrivateWindowStart) / kPrivateUnit;
        for (u32 u = first; u < first + count; ++u) {
            if (spaces_[space].window[u] != 0) {
                return 0;
            }
        }
    }
    show(space, store, from, count, first);
    return kPrivateWindowStart + first * kPrivateUnit;
}

bool PrivateSpaces::unmap(u64 key, u32 address, u32 bytes) {
    const u32 space = space_of(key);
    if (space == kNone || bytes == 0 || address % kPrivateUnit != 0 ||
        bytes % kPrivateUnit != 0 || !in_private_window(address) ||
        u64{address} + bytes > kPrivateWindowEnd) {
        return false;
    }
    const u32 first = (address - kPrivateWindowStart) / kPrivateUnit;
    const u32 count = bytes / kPrivateUnit;
    const u32* window = spaces_[space].window;
    for (u32 u = first; u < first + count; ++u) {
        if (window[u] != 0 && stores_[store_in(window[u])].anonymous) {
            return false;
        }
    }
    for (u32 u = first; u < first + count;) {
        if (window[u] == 0) {
            ++u;
            continue;
        }
        u32 n = 1;
        while (u + n < first + count && window[u + n] != 0) {
            ++n;
        }
        hide(space, u, n);
        u += n;
    }
    return true;
}

PrivateFigures PrivateSpaces::figures(u64 key) const {
    PrivateFigures f;
    f.pool_units = enabled() ? host_.blocks_left(host_.ctx) : 0;
    f.program_limit = limit_;
    const u32 space = space_of(key);
    if (space == kNone) {
        f.free_window_units = kPrivateUnits;
        f.largest_free_run = kPrivateUnits;
        return f;
    }
    const Space& s = spaces_[space];
    f.program_units = s.units;
    u32 run = 0;
    for (u32 u = 0; u < kPrivateUnits; ++u) {
        if (s.window[u] != 0) {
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
    if (used_ == 0 || !in_private_window(address) || u64{address} + bytes > kPrivateWindowEnd) {
        return false;
    }
    const u32 space = space_of(key);
    if (space == kNone) {
        return false;
    }
    const u32 last = bytes == 0 ? address : address + bytes - 1;
    for (u32 u = (address - kPrivateWindowStart) / kPrivateUnit;
         u <= (last - kPrivateWindowStart) / kPrivateUnit; ++u) {
        if (spaces_[space].window[u] == 0) {
            return false;
        }
    }
    return true;
}

u32 PrivateSpaces::enter(u64 key) {
    const u32 space = space_of(key);
    if (space == kNone) {
        return 0;
    }
    host_.install(host_.ctx, spaces_[space].tables);
    return kPrivateWindowEnd;
}

u32 PrivateSpaces::end(u64 key) {
    const u32 space = space_of(key);
    if (space == kNone) {
        return 0;
    }
    const u32 units = spaces_[space].units;
    // The tables go first, from every processor: then nothing reaches the
    // blocks any more.
    host_.destroy(host_.ctx, spaces_[space].tables);
    for (u32 i = 0; i < stores_.size(); ++i) {
        if (stores_[i].handle != 0 && stores_[i].space == space) {
            drop_store(i);
        }
    }
    drop_space(space);
    return units;
}

void PrivateSpaces::end_all() {
    for (u32 i = 0; i < kMaxSpaces; ++i) {
        if (spaces_[i].used) {
            end(spaces_[i].key);
        }
    }
}

}
