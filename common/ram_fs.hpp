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

#include "dos_errors.hpp"
#include "dos_pattern.hpp"
#include "nothrow_array.hpp"
#include "table_memory.hpp"
#include "types.hpp"

#include <new>

namespace hombre {

// In-memory volume over a caller-provided store: the node table lives in
// pages of nodes, from the store past the guest or from table memory, and
// the contents live in the store, in guest memory or in memory the guest
// cannot reach.
class RamFs {
public:
    // fib_DiskKey is node + 1 and dos keeps keys from 0xFFF00000 up for its
    // built-in files.
    static constexpr u32 kMaxNodes = 0xFFF00000u - 1;
    static constexpr u32 kMaxName = 30;
    static constexpr u32 kMaxComment = 79;
    static constexpr u32 kNone = 0xFFFFFFFF;
    static constexpr u32 kTableBytes = 4096;

    struct Date {
        u32 days = 0;
        u32 minute = 0;
        u32 tick = 0;
    };

    struct Node {
        bool used = false;
        bool is_dir = false;
        u32 parent = kNone;
        u32 first_child = kNone;   // a directory's children, in ascending index order
        u32 last_child = kNone;
        u32 next_sibling = kNone;
        u32 prev_sibling = kNone;
        char name[kMaxName + 1]{};
        u32 protection = 0;  // Amiga semantics: a set low bit denies access
        Date date;
        char comment[kMaxComment + 1]{};
        u32 size = 0;
        u32 data = 0;
        u32 capacity = 0;
        u32 open_count = 0;
        u32 owner = 0;  // owner UID in the high word, GID in the low word
        // A file whose bytes still lie in a source: data and capacity are 0
        // and size is the length there. kNone for every other node.
        u32 source = kNone;
    };

    static constexpr u32 kNodesPerPage = kTableBytes / sizeof(Node);

    struct Store {
        void* ctx = nullptr;
        u32 (*alloc)(void* ctx, u32 bytes) = nullptr;
        void (*free)(void* ctx, u32 data, u32 bytes) = nullptr;
        // The n bytes at pos in the block data.
        void (*read)(void* ctx, u32 data, u32 pos, u8* dst, u32 n) = nullptr;
        void (*write)(void* ctx, u32 data, u32 pos, const u8* src, u32 n) = nullptr;
        void (*now)(void* ctx, u32& days, u32& minute, u32& tick) = nullptr;
        // Gives the block data room for bytes where it is, so it is never
        // copied; false when there is no memory. Null for a store whose
        // blocks cannot grow: a file then moves to a block twice as large.
        bool (*grow)(void* ctx, u32 data, u32 bytes) = nullptr;
        // A cleared page of kTableBytes for the node table: its address in at
        // and a number that names it to give_table. False when there is no
        // memory. Null take_table: the pages come from TableMemory.
        bool (*take_table)(void* ctx, void*& at, u64& id) = nullptr;
        void (*give_table)(void* ctx, u64 id) = nullptr;
        // The n bytes at pos of the source a backed file names, to dst; an
        // error code of dos_errors.hpp, 0 when all n were read. It gets
        // source_ctx, not ctx, which the other hooks share with their owner.
        // Both are null for a volume without backed files.
        void* source_ctx = nullptr;
        u32 (*read_source)(void* source_ctx, u32 source, u32 pos, u8* dst, u32 n) = nullptr;
    };

    constexpr RamFs() = default;
    ~RamFs() {
        // What the files hold goes back to the store; a reset() or a volume
        // that never had a store leaves nothing to give.
        if (store_.free != nullptr) {
            for (u32 i = 0; i < count_; ++i) {
                if (at(i).used) {
                    free_data(at(i));
                }
            }
        }
        for (const Page& page : pages_) {
            give_page(page);
        }
    }
    RamFs(const RamFs&) = delete;
    RamFs& operator=(const RamFs&) = delete;

    // Forgets store pages without giving them back (their memory is gone),
    // gives TableMemory pages back and empties everything. valid(0) is then
    // false.
    void reset() {
        for (const Page& page : pages_) {
            if (!page.from_store) {
                TableMemory::give(page.nodes);
            }
        }
        pages_.clear();
        free_.clear();
        count_ = 0;
        used_ = 0;
        bytes_ = 0;
        backed_ = 0;
        store_ = Store{};
        ++dir_changes_;
    }

    // Frees the old volume, gives every table page back and makes a new
    // root. False when there is no page for the root; every call then
    // answers as for an empty table.
    bool init(const Store& store, const char* root_name = "Ram Disk") {
        if (store_.free != nullptr) {
            for (u32 i = 0; i < count_; ++i) {
                if (at(i).used) {
                    free_data(at(i));
                }
            }
        }
        for (const Page& page : pages_) {
            give_page(page);
        }
        pages_.clear();
        free_.clear();
        count_ = 0;
        used_ = 0;
        bytes_ = 0;
        backed_ = 0;
        store_ = store;
        ++dir_changes_;
        Page page{};
        if (!take_page(page)) {
            return false;
        }
        if (!free_.reserve(kNodesPerPage) || !pages_.push_back(page)) {
            give_page(page);
            return false;
        }
        count_ = 1;
        used_ = 1;
        Node& root = at(0);
        root.used = true;
        root.is_dir = true;
        root.parent = kNone;
        root.protection = 0;
        copy_text(root.name, kMaxName, root_name);
        stamp(root);
        return true;
    }

    // Renames the root, which rename() leaves alone.
    void set_root_name(const char* name) {
        if (valid(0) && name != nullptr) {
            copy_text(at(0).name, kMaxName, name);
        }
    }

    u32 find(u32 dir, const char* name, u32& out) const {
        const u32 error = check_parent(dir, name);
        return error != 0 ? error : find_child(dir, name, out);
    }

    u32 find_path(const char* path, u32& out) const {
        if (path == nullptr) {
            return ERROR_INVALID_COMPONENT_NAME;
        }
        if (path[0] == '\0') {
            out = 0;
            return 0;
        }
        u32 dir = 0;
        const char* component = path;
        while (true) {
            const char* end = component;
            while (*end != '\0' && *end != '/') {
                ++end;
            }
            char name[kMaxName + 1]{};
            const u32 length = static_cast<u32>(end - component);
            if (length == 0 || length > kMaxName) {
                return ERROR_INVALID_COMPONENT_NAME;
            }
            for (u32 i = 0; i < length; ++i) {
                if (component[i] == ':') {
                    return ERROR_INVALID_COMPONENT_NAME;
                }
                name[i] = component[i];
            }
            u32 child = kNone;
            const u32 error = find(dir, name, child);
            if (*end == '\0') {
                if (error != 0) {
                    return error;
                }
                out = child;
                return 0;
            }
            if (error != 0 || !at(child).is_dir) {
                return ERROR_DIR_NOT_FOUND;
            }
            dir = child;
            component = end + 1;
        }
    }

    u32 create_file(u32 dir, const char* name, u32& out) {
        const u32 error = check_parent(dir, name);
        if (error != 0) {
            return error;
        }
        u32 existing = kNone;
        if (find_child(dir, name, existing) == 0) {
            Node& f = at(existing);
            if (f.is_dir) {
                return ERROR_OBJECT_EXISTS;
            }
            if (f.open_count > 0) {
                return ERROR_OBJECT_IN_USE;
            }
            free_data(f);
            f.size = 0;
            stamp(f);
            out = existing;
            return 0;
        }
        u32 index = kNone;
        if (!take_free_node(index)) {
            return ERROR_DISK_FULL;
        }
        Node& f = at(index);
        f = Node{};
        f.used = true;
        f.parent = dir;
        copy_text(f.name, kMaxName, name);
        stamp(f);
        link_child(dir, index);
        ++used_;
        out = index;
        return 0;
    }

    // A file of size bytes that reads from source until it is written. An
    // existing file of the name is replaced; a directory of it is not. The
    // date is the clock's, for the caller to set.
    u32 create_backed(u32 dir, const char* name, u32 size, u32 source, u32& out) {
        u32 node = kNone;
        const u32 error = create_file(dir, name, node);
        if (error != 0) {
            return error;
        }
        Node& f = at(node);
        f.size = size;
        f.source = source;
        backed_ += size;
        out = node;
        return 0;
    }

    u32 create_dir(u32 dir, const char* name, u32& out) {
        const u32 error = check_parent(dir, name);
        if (error != 0) {
            return error;
        }
        u32 existing = kNone;
        if (find_child(dir, name, existing) == 0) {
            return ERROR_OBJECT_EXISTS;
        }
        u32 index = kNone;
        if (!take_free_node(index)) {
            return ERROR_DISK_FULL;
        }
        Node& d = at(index);
        d = Node{};
        d.used = true;
        d.is_dir = true;
        d.parent = dir;
        copy_text(d.name, kMaxName, name);
        stamp(d);
        link_child(dir, index);
        ++used_;
        out = index;
        ++dir_changes_;
        return 0;
    }

    u32 remove(u32 node) {
        if (!valid(node)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        Node& n = at(node);
        if (node == 0 || n.open_count > 0) {
            return ERROR_OBJECT_IN_USE;
        }
        if ((n.protection & 1u) != 0) {
            return ERROR_DELETE_PROTECTED;
        }
        if (n.is_dir && n.first_child != kNone) {
            return ERROR_DIRECTORY_NOT_EMPTY;
        }
        if (n.is_dir) {
            ++dir_changes_;
        }
        const u32 parent = n.parent;
        unlink_child(parent, node);
        free_data(n);
        at(node) = Node{};
        free_push(node);
        --used_;
        return 0;
    }

    u32 rename(u32 node, u32 new_dir, const char* new_name) {
        if (!valid(node)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        if (node == 0) {
            return ERROR_OBJECT_IN_USE;
        }
        const u32 error = check_parent(new_dir, new_name);
        if (error != 0) {
            return error;
        }
        for (u32 dir = new_dir; dir != kNone; dir = at(dir).parent) {
            if (dir == node) {
                return ERROR_OBJECT_IN_USE;
            }
        }
        u32 existing = kNone;
        if (find_child(new_dir, new_name, existing) == 0 && existing != node) {
            return ERROR_OBJECT_EXISTS;
        }
        Node& n = at(node);
        if (new_dir != n.parent) {
            unlink_child(n.parent, node);
            n.parent = new_dir;
            link_child(new_dir, node);
        }
        copy_text(n.name, kMaxName, new_name);
        if (n.is_dir) {
            ++dir_changes_;
        }
        return 0;
    }

    // Counts the directories made, removed and renamed, and the volume
    // made anew: a path that led to a directory may lead elsewhere once it
    // changes.
    u32 dir_changes() const { return dir_changes_; }

    u32 read(u32 node, u32 pos, u8* dst, u32 n, u32& got) const {
        got = 0;
        if (!valid(node)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        const Node& f = at(node);
        if (f.is_dir) {
            return ERROR_OBJECT_WRONG_TYPE;
        }
        if (n == 0 || pos >= f.size) {
            return 0;
        }
        u32 count = f.size - pos;
        if (count > n) {
            count = n;
        }
        if (f.source != kNone) {
            if (store_.read_source == nullptr) {
                return ERROR_NOT_A_DOS_DISK;
            }
            const u32 error = store_.read_source(store_.source_ctx, f.source, pos, dst, count);
            if (error != 0) {
                return error;
            }
            got = count;
            return 0;
        }
        store_.read(store_.ctx, f.data, pos, dst, count);
        got = count;
        return 0;
    }

    u32 write(u32 node, u32 pos, const u8* src, u32 n) {
        if (!valid(node)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        Node& f = at(node);
        if (f.is_dir) {
            return ERROR_OBJECT_WRONG_TYPE;
        }
        if (n == 0) {
            return 0;
        }
        if (n > kNone - pos) {
            return ERROR_DISK_FULL;
        }
        const u32 copied = copy_up(f, f.size);
        if (copied != 0) {
            return copied;
        }
        const u32 end = pos + n;
        const u32 needed = end > f.size ? end : f.size;
        const u32 error = reserve(f, needed);
        if (error != 0) {
            return error;
        }
        if (pos > f.size) {
            zero_fill(f, f.size, pos);
        }
        store_.write(store_.ctx, f.data, pos, src, n);
        f.size = end > f.size ? end : f.size;
        stamp(f);
        return 0;
    }

    u32 set_size(u32 node, u32 size) {
        if (!valid(node)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        Node& f = at(node);
        if (f.is_dir) {
            return ERROR_OBJECT_WRONG_TYPE;
        }
        if (size == 0) {
            free_data(f);
            f.size = 0;
        } else if (size < f.size) {
            const u32 error = copy_up(f, size);
            if (error != 0) {
                return error;
            }
            f.size = size;
        } else if (size == f.size) {
            // Nothing moves: a backed file stays backed.
        } else {
            const u32 copied = copy_up(f, f.size);
            if (copied != 0) {
                return copied;
            }
            const u32 error = reserve(f, size);
            if (error != 0) {
                return error;
            }
            zero_fill(f, f.size, size);
            f.size = size;
        }
        stamp(f);
        return 0;
    }

    u32 set_protection(u32 node, u32 protection) {
        if (!valid(node)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        at(node).protection = protection;
        return 0;
    }

    u32 set_owner(u32 node, u32 owner) {
        if (!valid(node)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        at(node).owner = owner;
        return 0;
    }

    u32 set_comment(u32 node, const char* comment) {
        if (!valid(node)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        if (comment == nullptr) {
            comment = "";
        }
        u32 length = 0;
        while (comment[length] != '\0') {
            if (length >= kMaxComment) {
                return ERROR_COMMENT_TOO_BIG;
            }
            ++length;
        }
        copy_text(at(node).comment, kMaxComment, comment);
        return 0;
    }

    u32 set_date(u32 node, u32 days, u32 minute, u32 tick) {
        if (!valid(node)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        Node& n = at(node);
        n.date.days = days;
        n.date.minute = minute;
        n.date.tick = tick;
        return 0;
    }

    // Sets any used node whose date is still all zero to the current clock.
    void stamp_zero_dates() {
        if (store_.now == nullptr) {
            return;
        }
        u32 days = 0;
        u32 minute = 0;
        u32 tick = 0;
        store_.now(store_.ctx, days, minute, tick);
        for (u32 i = 0; i < count_; ++i) {
            Node& n = at(i);
            if (n.used && n.date.days == 0 && n.date.minute == 0 && n.date.tick == 0) {
                n.date.days = days;
                n.date.minute = minute;
                n.date.tick = tick;
            }
        }
    }

    void retain(u32 node) {
        if (valid(node)) {
            ++at(node).open_count;
        }
    }

    void release(u32 node) {
        if (valid(node) && at(node).open_count > 0) {
            --at(node).open_count;
        }
    }

    bool valid(u32 node) const { return node < count_ && at(node).used; }

    const Node& node(u32 idx) const { return idx < count_ ? at(idx) : empty_node(); }

    u32 parent(u32 node) const { return valid(node) ? at(node).parent : kNone; }

    template <class F>
    void list(u32 dir, F&& visit) const {
        if (!valid(dir) || !at(dir).is_dir) {
            return;
        }
        for (u32 i = at(dir).first_child; i != kNone; i = at(i).next_sibling) {
            visit(i);
        }
    }

    u32 next_child(u32 dir, u32 after) const {
        if (!valid(dir) || !at(dir).is_dir) {
            return kNone;
        }
        const Node& d = at(dir);
        if (after == kNone) {
            return d.first_child;
        }
        if (valid(after) && at(after).parent == dir) {
            return at(after).next_sibling;
        }
        for (u32 i = d.first_child; i != kNone; i = at(i).next_sibling) {
            if (i > after) {
                return i;
            }
        }
        return kNone;
    }

    u32 used_nodes() const { return used_; }

    // Write-layer data only; a backed file counts nothing until it is
    // written.
    u64 bytes_used() const { return bytes_; }

    // The bytes of files that still read from their source.
    u64 backed_bytes() const { return backed_; }

    u32 table_pages() const { return pages_.size(); }

private:
    struct Page {
        Node* nodes;
        u64 id;
        bool from_store;
    };

    static constexpr u32 kChunk = 256;
    static constexpr u32 kPage = 4096;
    static constexpr u32 kMinCapacity = 256;
    static constexpr u32 kCopyChunk = 1024;

    static const Node& empty_node() {
        static const Node empty{};
        return empty;
    }

    Node& at(u32 index) {
        return pages_[index / kNodesPerPage].nodes[index % kNodesPerPage];
    }
    const Node& at(u32 index) const {
        return pages_[index / kNodesPerPage].nodes[index % kNodesPerPage];
    }

    // The case folding DOS applies to names: ASCII and Latin-1 letters, as
    // the pattern matcher does, so a name that a pattern found is one the
    // lookup finds too.
    static char lower_ascii(char c) {
        return static_cast<char>(detail::dos_to_lower(static_cast<u8>(c)));
    }

    static bool valid_name(const char* name) {
        if (name == nullptr || name[0] == '\0') {
            return false;
        }
        for (u32 i = 0; name[i] != '\0'; ++i) {
            if (i >= kMaxName || name[i] == ':' || name[i] == '/') {
                return false;
            }
        }
        return true;
    }

    static bool same_name(const char* a, const char* b) {
        for (u32 i = 0;; ++i) {
            if (lower_ascii(a[i]) != lower_ascii(b[i])) {
                return false;
            }
            if (a[i] == '\0') {
                return true;
            }
        }
    }

    static void copy_text(char* dst, u32 limit, const char* src) {
        u32 i = 0;
        while (i < limit && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
        dst[i] = '\0';
    }

    bool take_page(Page& page) {
        if (store_.take_table != nullptr) {
            void* at_page = nullptr;
            u64 id = 0;
            if (!store_.take_table(store_.ctx, at_page, id)) {
                return false;
            }
            page = Page{static_cast<Node*>(at_page), id, true};
        } else {
            void* block = TableMemory::take(kTableBytes);
            if (block == nullptr) {
                return false;
            }
            page = Page{static_cast<Node*>(block), 0, false};
        }
        for (u32 i = 0; i < kNodesPerPage; ++i) {
            ::new (page.nodes + i) Node{};
        }
        return true;
    }

    void give_page(const Page& page) {
        if (!page.from_store) {
            TableMemory::give(page.nodes);
        } else if (store_.give_table != nullptr) {
            store_.give_table(store_.ctx, page.id);
        }
    }

    void free_push(u32 index) {
        free_.push_back(index);
        u32 i = free_.size() - 1;
        while (i > 0) {
            const u32 parent = (i - 1) / 2;
            if (free_[parent] <= free_[i]) {
                break;
            }
            const u32 swap = free_[parent];
            free_[parent] = free_[i];
            free_[i] = swap;
            i = parent;
        }
    }

    u32 free_pop() {
        const u32 top = free_[0];
        const u32 last = free_.back();
        free_.pop_back();
        if (!free_.empty()) {
            free_[0] = last;
            u32 i = 0;
            while (true) {
                const u32 left = 2 * i + 1;
                if (left >= free_.size()) {
                    break;
                }
                u32 smallest = left;
                if (left + 1 < free_.size() && free_[left + 1] < free_[left]) {
                    smallest = left + 1;
                }
                if (free_[i] <= free_[smallest]) {
                    break;
                }
                const u32 swap = free_[i];
                free_[i] = free_[smallest];
                free_[smallest] = swap;
                i = smallest;
            }
        }
        return top;
    }

    void link_child(u32 dir, u32 child) {
        Node& d = at(dir);
        Node& c = at(child);
        u32 prev = kNone;
        u32 next = d.first_child;
        if (d.last_child != kNone && child < d.last_child) {
            while (next != kNone && next < child) {
                prev = next;
                next = at(next).next_sibling;
            }
        } else if (d.last_child != kNone) {
            prev = d.last_child;
            next = kNone;
        }
        c.prev_sibling = prev;
        c.next_sibling = next;
        if (prev == kNone) {
            d.first_child = child;
        } else {
            at(prev).next_sibling = child;
        }
        if (next == kNone) {
            d.last_child = child;
        } else {
            at(next).prev_sibling = child;
        }
    }

    void unlink_child(u32 dir, u32 child) {
        Node& d = at(dir);
        Node& c = at(child);
        if (c.prev_sibling == kNone) {
            d.first_child = c.next_sibling;
        } else {
            at(c.prev_sibling).next_sibling = c.next_sibling;
        }
        if (c.next_sibling == kNone) {
            d.last_child = c.prev_sibling;
        } else {
            at(c.next_sibling).prev_sibling = c.prev_sibling;
        }
        c.prev_sibling = kNone;
        c.next_sibling = kNone;
    }

    u32 check_parent(u32 dir, const char* name) const {
        if (!valid(dir)) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        if (!at(dir).is_dir) {
            return ERROR_OBJECT_WRONG_TYPE;
        }
        if (!valid_name(name)) {
            return ERROR_INVALID_COMPONENT_NAME;
        }
        return 0;
    }

    u32 find_child(u32 dir, const char* name, u32& out) const {
        for (u32 i = at(dir).first_child; i != kNone; i = at(i).next_sibling) {
            if (same_name(at(i).name, name)) {
                out = i;
                return 0;
            }
        }
        return ERROR_OBJECT_NOT_FOUND;
    }

    bool take_free_node(u32& index) {
        if (!free_.empty()) {
            index = free_pop();
            return true;
        }
        if (count_ == kMaxNodes) {
            return false;
        }
        if (count_ == pages_.size() * kNodesPerPage) {
            Page page{};
            if (!take_page(page)) {
                return false;
            }
            if (!free_.reserve(count_ + kNodesPerPage)) {
                give_page(page);
                return false;
            }
            if (!pages_.push_back(page)) {
                give_page(page);
                return false;
            }
        }
        index = count_++;
        return true;
    }

    u32 reserve(Node& f, u32 needed) {
        if (needed <= f.capacity) {
            return 0;
        }
        // A store that grows in place gets whole pages, not twice the room.
        const bool in_place = store_.grow != nullptr;
        u32 new_capacity = 0;
        if (in_place) {
            new_capacity = needed > kNone - (kPage - 1)
                               ? kNone
                               : (needed + kPage - 1) & ~(kPage - 1);
        } else {
            const u32 doubled = f.capacity <= kNone / 2u ? f.capacity * 2u : kNone;
            new_capacity = needed > doubled ? needed : doubled;
            if (new_capacity < kMinCapacity) {
                new_capacity = kMinCapacity;
            }
        }
        if (in_place && f.data != 0) {
            if (!store_.grow(store_.ctx, f.data, new_capacity)) {
                return ERROR_DISK_FULL;
            }
            bytes_ += new_capacity - f.capacity;
            f.capacity = new_capacity;
            return 0;
        }
        if (store_.alloc == nullptr) {
            return ERROR_DISK_FULL;
        }
        const u32 addr = store_.alloc(store_.ctx, new_capacity);
        if (addr == 0) {
            return ERROR_DISK_FULL;
        }
        // The alloc may run code that writes to this very file, or deletes
        // it.
        if (!f.used || needed <= f.capacity) {
            store_.free(store_.ctx, addr, new_capacity);
            return f.used ? 0 : ERROR_OBJECT_NOT_FOUND;
        }
        if (f.capacity > 0) {
            copy_data(addr, f);
        }
        if (f.data != 0 && f.capacity > 0) {
            store_.free(store_.ctx, f.data, f.capacity);
        }
        bytes_ -= f.capacity;
        bytes_ += new_capacity;
        f.data = addr;
        f.capacity = new_capacity;
        return 0;
    }

    void copy_data(u32 addr, const Node& f) const {
        u8 buf[kChunk]{};
        u32 offset = 0;
        while (offset < f.size) {
            u32 chunk = f.size - offset;
            if (chunk > kChunk) {
                chunk = kChunk;
            }
            store_.read(store_.ctx, f.data, offset, buf, chunk);
            store_.write(store_.ctx, addr, offset, buf, chunk);
            offset += chunk;
        }
    }

    void zero_fill(const Node& f, u32 from, u32 to) const {
        const u8 zeros[kChunk]{};
        while (from < to) {
            u32 chunk = to - from;
            if (chunk > kChunk) {
                chunk = kChunk;
            }
            store_.write(store_.ctx, f.data, from, zeros, chunk);
            from += chunk;
        }
    }

    // Gives the data back and drops the source of a backed file.
    void free_data(Node& f) {
        release_capacity(f);
        if (f.used && !f.is_dir && f.source != kNone) {
            backed_ -= f.size;
        }
        f.source = kNone;
    }

    void release_capacity(Node& f) {
        if (f.used && !f.is_dir) {
            if (f.data != 0 && f.capacity > 0) {
                store_.free(store_.ctx, f.data, f.capacity);
            }
            bytes_ -= f.capacity;
        }
        f.data = 0;
        f.capacity = 0;
    }

    // Moves the first bytes of a backed file from its source into the write
    // layer and makes it a plain file of that size, or does nothing for a
    // plain file. On failure the file stays backed and unchanged.
    u32 copy_up(Node& f, u32 bytes) {
        if (f.source == kNone) {
            return 0;
        }
        if (store_.read_source == nullptr) {
            return ERROR_NOT_A_DOS_DISK;
        }
        const u32 source = f.source;
        const u32 error = reserve(f, bytes);
        if (error != 0) {
            return error;
        }
        // reserve() may run code that wrote to, replaced or deleted the file.
        if (!f.used) {
            return ERROR_OBJECT_NOT_FOUND;
        }
        if (f.source == kNone) {
            return 0;
        }
        if (f.source != source || f.is_dir) {
            return ERROR_OBJECT_IN_USE;
        }
        if (bytes > f.size) {
            bytes = f.size;
        }
        if (bytes > f.capacity) {
            bytes = f.capacity;
        }
        u8 buf[kCopyChunk];
        u32 offset = 0;
        while (offset < bytes) {
            u32 chunk = bytes - offset;
            if (chunk > kCopyChunk) {
                chunk = kCopyChunk;
            }
            const u32 failure =
                store_.read_source(store_.source_ctx, f.source, offset, buf, chunk);
            if (failure != 0) {
                release_capacity(f);
                return failure;
            }
            store_.write(store_.ctx, f.data, offset, buf, chunk);
            offset += chunk;
        }
        // Only what this call made plain leaves the backed count.
        if (f.used && f.source == source) {
            backed_ -= f.size;
            f.source = kNone;
        }
        return 0;
    }

    void stamp(Node& n) const {
        if (store_.now != nullptr) {
            store_.now(store_.ctx, n.date.days, n.date.minute, n.date.tick);
        }
    }

    Store store_{};
    NothrowArray<Page> pages_;
    NothrowArray<u32> free_;
    u32 dir_changes_ = 0;
    u32 count_ = 0;
    u32 used_ = 0;
    u64 bytes_ = 0;
    u64 backed_ = 0;
};

}  // namespace hombre