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

#include "../high_store.hpp"
#include "../nothrow_array.hpp"
#include "../types.hpp"
#include "archive_arena.hpp"

namespace hombre {

// Decoded archive pages, checkpoints and live decoders in one LRU order over
// all volumes. Everything lives in the arena over the source, so whole blocks
// return to it once the last item in them is gone. Not thread safe: its users
// hold the library lock.
class ArchiveCache {
public:
    static constexpr u32 kPageBytes = 65536;           // matches the LZX window, not a limit
    static constexpr u32 kNoItem = 0xFFFFFFFF;
    enum class Kind : u8 { Page, Checkpoint, Decoder };
    struct Key { u32 volume; u32 stream; Kind kind; u64 offset; };
    using Destroy = void (*)(void* object, ArchiveArena& arena);

    explicit ArchiveCache(const HighBlockSource& source);
    ~ArchiveCache();  // destroys every item, pinned or not
    ArchiveArena& arena();

    static u64 budget(u64 free_bytes, u64 held, u64 working_set);
    static u32 spacing(u32 state_bytes, u32 page_bytes = kPageBytes);
    u64 current_budget() const;
    void set_working_set(u64 bytes);
    u64 total_bytes() const { return total_; }
    u32 count() const { return count_; }
    // Items with a pin; zero between reads.
    u32 pinned_count() const {
        u32 n = 0;
        for (const Slot& s : slots_) {
            n += s.live && s.pins > 0 ? 1u : 0u;
        }
        return n;
    }

    // A found item is pinned (pin count + 1) and becomes the most recently used.
    u32 find(const Key& key);
    // The item of this volume/stream/kind with the greatest offset <= offset.
    u32 find_floor(const Key& key);
    u32 add(const Key& key, u64 bytes);
    u32 add_object(const Key& key, void* object, u64 bytes, Destroy destroy);
    u8* data(u32 item) const;
    void* object(u32 item) const;
    u64 offset(u32 item) const;
    u64 bytes(u32 item) const;
    void pin(u32 item);
    void unpin(u32 item);
    void unpin_all();
    void remove(u32 item);
    bool evict_one();
    u64 trim(u64 bytes);
    void drop_volume(u32 volume);
    void drop_stream(u32 volume, u32 stream);

private:
    struct Slot {
        Key key{};
        u8* data = nullptr;
        void* object = nullptr;
        Destroy destroy = nullptr;
        u64 bytes = 0;
        u64 used = 0;
        u32 pins = 0;
        u32 sorted = 0;
        u32 next_free = kNoItem;
        bool owned = false;
        bool live = false;
    };

    Slot* slot(u32 item);
    const Slot* slot(u32 item) const;
    static int compare(const Key& a, const Key& b);
    u32 lower_bound(const Key& key) const;
    u32 find_key(const Key& key) const;
    void destroy_key(const Key& key);
    u32 allocate_slot();
    void release_slot(u32 item);
    u32 insert(const Key& key, u8* data, void* object, Destroy destroy, u64 bytes);
    void destroy_item(u32 item);
    void touch(Slot& s);
    u32 victim() const;

    ArchiveArena arena_;
    NothrowArray<Slot> slots_;
    NothrowArray<u32> order_;  // handles in key order for binary search
    u32 free_head_ = kNoItem;
    u64 clock_ = 0;
    u64 total_ = 0;
    u32 count_ = 0;
    u64 working_set_ = 0;
};

}
