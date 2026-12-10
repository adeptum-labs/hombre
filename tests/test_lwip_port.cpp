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
#include "net/port.hpp"

#include <lwip/init.h>
#include <lwip/mem.h>
#include <lwip/sys.h>
#include <lwip/timeouts.h>

#include <csetjmp>
#include <string>
#include <vector>

using hombre::u32;
using hombre::u64;
using hombre::u8;
using hombre::net::PortHooks;

namespace {

u64 fake_now = 0;
bool fake_locked = false;
unsigned locked_checks = 0;
const char* failed_message = nullptr;
std::jmp_buf back;

u64 now_us() {
    return fake_now;
}

u32 random() {
    return 0x12345678u;
}

bool core_locked() {
    ++locked_checks;
    return fake_locked;
}

void fail(const char* message, const char*, int) {
    failed_message = message;
    std::longjmp(back, 1);
}

void no_op(void*) {}

PortHooks port_hooks() {
    return PortHooks{now_us, random, fail, core_locked, nullptr};
}

void sys_now_is_milliseconds() {
    fake_now = 1234567;
    CHECK_EQ(sys_now(), 1234u);
    fake_now = (1ull << 32) * 1000 + 5000;
    CHECK_EQ(sys_now(), 5u);
}

void rand_comes_from_the_hook() {
    CHECK_EQ(LWIP_RAND(), 0x12345678u);
}

void init_runs_in_the_given_heap() {
    static std::vector<u8> heap(hombre::net::kLwipHeapBytes);
    hombre_lwip_heap = heap.data();
    fake_locked = true;
    lwip_init();
    void* p = mem_malloc(100);
    const auto* address = static_cast<const u8*>(p);
    CHECK(address >= heap.data() && address < heap.data() + heap.size());
    mem_free(p);
    CHECK(locked_checks > 0);
}

void unlocked_call_reaches_the_fail_hook() {
    fake_locked = false;
    if (setjmp(back) == 0) {
        sys_timeout(10, &no_op, nullptr);
        CHECK(false);
    }
    CHECK(std::string(failed_message) == "lwIP called without the network lock");
}

}

int main() {
    hombre::net::set_port_hooks(port_hooks());
    sys_now_is_milliseconds();
    rand_comes_from_the_hook();
    init_runs_in_the_given_heap();
    unlocked_call_reaches_the_fail_hook();
    return check::finish("test_lwip_port");
}
