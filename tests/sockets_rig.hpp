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

#include "check.hpp"
#include "net/net_stack.hpp"
#include "net/port.hpp"
#include "net/sockets.hpp"

// lwIP over its loopback interface, with the socket core over a fixed pool,
// for the tests of the socket layer.
namespace sockets_rig {

using hombre::u32;
using hombre::u64;
using hombre::u8;

inline constexpr u64 kTickUs = 1000;

u64 fake_us = 0;
u32 failures = 0;
bool g_stopped = false;

alignas(8) u8 stack_heap[hombre::net::kLwipHeapBytes];
alignas(8) u8 socket_pool[hombre::net::sock::kPoolBytes];

u64 now_us() {
    return fake_us;
}

u32 random_value() {
    static u32 state = 0x2545F491u;
    state = state * 1664525u + 1013904223u;
    return state;
}

void fail(const char*, const char*, int) {
    ++failures;
}

bool core_locked() {
    return true;
}

bool lock_enter(void*) {
    return !g_stopped;
}

void lock_leave(void*) {}

u32 lwip_failures() {
    return failures;
}

struct SocketsRig {
    SocketsRig() {
        hombre::net::set_port_hooks(
            hombre::net::PortHooks{now_us, random_value, fail, core_locked, nullptr});
        CHECK(hombre::net::stack_init(stack_heap, sizeof stack_heap));
        const hombre::net::sock::StackLock lock{lock_enter, lock_leave, nullptr};
        CHECK(hombre::net::sock::init(socket_pool, sizeof socket_pool, lock));
    }

    void pump(u32 ms) {
        for (u32 i = 0; i < ms; ++i) {
            fake_us += kTickUs;
            hombre::net::stack_poll();
        }
    }

    void stop() { g_stopped = true; }
    void resume() { g_stopped = false; }
};

}
