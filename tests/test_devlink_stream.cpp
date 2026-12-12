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
#include "devlink/stream_ring.hpp"

#include <string>

using namespace hombre;
using devlink::StreamRing;

namespace {

std::string take_all(StreamRing& ring) {
    u8 out[64];
    std::string text;
    usize n = 0;
    while ((n = ring.take(out, 5)) != 0) {
        text.append(reinterpret_cast<const char*>(out), n);
    }
    return text;
}

usize put(StreamRing& ring, const char* text) {
    return ring.put(reinterpret_cast<const u8*>(text), std::char_traits<char>::length(text));
}

void bytes_come_out_in_order_across_the_end() {
    u8 storage[8];
    StreamRing ring;
    ring.init(storage, sizeof storage);
    CHECK(ring.empty());
    CHECK_EQ(put(ring, "abcdef"), 6u);
    u8 out[4];
    CHECK_EQ(ring.take(out, 4), 4u);
    CHECK(std::string(reinterpret_cast<const char*>(out), 4) == "abcd");
    CHECK_EQ(put(ring, "ghijk"), 5u);
    CHECK_EQ(ring.readable(), 7u);
    CHECK(take_all(ring) == "efghijk");
    CHECK(ring.empty());
}

void what_does_not_fit_is_lost_and_reported_in_place() {
    u8 storage[8];
    StreamRing ring;
    ring.init(storage, sizeof storage);
    CHECK_EQ(put(ring, "0123456789"), 8u);
    CHECK(!ring.empty());
    u32 lost = 0;
    CHECK(!ring.take_loss(lost));
    CHECK_EQ(lost, 0u);
    u8 out[3];
    CHECK_EQ(ring.take(out, 3), 3u);
    // Kept after the loss: given only once the loss is reported.
    CHECK_EQ(put(ring, "xy"), 2u);
    CHECK_EQ(ring.readable(), 5u);
    // A second loss before the first is reported adds to it.
    CHECK_EQ(put(ring, "zzz"), 1u);
    CHECK(take_all(ring) == "34567");
    CHECK_EQ(ring.readable(), 0u);
    CHECK(ring.take_loss(lost));
    CHECK_EQ(lost, 4u);
    CHECK(!ring.take_loss(lost));
    CHECK(take_all(ring) == "xyz");
    CHECK(ring.empty());
}

void a_loss_comes_after_the_bytes_held_before_it() {
    u8 storage[4];
    StreamRing ring;
    ring.init(storage, sizeof storage);
    CHECK_EQ(put(ring, "abcd"), 4u);
    CHECK(take_all(ring) == "abcd");
    CHECK_EQ(put(ring, "abcd"), 4u);
    CHECK_EQ(put(ring, "e"), 0u);
    u32 lost = 0;
    CHECK(!ring.take_loss(lost));
    CHECK(take_all(ring) == "abcd");
    CHECK(ring.take_loss(lost));
    CHECK_EQ(lost, 1u);
    CHECK(ring.empty());
}

void the_lost_count_stops_at_its_limit() {
    u8 storage[2];
    StreamRing ring;
    ring.init(storage, sizeof storage);
    static u8 big[1 << 20];
    for (int i = 0; i < 5000; ++i) {
        ring.put(big, sizeof big);
    }
    CHECK(take_all(ring).size() == 2);
    u32 lost = 0;
    CHECK(ring.take_loss(lost));
    CHECK_EQ(lost, 0xFFFFFFFFu);
}

void a_ring_without_storage_loses_everything() {
    StreamRing ring;
    ring.init(nullptr, 64);
    CHECK_EQ(put(ring, "abc"), 0u);
    CHECK_EQ(ring.readable(), 0u);
    u32 lost = 0;
    CHECK(ring.take_loss(lost));
    CHECK_EQ(lost, 3u);
}

void clear_forgets_bytes_and_loss() {
    u8 storage[4];
    StreamRing ring;
    ring.init(storage, sizeof storage);
    put(ring, "abcdefg");
    ring.clear();
    CHECK(ring.empty());
    u32 lost = 0;
    CHECK(!ring.take_loss(lost));
    CHECK_EQ(put(ring, "hi"), 2u);
    CHECK(take_all(ring) == "hi");
}

void a_stream_is_due_when_a_chunk_waits_or_time_passed() {
    CHECK(!devlink::stream_due(0, 1000));
    CHECK(!devlink::stream_due(1, 0));
    CHECK(!devlink::stream_due(devlink::kStreamChunk - 1, devlink::kStreamWaitMs - 1));
    CHECK(devlink::stream_due(1, devlink::kStreamWaitMs));
    CHECK(devlink::stream_due(devlink::kStreamChunk, 0));
}

}

int main() {
    bytes_come_out_in_order_across_the_end();
    what_does_not_fit_is_lost_and_reported_in_place();
    a_loss_comes_after_the_bytes_held_before_it();
    the_lost_count_stops_at_its_limit();
    a_ring_without_storage_loses_everything();
    clear_forgets_bytes_and_loss();
    a_stream_is_due_when_a_chunk_waits_or_time_passed();
    return check::finish("test_devlink_stream");
}
