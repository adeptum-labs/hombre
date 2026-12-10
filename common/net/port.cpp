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

#include "port.hpp"

#include <lwip/sys.h>

namespace {

hombre::net::PortHooks hooks;

}

namespace hombre::net {

void set_port_hooks(const PortHooks& value) {
    hooks = value;
}

const PortHooks& port_hooks() {
    return hooks;
}

}

extern "C" {

uint8_t* hombre_lwip_heap = nullptr;

uint32_t hombre_lwip_rand(void) {
    const auto random = hombre::net::port_hooks().random;
    return random != nullptr ? random() : 0;
}

void hombre_lwip_fail(const char* message, const char* file, int line) {
    const auto fail = hombre::net::port_hooks().fail;
    if (fail != nullptr) {
        fail(message, file, line);
    }
    __builtin_trap();
}

void hombre_lwip_check_core_locked(void) {
    const auto core_locked = hombre::net::port_hooks().core_locked;
    if (core_locked == nullptr || !core_locked()) {
        hombre_lwip_fail("lwIP called without the network lock", __FILE__, __LINE__);
    }
}

u32_t sys_now(void) {
    return static_cast<u32_t>(hombre::net::port_hooks().now_us() / 1000);
}

}
