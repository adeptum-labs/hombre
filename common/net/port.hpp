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

#include "../types.hpp"

namespace hombre::net {

// The heap lwIP runs in: its 2 MiB and room for its alignment and end marker.
inline constexpr u64 kLwipHeapBytes = 2056u * 1024;

struct PortHooks {
    u64 (*now_us)() = nullptr;      // monotonic; sys_now() is now_us() / 1000, cut to 32 bits
    u32 (*random)() = nullptr;      // DHCP and DNS ids, ports: the kernel's generator
    void (*fail)(const char* message, const char* file, int line) = nullptr;  // does not return
    bool (*core_locked)() = nullptr;  // true when the caller holds the network lock
    void (*log)(const char* line) = nullptr;  // one line, no newline; interrupt-safe
};

void set_port_hooks(const PortHooks& hooks);
const PortHooks& port_hooks();

}
