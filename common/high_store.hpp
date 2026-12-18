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

// Where a HighStore takes its memory: whole 2 MiB blocks by physical
// address, and the kernel's pointer to one.
struct HighBlockSource {
    void* ctx = nullptr;
    u64 (*take)(void* ctx) = nullptr;  // 0 when there is none
    void (*give)(void* ctx, u64 phys) = nullptr;
    u8* (*at)(void* ctx, u64 phys) = nullptr;
    u64 (*free_bytes)(void* ctx) = nullptr;  // the bytes the source could still hand out
};

// Objects of up to 4 GiB in memory the guest cannot reach, for the files
// of RAM:. An object is a tree of 4 KiB pages: its root is its one data
// page while it has one, else a page of 512 addresses, each of a data page
// or of a page of addresses one level down. Objects grow in place, so a
// growing file is never copied. The pages come from 2 MiB blocks of the
// source, and a block whose pages are all free again goes back to it.
//
// Not thread safe: dos, its one user, holds the library lock.
class HighStore {
public:
    static constexpr u32 kPageBytes = 4096;
    static constexpr u32 kFanOut = 512;
    static constexpr u64 kBlockBytes = 2ull << 20;

    constexpr HighStore() = default;

    // The source of the objects' memory; the table grows as needed.
    bool init(const HighBlockSource& source);

    // A new object with room for bytes, at least one page; 0 when memory
    // or the table ran out.
    u32 create(u32 bytes);
    // Room for at least bytes; it never shrinks. False when memory ran
    // out: the contents stay, with the pages it got on the way.
    bool grow(u32 handle, u32 bytes);
    void destroy(u32 handle);

    // [pos, pos + n) must lie within room(handle); otherwise, or for no
    // object, nothing is read or written.
    void read(u32 handle, u32 pos, u8* dst, u32 n) const;
    void write(u32 handle, u32 pos, const u8* src, u32 n);

    // A cleared page for its user's own tables, counted in pages_used; 0
    // when memory ran out.
    u64 take_table_page() { return take_page(true); }
    void give_table_page(u64 phys) { give_page(phys); }
    // The kernel's pointer to such a page.
    u8* table_page(u64 phys) const { return page(phys); }

    u64 room(u32 handle) const;
    u32 blocks_held() const { return chunks_.size(); }
    u64 pages_used() const { return pages_used_; }

private:
    struct Object {
        u64 root = 0;
        u32 pages = 0;  // data pages
        u8 height = 0;  // levels of address pages above them
        bool used = false;
    };
    // A block of the source, and which of its 512 pages are taken.
    struct Chunk {
        u64 phys = 0;
        u64 taken[8]{};
        u32 used = 0;
    };

    static u64 span(u8 height);
    Object* object(u32 handle);
    const Object* object(u32 handle) const;
    u8* page(u64 phys) const { return source_.at(source_.ctx, phys); }
    u64* addresses(u64 phys) const { return reinterpret_cast<u64*>(page(phys)); }
    u64 data_page(const Object& o, u32 index) const;
    bool add_page(Object& o);
    void free_tree(u64 node, u8 height, u64 pages);
    u64 take_page(bool clear);
    void give_page(u64 phys);
    u32 chunk_of(u64 phys) const;

    HighBlockSource source_{};
    NothrowArray<Object> objects_;
    NothrowArray<u32> free_;      // handles of destroyed objects
    NothrowArray<Chunk> chunks_;  // in address order
    u32 hint_ = 0;
    u64 pages_used_ = 0;
};

}
