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
#include "net/socket_buffers.hpp"

#include <cstring>

using hombre::net::ByteRing;
using hombre::net::DatagramInfo;
using hombre::net::DatagramQueue;
using hombre::u16;
using hombre::u32;
using hombre::u8;

namespace {

void test_byte_ring() {
    u8 storage[16] = {};
    ByteRing ring;
    ring.attach(storage, 16);
    CHECK_EQ(ring.capacity(), 16u);
    CHECK_EQ(ring.size(), 0u);
    CHECK_EQ(ring.room(), 16u);

    u8 first[10];
    for (u32 i = 0; i < 10; ++i) {
        first[i] = static_cast<u8>(i);
    }
    CHECK_EQ(ring.write(first, 10), 10u);

    u8 out[16] = {};
    CHECK_EQ(ring.read(out, 4), 4u);
    for (u32 i = 0; i < 4; ++i) {
        CHECK_EQ(out[i], static_cast<u8>(i));
    }
    CHECK_EQ(ring.size(), 6u);
    CHECK_EQ(ring.room(), 10u);

    u8 second[10];
    for (u32 i = 0; i < 10; ++i) {
        second[i] = static_cast<u8>(10 + i);
    }
    CHECK_EQ(ring.write(second, 10), 10u);
    CHECK_EQ(ring.size(), 16u);

    std::memset(out, 0, sizeof out);
    CHECK_EQ(ring.peek(out, 16), 16u);
    CHECK_EQ(ring.size(), 16u);
    for (u32 i = 0; i < 16; ++i) {
        CHECK_EQ(out[i], static_cast<u8>(4 + i));
    }

    std::memset(out, 0, sizeof out);
    CHECK_EQ(ring.read(out, 16), 16u);
    for (u32 i = 0; i < 16; ++i) {
        CHECK_EQ(out[i], static_cast<u8>(4 + i));
    }
    CHECK_EQ(ring.size(), 0u);

    CHECK_EQ(ring.write(second, 0), 0u);
    CHECK_EQ(ring.read(out, 0), 0u);
    CHECK_EQ(ring.peek(out, 0), 0u);

    ring.clear();
    CHECK_EQ(ring.size(), 0u);
    CHECK_EQ(ring.room(), 16u);

    CHECK_EQ(ring.write(first, 3), 3u);
    CHECK_EQ(ring.drop(100), 3u);
    CHECK_EQ(ring.size(), 0u);

    CHECK_EQ(ring.write(out, 16), 16u);
    CHECK_EQ(ring.write(second, 1), 0u);
}

u8* push(DatagramQueue& queue, u32 length, u32 from_ip, u16 from_port, u8 value) {
    const DatagramInfo info{length, from_ip, from_port};
    u8* data = queue.reserve(info);
    CHECK(data != nullptr);
    std::memset(data, value, length);
    queue.commit();
    return data;
}

void test_datagrams() {
    u8 storage[256] = {};
    DatagramQueue queue;
    queue.attach(storage, 256);
    CHECK_EQ(queue.count(), 0u);
    CHECK(queue.empty());
    CHECK_EQ(queue.queued_bytes(), 0u);
    CHECK_EQ(queue.dropped(), 0u);

    const u32 ip = 0x01020304u;
    push(queue, 50, ip, 1111, 0xA5);
    push(queue, 60, ip + 1, 2222, 0xB6);
    push(queue, 70, ip + 2, 3333, 0xC7);
    CHECK_EQ(queue.count(), 3u);
    CHECK_EQ(queue.queued_bytes(), 180u);

    DatagramInfo info{};
    const u8* data = nullptr;
    CHECK(queue.front(info, data));
    CHECK_EQ(info.length, 50u);
    CHECK_EQ(info.from_ip, ip);
    CHECK_EQ(info.from_port, static_cast<u16>(1111));
    for (u32 i = 0; i < 50; ++i) {
        CHECK_EQ(data[i], static_cast<u8>(0xA5));
    }

    queue.pop();
    CHECK_EQ(queue.count(), 2u);
    CHECK_EQ(queue.queued_bytes(), 130u);
    CHECK(queue.front(info, data));
    CHECK_EQ(info.length, 60u);
    CHECK_EQ(info.from_ip, ip + 1);
    CHECK_EQ(info.from_port, static_cast<u16>(2222));

    const DatagramInfo big{100, 0, 0};
    CHECK(queue.reserve(big) == nullptr);
    queue.count_drop();
    CHECK_EQ(queue.dropped(), 1u);
    CHECK_EQ(queue.count(), 2u);

    queue.pop();
    queue.pop();
    CHECK(queue.empty());
    CHECK_EQ(queue.queued_bytes(), 0u);

    u8* at_zero = push(queue, 200, ip, 4, 0x5A);
    CHECK(at_zero == storage + 12);
    queue.pop();

    const DatagramInfo empty_info{0, 0x0A0B0C0Du, 7};
    CHECK(queue.reserve(empty_info) != nullptr);
    queue.commit();
    CHECK_EQ(queue.count(), 1u);
    CHECK_EQ(queue.queued_bytes(), 0u);
    CHECK(queue.front(info, data));
    CHECK_EQ(info.length, 0u);
    CHECK_EQ(info.from_ip, 0x0A0B0C0Du);
    CHECK_EQ(info.from_port, static_cast<u16>(7));
    queue.pop();

    const DatagramInfo largest{256 - 12, 0, 0};
    CHECK(queue.reserve(largest) != nullptr);
    queue.commit();
    CHECK_EQ(queue.count(), 1u);
    queue.pop();

    const DatagramInfo oversized{256 - 12 + 1, 0, 0};
    CHECK(queue.reserve(oversized) == nullptr);

    const DatagramInfo pending{10, 11, 12};
    CHECK(queue.reserve(pending) != nullptr);
    CHECK(queue.empty());
    CHECK_EQ(queue.count(), 0u);
    DatagramInfo hidden{};
    const u8* hidden_data = nullptr;
    CHECK(!queue.front(hidden, hidden_data));
    queue.commit();
    CHECK(queue.front(hidden, hidden_data));
    CHECK_EQ(hidden.length, 10u);
    queue.pop();
}

void test_datagrams_wrap_with_padding() {
    u8 storage[256] = {};
    DatagramQueue queue;
    queue.attach(storage, 256);

    push(queue, 50, 0, 0, 3);
    push(queue, 50, 0, 0, 4);
    push(queue, 50, 0, 0, 5);
    push(queue, 40, 0, 0, 6);
    queue.pop();
    queue.pop();

    push(queue, 50, 0, 0, 7);
    CHECK_EQ(queue.count(), 3u);
    const DatagramInfo too_wide{60, 0, 0};
    CHECK(queue.reserve(too_wide) == nullptr);

    DatagramInfo info{};
    const u8* data = nullptr;
    CHECK(queue.front(info, data));
    CHECK_EQ(info.length, 50u);
    CHECK_EQ(data[0], static_cast<u8>(5));
    queue.pop();

    CHECK(queue.front(info, data));
    CHECK_EQ(info.length, 40u);
    CHECK_EQ(data[0], static_cast<u8>(6));
    queue.pop();

    CHECK(queue.front(info, data));
    CHECK_EQ(info.length, 50u);
    CHECK_EQ(data[0], static_cast<u8>(7));
    queue.pop();
    CHECK(queue.empty());
}

void test_datagrams_wrap_without_gap_header() {
    u8 storage[256] = {};
    DatagramQueue queue;
    queue.attach(storage, 256);

    push(queue, 50, 0, 0, 3);
    push(queue, 50, 0, 0, 4);
    push(queue, 50, 0, 0, 5);
    push(queue, 52, 0, 0, 6);
    queue.pop();
    queue.pop();

    push(queue, 50, 0, 0, 7);
    CHECK_EQ(queue.count(), 3u);

    DatagramInfo info{};
    const u8* data = nullptr;
    CHECK(queue.front(info, data));
    CHECK_EQ(info.length, 50u);
    CHECK_EQ(data[0], static_cast<u8>(5));
    queue.pop();

    CHECK(queue.front(info, data));
    CHECK_EQ(info.length, 52u);
    CHECK_EQ(data[0], static_cast<u8>(6));
    queue.pop();

    CHECK(queue.front(info, data));
    CHECK_EQ(info.length, 50u);
    CHECK_EQ(data[0], static_cast<u8>(7));
    queue.pop();
    CHECK(queue.empty());
}

}

int main() {
    test_byte_ring();
    test_datagrams();
    test_datagrams_wrap_with_padding();
    test_datagrams_wrap_without_gap_header();
    return check::finish("test_socket_buffers");
}
