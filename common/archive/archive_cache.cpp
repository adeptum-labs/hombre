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

#include "archive_cache.hpp"

namespace hombre {

ArchiveCache::ArchiveCache(const HighBlockSource& source) : arena_(source) {}

ArchiveCache::~ArchiveCache() {
    for (u32 i = 0; i < slots_.size(); ++i) {
        if (slots_[i].live) {
            destroy_item(i);
        }
    }
}

ArchiveArena& ArchiveCache::arena() {
    return arena_;
}

// An eighth mirrors the block cache's share so the cache never holds more
// than that share of the memory not already in blocks.
u64 ArchiveCache::budget(u64 free_bytes, u64 held, u64 working_set) {
    const u64 share = (free_bytes + held) / 8;
    return share > working_set ? share : working_set;
}

// Eight state images per checkpoint keeps re-decoding between checkpoints small.
u32 ArchiveCache::spacing(u32 state_bytes, u32 page_bytes) {
    const u64 page = page_bytes != 0 ? page_bytes : kPageBytes;
    const u64 state = 8ull * state_bytes;
    const u64 rounded = state == 0 ? 0 : (state + page - 1) / page * page;
    return static_cast<u32>(rounded > page ? rounded : page);
}

u64 ArchiveCache::current_budget() const {
    return budget(arena_.source_free_bytes(), arena_.held_bytes(), working_set_);
}

void ArchiveCache::set_working_set(u64 bytes) {
    working_set_ = bytes;
}

ArchiveCache::Slot* ArchiveCache::slot(u32 item) {
    if (item >= slots_.size() || !slots_[item].live) {
        return nullptr;
    }
    return &slots_[item];
}

const ArchiveCache::Slot* ArchiveCache::slot(u32 item) const {
    if (item >= slots_.size() || !slots_[item].live) {
        return nullptr;
    }
    return &slots_[item];
}

int ArchiveCache::compare(const Key& a, const Key& b) {
    if (a.volume != b.volume) {
        return a.volume < b.volume ? -1 : 1;
    }
    if (a.stream != b.stream) {
        return a.stream < b.stream ? -1 : 1;
    }
    if (a.kind != b.kind) {
        return static_cast<u8>(a.kind) < static_cast<u8>(b.kind) ? -1 : 1;
    }
    if (a.offset != b.offset) {
        return a.offset < b.offset ? -1 : 1;
    }
    return 0;
}

u32 ArchiveCache::lower_bound(const Key& key) const {
    u32 lo = 0;
    u32 hi = order_.size();
    while (lo < hi) {
        const u32 mid = lo + (hi - lo) / 2;
        if (compare(slots_[order_[mid]].key, key) < 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

u32 ArchiveCache::find_key(const Key& key) const {
    const u32 at = lower_bound(key);
    if (at < order_.size() && compare(slots_[order_[at]].key, key) == 0) {
        return order_[at];
    }
    return kNoItem;
}

void ArchiveCache::destroy_key(const Key& key) {
    const u32 item = find_key(key);
    if (item != kNoItem) {
        destroy_item(item);
    }
}

u32 ArchiveCache::allocate_slot() {
    if (free_head_ != kNoItem) {
        const u32 item = free_head_;
        free_head_ = slots_[item].next_free;
        return item;
    }
    if (!slots_.push_back(Slot{})) {
        return kNoItem;
    }
    return slots_.size() - 1;
}

void ArchiveCache::release_slot(u32 item) {
    slots_[item].live = false;
    slots_[item].next_free = free_head_;
    free_head_ = item;
}

u32 ArchiveCache::insert(const Key& key, u8* data, void* object, Destroy destroy, u64 bytes) {
    const u32 pos = lower_bound(key);
    const u32 item = allocate_slot();
    if (item == kNoItem) {
        return kNoItem;
    }
    Slot& s = slots_[item];
    s.key = key;
    s.data = data;
    s.object = object;
    s.destroy = destroy;
    s.bytes = bytes;
    s.used = ++clock_;
    s.pins = 1;
    s.owned = data != nullptr;
    s.live = true;
    if (!order_.insert(pos, item)) {
        release_slot(item);
        return kNoItem;
    }
    for (u32 i = pos; i < order_.size(); ++i) {
        slots_[order_[i]].sorted = i;
    }
    total_ += bytes;
    ++count_;
    return item;
}

void ArchiveCache::destroy_item(u32 item) {
    Slot& s = slots_[item];
    order_.erase(s.sorted);
    for (u32 i = s.sorted; i < order_.size(); ++i) {
        slots_[order_[i]].sorted = i;
    }
    if (s.owned) {
        arena_.give(s.data);
    } else if (s.destroy != nullptr) {
        s.destroy(s.object, arena_);
    }
    total_ -= s.bytes;
    --count_;
    release_slot(item);
}

void ArchiveCache::touch(Slot& s) {
    s.used = ++clock_;
}

u32 ArchiveCache::victim() const {
    u32 best = kNoItem;
    u64 oldest = 0;
    for (u32 i = 0; i < slots_.size(); ++i) {
        const Slot& s = slots_[i];
        if (s.live && s.pins == 0 && (best == kNoItem || s.used < oldest)) {
            best = i;
            oldest = s.used;
        }
    }
    return best;
}

u32 ArchiveCache::find(const Key& key) {
    const u32 item = find_key(key);
    if (item == kNoItem) {
        return kNoItem;
    }
    Slot& s = slots_[item];
    touch(s);
    ++s.pins;
    return item;
}

u32 ArchiveCache::find_floor(const Key& key) {
    u32 lo = 0;
    u32 hi = order_.size();
    while (lo < hi) {
        const u32 mid = lo + (hi - lo) / 2;
        if (compare(slots_[order_[mid]].key, key) <= 0) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo == 0) {
        return kNoItem;
    }
    const u32 item = order_[lo - 1];
    Slot& s = slots_[item];
    if (s.key.volume != key.volume || s.key.stream != key.stream || s.key.kind != key.kind) {
        return kNoItem;
    }
    touch(s);
    ++s.pins;
    return item;
}

u32 ArchiveCache::add(const Key& key, u64 bytes) {
    if (bytes == 0 || bytes > ArchiveArena::kBlockBytes) {
        return kNoItem;
    }
    destroy_key(key);
    for (;;) {
        while (total_ + bytes > current_budget()) {
            if (!evict_one()) {
                break;
            }
        }
        void* p = arena_.take(bytes);
        if (p != nullptr) {
            const u32 item =
                insert(key, static_cast<u8*>(p), nullptr, nullptr, bytes);
            if (item == kNoItem) {
                arena_.give(p);
                return kNoItem;
            }
            return item;
        }
        if (!evict_one()) {
            return kNoItem;
        }
    }
}

u32 ArchiveCache::add_object(const Key& key, void* object, u64 bytes, Destroy destroy) {
    destroy_key(key);
    const u32 item = insert(key, nullptr, object, destroy, bytes);
    if (item == kNoItem) {
        if (destroy != nullptr) {
            destroy(object, arena_);
        }
        return kNoItem;
    }
    while (total_ > current_budget()) {
        if (!evict_one()) {
            break;
        }
    }
    return item;
}

u8* ArchiveCache::data(u32 item) const {
    const Slot* s = slot(item);
    return s != nullptr ? s->data : nullptr;
}

void* ArchiveCache::object(u32 item) const {
    const Slot* s = slot(item);
    return s != nullptr ? s->object : nullptr;
}

u64 ArchiveCache::offset(u32 item) const {
    const Slot* s = slot(item);
    return s != nullptr ? s->key.offset : 0;
}

u64 ArchiveCache::bytes(u32 item) const {
    const Slot* s = slot(item);
    return s != nullptr ? s->bytes : 0;
}

void ArchiveCache::pin(u32 item) {
    Slot* s = slot(item);
    if (s != nullptr) {
        ++s->pins;
    }
}

void ArchiveCache::unpin(u32 item) {
    Slot* s = slot(item);
    if (s != nullptr && s->pins > 0) {
        --s->pins;
    }
}

void ArchiveCache::unpin_all() {
    for (Slot& s : slots_) {
        if (s.live) {
            s.pins = 0;
        }
    }
}

void ArchiveCache::remove(u32 item) {
    if (slot(item) != nullptr) {
        destroy_item(item);
    }
}

bool ArchiveCache::evict_one() {
    const u32 item = victim();
    if (item == kNoItem) {
        return false;
    }
    destroy_item(item);
    return true;
}

u64 ArchiveCache::trim(u64 bytes) {
    const u64 block = ArchiveArena::kBlockBytes;
    const u64 wanted = bytes / block + (bytes % block != 0 ? 1 : 0);
    const u32 start = arena_.blocks_held();
    u64 freed = 0;
    while (freed < wanted) {
        if (!evict_one()) {
            break;
        }
        freed = u64{start - arena_.blocks_held()};
    }
    return freed * block;
}

void ArchiveCache::drop_volume(u32 volume) {
    for (u32 i = 0; i < slots_.size(); ++i) {
        if (slots_[i].live && slots_[i].key.volume == volume) {
            destroy_item(i);
        }
    }
}

void ArchiveCache::drop_stream(u32 volume, u32 stream) {
    for (u32 i = 0; i < slots_.size(); ++i) {
        if (slots_[i].live && slots_[i].key.volume == volume && slots_[i].key.stream == stream) {
            destroy_item(i);
        }
    }
}

}
