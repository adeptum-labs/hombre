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

#include "listbrowser.hpp"

#include <algorithm>
#include <utility>

// Sorting by a column. Nodes with the same parent change places among
// themselves and take those below them along. A program's hook may do
// anything between two comparisons, so the list is linked anew only when it
// is still the one that was read.

namespace hombre::reaction {

using namespace ndk;
using native::Bus;

namespace {

constexpr u32 kNoKey = 0xFFFFFFFF;
constexpr u32 kPrefix = 8;

// Letters without their case, Latin-1's included.
u8 folded(u8 c) {
    const bool capital = (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7);
    return capital ? static_cast<u8>(c + 0x20) : c;
}

i32 order_of(auto a, auto b) { return a < b ? -1 : a > b ? 1 : 0; }

}

bool ListBrowser::read_keys(const Record& r, Sorting& s) const {
    bool good = true;
    u32 before = kNoKey;
    NothrowArray<i32> generations;
    store_.each(r.list, [&](const lb::Node& n) {
        const u32 at = s.keys.size();
        Key key;
        key.node = n.at;
        key.parent = at;
        if (r.hierarchical) {
            // The nearest one before it that is of an older generation.
            u32 up = before;
            while (up != kNoKey && generations[up] >= n.generation) {
                up = s.keys[up].parent == up ? kNoKey : s.keys[up].parent;
            }
            key.parent = up == kNoKey ? at : up;
            before = at;
            good = generations.push_back(n.generation);
        }
        const lb::NodeCell cell = store_.cell(n, s.column);
        key.text = cell.text;
        key.number = cell.integer != 0 ? store_.number(cell) : 0;
        Bus b(*machine_);
        bool ended = cell.text == 0;
        for (u32 i = 0; i < kPrefix; ++i) {
            const u8 c = ended ? u8{0} : folded(b.r8(cell.text + i));
            ended = ended || c == 0 || !b.ok();
            key.begins = key.begins << 8 | (ended ? 0 : c);
        }
        good = good && s.keys.push_back(key);
        return good;
    });
    return good;
}

i32 ListBrowser::ask_hook(Sorting& s, const Key& a, const Key& b) {
    Bus bus(*machine_);
    const lb::Node nodes[] = {store_.node(a.node), store_.node(b.node)};
    u32 at = s.message;
    for (const lb::Node& n : nodes) {
        const lb::NodeCell cell = store_.cell(n, s.column);
        const bool number = cell.integer != 0;
        bus.w32(at + lbsm_TypeA, number ? LBNCA_Integer : LBNCA_Text);
        bus.w32(at + lbsm_DataA, number ? static_cast<u32>(store_.number(cell)) : cell.text);
        bus.w32(at + lbsm_UserDataA, n.user);
        at += lbsm_TypeB;
    }
    bus.w16(s.message + lbsm_Column, s.column);
    bus.w32(s.message + lbsm_Direction, s.direction);
    if (!nodes[0] || !nodes[1] || !bus.ok()) {
        s.alive = false;
        return 0;
    }
    const i32 result = static_cast<i32>(call_hook(boopsi(), s.hook, s.object, s.message));
    const Record* r = records_.find(s.object);
    s.alive = r != nullptr && r->list == s.list;
    return order_of(result, 0);
}

i32 ListBrowser::compare(Sorting& s, const Key& a, const Key& b) {
    i32 result = 0;
    if (s.hook != 0) {
        result = ask_hook(s, a, b);
    } else if (a.text == 0 || b.text == 0) {
        result = a.text != b.text ? order_of(a.text, b.text) : order_of(a.number, b.number);
    } else {
        result = order_of(a.begins, b.begins);
        Bus bus(*machine_);
        for (u32 i = kPrefix; result == 0 && (a.begins & 0xFF) != 0 && i < kMostText; ++i) {
            const u8 one = folded(bus.r8(a.text + i));
            result = order_of(one, folded(bus.r8(b.text + i)));
            if (one == 0 || !bus.ok()) {
                break;
            }
        }
    }
    return s.direction == LBMSORT_REVERSE ? -result : result;
}

// Orders the nodes by their parents, and by the keys below the same one.
bool ListBrowser::merge(Sorting& s, NothrowArray<u32>& order) {
    const u32 count = s.keys.size();
    NothrowArray<u32> other;
    if (!order.reserve(count) || !other.resize(count, 0)) {
        return false;
    }
    for (u32 i = 0; i < count; ++i) {
        (void)order.push_back(i);
    }
    const auto parent = [&](u32 i) {
        const u32 up = s.keys[i].parent;
        return up == i ? 0 : up + 1;
    };
    const auto after = [&](u32 a, u32 b) {
        const u32 up_a = parent(a);
        const u32 up_b = parent(b);
        return up_a != up_b ? up_a > up_b : compare(s, s.keys[a], s.keys[b]) > 0;
    };
    for (u64 run = 1; run < count; run *= 2) {
        for (u64 from = 0; from < count; from += 2 * run) {
            const u32 middle = static_cast<u32>(std::min<u64>(from + run, count));
            const u32 end = static_cast<u32>(std::min<u64>(from + 2 * run, count));
            u32 left = static_cast<u32>(from);
            u32 right = middle;
            for (u32 to = left; to < end; ++to) {
                const bool takes_right =
                    left == middle || (right < end && after(order[left], order[right]));
                if (!s.alive) {
                    return false;
                }
                other[to] = takes_right ? order[right++] : order[left++];
            }
        }
        std::swap(order, other);
    }
    return true;
}

bool ListBrowser::relink(const Sorting& s, const NothrowArray<u32>& order) {
    const u32 count = s.keys.size();
    // Those below a node now stand together: where they begin, and the next
    // one beside each.
    NothrowArray<u32> first;
    NothrowArray<u32> beside;
    if (!first.resize(count + 1, kNoKey) || !beside.resize(count, kNoKey)) {
        return false;
    }
    for (u32 i = count; i > 0; --i) {
        const u32 at = order[i - 1];
        const u32 up = s.keys[at].parent == at ? 0 : s.keys[at].parent + 1;
        beside[at] = first[up];
        first[up] = at;
    }
    u32 seen = 0;
    bool same = true;
    store_.each(s.list, [&](const lb::Node& n) {
        same = seen < count && s.keys[seen].node == n.at;
        ++seen;
        return same;
    });
    if (!same || seen != count) {
        return false;
    }
    Bus b(*machine_);
    u32 before = s.list;
    for (u32 at = count != 0 ? first[0] : kNoKey; at != kNoKey;) {
        const u32 node = s.keys[at].node;
        b.w32(before, node);
        b.w32(node + LN_PRED, before);
        before = node;
        u32 next = first[at + 1];
        for (u32 up = at; next == kNoKey && up != kNoKey;) {
            next = beside[up];
            up = s.keys[up].parent == up ? kNoKey : s.keys[up].parent;
        }
        at = next;
    }
    b.w32(before, s.list + LH_TAIL);
    b.w32(s.list + LH_TAILPRED, before);
    return b.ok();
}

bool ListBrowser::sort(u32 object, u32 column, u32 direction, u32 hook) {
    Record* r = records_.find(object);
    if (r == nullptr || r->list == 0 || column > 0xFFFF) {
        return false;
    }
    fresh(*r);
    Sorting s;
    s.object = object;
    s.list = r->list;
    s.column = column;
    s.direction = direction;
    s.hook = hook;
    NothrowArray<u32> order;
    if (!read_keys(*r, s)) {
        return false;
    }
    if (hook != 0) {
        s.message = exec_->alloc_mem(LBSortMsg_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
        if (s.message == 0) {
            return false;
        }
    }
    const bool merged = merge(s, order);
    if (s.message != 0) {
        exec_->free_mem(s.message, LBSortMsg_SIZEOF);
    }
    r = records_.find(object);
    if (!merged || r == nullptr || r->list != s.list || !relink(s, order)) {
        return false;
    }
    r->sort_column = static_cast<i32>(column);
    if (column < r->more.size()) {
        r->more[column].direction = direction;
        store_.note_direction(r->column_info, column, direction);
    }
    show_columns(*r);
    if (r->selected_node != 0) {
        u32 index = 0;
        const u32 node = r->selected_node;
        r->selected = -1;
        store_.each(r->list, [&](const lb::Node& n) {
            r->selected = n.at == node ? static_cast<i32>(index) : r->selected;
            ++index;
            return r->selected < 0;
        });
    }
    r->stale = true;
    return true;
}

}
