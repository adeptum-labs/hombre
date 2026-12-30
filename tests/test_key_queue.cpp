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

#include "check.hpp"
#include "failing_memory.hpp"
#include "key_queue.hpp"

#include <string_view>

using namespace hombre;

namespace {

void keys_come_out_in_order() {
    KeyQueue q;
    CHECK(q.empty());
    CHECK_EQ(q.size(), 0u);
    u8 out = 0xAA;
    CHECK(!q.pop(out));
    CHECK_EQ(out, 0xAAu);
    CHECK(q.push('a'));
    CHECK(q.push('b'));
    CHECK(q.push('c'));
    CHECK(!q.empty());
    CHECK_EQ(q.size(), 3u);
    CHECK(q.pop(out));
    CHECK_EQ(out, 'a');
    CHECK(q.pop(out));
    CHECK_EQ(out, 'b');
    CHECK(q.pop(out));
    CHECK_EQ(out, 'c');
    CHECK(!q.pop(out));
    CHECK(q.empty());
    CHECK_EQ(q.size(), 0u);
}

void wraps_around_the_ring() {
    KeyQueue q;
    u8 out = 0;
    for (u32 i = 0; i < 3; ++i) {
        CHECK(q.push(static_cast<u8>(i)));
    }
    for (u32 i = 0; i < 100; ++i) {
        CHECK(q.pop(out));
        CHECK_EQ(out, static_cast<u8>(i));
        CHECK(q.push(static_cast<u8>(i + 3)));
    }
}

void wraps_around_while_growing() {
    KeyQueue q;
    u8 out = 0;
    for (u32 i = 0; i < 64; ++i) {
        CHECK(q.push(static_cast<u8>(i)));
    }
    for (u32 i = 0; i < 40; ++i) {
        CHECK(q.pop(out));
        CHECK_EQ(out, static_cast<u8>(i));
    }
    for (u32 i = 64; i < 104; ++i) {
        CHECK(q.push(static_cast<u8>(i)));
    }
    CHECK(q.push(104));
    CHECK_EQ(q.size(), 65u);
    for (u32 i = 40; i <= 104; ++i) {
        CHECK(q.pop(out));
        CHECK_EQ(out, static_cast<u8>(i));
    }
    CHECK(q.empty());
}

void stops_at_the_cap() {
    CHECK_EQ(KeyQueue::kMaxSize, 64u * 1024u);
    KeyQueue q;
    u8 out = 0;
    for (u32 i = 0; i < KeyQueue::kMaxSize; ++i) {
        CHECK(q.push(static_cast<u8>(i)));
    }
    CHECK(!q.push(0xAA));
    CHECK_EQ(q.size(), KeyQueue::kMaxSize);
    CHECK(q.pop(out));
    CHECK_EQ(out, 0u);
    CHECK(q.push(0xEE));
    CHECK(!q.push(0xEF));
    CHECK_EQ(q.size(), KeyQueue::kMaxSize);
    for (u32 i = 1; i < KeyQueue::kMaxSize; ++i) {
        CHECK(q.pop(out));
        CHECK_EQ(out, static_cast<u8>(i));
    }
    CHECK(q.pop(out));
    CHECK_EQ(out, 0xEEu);
    CHECK(q.empty());
}

void clear_keeps_the_room() {
    KeyQueue q;
    u8 out = 0;
    for (u32 i = 0; i < 64; ++i) {
        CHECK(q.push(static_cast<u8>(i)));
    }
    q.clear();
    CHECK(q.empty());
    CHECK_EQ(q.size(), 0u);
    CHECK(!q.pop(out));
    {
        const FailingMemory none(0);
        for (u32 i = 0; i < 64; ++i) {
            CHECK(q.push(static_cast<u8>(i)));
        }
        CHECK_EQ(q.size(), 64u);
    }
    for (u32 i = 0; i < 64; ++i) {
        CHECK(q.pop(out));
        CHECK_EQ(out, static_cast<u8>(i));
    }
    CHECK(q.empty());
    CHECK(q.push(7));
    CHECK(q.pop(out));
    CHECK_EQ(out, 7u);
}

void growth_failure_keeps_the_keys() {
    {
        const FailingMemory none(0);
        KeyQueue q;
        CHECK(!q.push('x'));
        CHECK(q.empty());
        CHECK(FailingMemory::refused() > 0u);
    }
    KeyQueue q;
    u8 out = 0;
    for (u32 i = 0; i < 8; ++i) {
        CHECK(q.push(static_cast<u8>('a' + i)));
    }
    for (u32 i = 0; i < 3; ++i) {
        CHECK(q.pop(out));
        CHECK_EQ(out, static_cast<u8>('a' + i));
    }
    for (u32 i = 0; i < 3; ++i) {
        CHECK(q.push(static_cast<u8>('i' + i)));
    }
    {
        const FailingMemory none(0);
        CHECK(!q.push('l'));
        CHECK(FailingMemory::refused() > 0u);
        CHECK_EQ(q.size(), 8u);
    }
    CHECK(q.push('l'));
    CHECK_EQ(q.size(), 9u);
    const std::string_view expected = "defghijkl";
    for (char ch : expected) {
        CHECK(q.pop(out));
        CHECK_EQ(out, static_cast<u8>(ch));
    }
    CHECK(q.empty());
}

}

int main() {
    keys_come_out_in_order();
    wraps_around_the_ring();
    wraps_around_while_growing();
    stops_at_the_cap();
    clear_keeps_the_room();
    growth_failure_keeps_the_keys();
    return check::finish("test_key_queue");
}
