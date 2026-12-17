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

#include "high_store.hpp"

namespace hombre {

namespace {

// 4 GiB of pages: a dos file is at most 4 GiB - 1 bytes.
constexpr u32 kMostPages = 1u << 20;

u32 pages_for(u32 bytes) {
    return bytes == 0 ? 1 : static_cast<u32>((u64{bytes} + HighStore::kPageBytes - 1) /
                                             HighStore::kPageBytes);
}

}  // namespace

bool HighStore::init(const HighBlockSource& source) {
    source_ = source;
    objects_.clear();
    free_.clear();
    chunks_.clear();
    hint_ = 0;
    pages_used_ = 0;
    return true;
}

// The data pages a tree of that height holds.
u64 HighStore::span(u8 height) {
    u64 pages = 1;
    for (u8 i = 0; i < height; ++i) {
        pages *= kFanOut;
    }
    return pages;
}

HighStore::Object* HighStore::object(u32 handle) {
    if (handle == 0 || handle > objects_.size() || !objects_[handle - 1].used) {
        return nullptr;
    }
    return &objects_[handle - 1];
}

const HighStore::Object* HighStore::object(u32 handle) const {
    if (handle == 0 || handle > objects_.size() || !objects_[handle - 1].used) {
        return nullptr;
    }
    return &objects_[handle - 1];
}

u32 HighStore::create(u32 bytes) {
    u32 handle = 0;
    if (!free_.empty()) {
        handle = free_.back();
        free_.pop_back();
        objects_[handle - 1] = Object{0, 0, 0, true};
    } else {
        if (!objects_.push_back(Object{0, 0, 0, true})) {
            return 0;
        }
        if (!free_.reserve(objects_.size())) {
            objects_.pop_back();
            return 0;
        }
        handle = objects_.size();
    }
    if (!grow(handle, bytes)) {
        destroy(handle);
        return 0;
    }
    return handle;
}

bool HighStore::grow(u32 handle, u32 bytes) {
    Object* o = object(handle);
    if (o == nullptr) {
        return false;
    }
    const u32 wanted = pages_for(bytes);
    while (o->pages < wanted) {
        if (!add_page(*o)) {
            return false;
        }
    }
    return true;
}

void HighStore::destroy(u32 handle) {
    Object* o = object(handle);
    if (o == nullptr) {
        return;
    }
    if (o->pages != 0) {
        free_tree(o->root, o->height, o->pages);
    }
    *o = Object{};
    free_.push_back(handle);
}

u64 HighStore::room(u32 handle) const {
    const Object* o = object(handle);
    return o == nullptr ? 0 : u64{o->pages} * kPageBytes;
}

u64 HighStore::data_page(const Object& o, u32 index) const {
    u64 node = o.root;
    for (u8 level = o.height; level > 0; --level) {
        node = addresses(node)[(index / span(level - 1)) % kFanOut];
    }
    return node;
}

// Appends one data page with the address pages it needs: all of them, or
// none when memory runs out.
bool HighStore::add_page(Object& o) {
    const u32 index = o.pages;
    if (index >= kMostPages) {
        return false;
    }
    const bool raise = index != 0 && index == span(o.height);
    const u8 height = static_cast<u8>(o.height + (raise ? 1 : 0));
    // An address page starts at each level k below the top whose first
    // data page this is.
    u32 fresh = 0;
    for (u8 k = 1; k < height; ++k) {
        if (index % span(k) == 0) {
            ++fresh;
        }
    }
    const u32 count = 1 + (raise ? 1 : 0) + fresh;
    u64 got[4]{};
    for (u32 i = 0; i < count; ++i) {
        // The data page is written before it is read; address pages start
        // empty.
        got[i] = take_page(i != 0);
        if (got[i] == 0) {
            for (u32 j = 0; j < i; ++j) {
                give_page(got[j]);
            }
            return false;
        }
    }
    if (index == 0) {
        o.root = got[0];
        o.pages = 1;
        return true;
    }
    u32 next = 1;
    if (raise) {
        const u64 root = got[next++];
        addresses(root)[0] = o.root;
        o.root = root;
        o.height = height;
    }
    u64 node = o.root;
    for (u8 level = o.height; level > 1; --level) {
        u64& entry = addresses(node)[(index / span(level - 1)) % kFanOut];
        if (entry == 0) {
            entry = got[next++];
        }
        node = entry;
    }
    addresses(node)[index % kFanOut] = got[0];
    ++o.pages;
    return true;
}

void HighStore::free_tree(u64 node, u8 height, u64 pages) {
    if (height > 0) {
        const u64 below = span(height - 1);
        const u64* entries = addresses(node);
        for (u64 i = 0; i * below < pages; ++i) {
            const u64 left = pages - i * below;
            free_tree(entries[i], height - 1, left < below ? left : below);
        }
    }
    give_page(node);
}

void HighStore::read(u32 handle, u32 pos, u8* dst, u32 n) const {
    const Object* o = object(handle);
    if (o == nullptr || u64{pos} + n > u64{o->pages} * kPageBytes) {
        return;
    }
    while (n > 0) {
        const u32 offset = pos % kPageBytes;
        const u32 chunk = kPageBytes - offset < n ? kPageBytes - offset : n;
        __builtin_memcpy(dst, page(data_page(*o, pos / kPageBytes)) + offset, chunk);
        dst += chunk;
        pos += chunk;
        n -= chunk;
    }
}

void HighStore::write(u32 handle, u32 pos, const u8* src, u32 n) {
    const Object* o = object(handle);
    if (o == nullptr || u64{pos} + n > u64{o->pages} * kPageBytes) {
        return;
    }
    while (n > 0) {
        const u32 offset = pos % kPageBytes;
        const u32 chunk = kPageBytes - offset < n ? kPageBytes - offset : n;
        __builtin_memcpy(page(data_page(*o, pos / kPageBytes)) + offset, src, chunk);
        src += chunk;
        pos += chunk;
        n -= chunk;
    }
}

u64 HighStore::take_page(bool clear) {
    const u32 count = chunks_.size();
    u32 at = count;
    for (u32 n = 0; n < count; ++n) {
        const u32 i = (hint_ + n) % count;
        if (chunks_[i].used < kFanOut) {
            at = i;
            break;
        }
    }
    if (at == count) {
        const u64 block = source_.take != nullptr ? source_.take(source_.ctx) : 0;
        if (block == 0) {
            return 0;
        }
        u32 pos = 0;
        while (pos < count && chunks_[pos].phys < block) {
            ++pos;
        }
        Chunk fresh;
        fresh.phys = block;
        if (!chunks_.insert(pos, fresh)) {
            source_.give(source_.ctx, block);
            return 0;
        }
        at = pos;
    }
    hint_ = at;
    Chunk& c = chunks_[at];
    u32 bit = 0;
    for (u32 w = 0; w < 8; ++w) {
        if (c.taken[w] != ~u64{0}) {
            bit = w * 64 + static_cast<u32>(__builtin_ctzll(~c.taken[w]));
            break;
        }
    }
    c.taken[bit / 64] |= u64{1} << (bit % 64);
    ++c.used;
    ++pages_used_;
    const u64 phys = c.phys + u64{bit} * kPageBytes;
    if (clear) {
        __builtin_memset(page(phys), 0, kPageBytes);
    }
    return phys;
}

void HighStore::give_page(u64 phys) {
    const u32 at = chunk_of(phys);
    if (at == chunks_.size()) {
        return;
    }
    Chunk& c = chunks_[at];
    const u32 bit = static_cast<u32>((phys - c.phys) / kPageBytes);
    const u64 mask = u64{1} << (bit % 64);
    if ((c.taken[bit / 64] & mask) == 0) {
        return;
    }
    c.taken[bit / 64] &= ~mask;
    --c.used;
    --pages_used_;
    if (c.used == 0) {
        source_.give(source_.ctx, c.phys);
        chunks_.erase(at);
        hint_ = 0;
    }
}

// The chunk that holds phys, or chunks_.size() when none does.
u32 HighStore::chunk_of(u64 phys) const {
    u32 lo = 0;
    u32 hi = chunks_.size();
    while (lo < hi) {
        const u32 mid = lo + (hi - lo) / 2;
        if (chunks_[mid].phys + kBlockBytes <= phys) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < chunks_.size() && phys >= chunks_[lo].phys && phys < chunks_[lo].phys + kBlockBytes) {
        return lo;
    }
    return chunks_.size();
}

}
