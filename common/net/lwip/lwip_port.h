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

// What lwIP's configuration refers to and the stack provides through
// common/net/port.cpp, declared in C for lwIP's C sources.

#ifndef HOMBRE_NET_LWIP_PORT_H
#define HOMBRE_NET_LWIP_PORT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern uint8_t* hombre_lwip_heap;
uint32_t hombre_lwip_rand(void);
// The initial sequence number of a connection between two IPv4 addresses,
// each an ip_addr_t, and ports.
uint32_t hombre_lwip_tcp_isn(const void* local_ip, uint16_t local_port, const void* remote_ip,
                             uint16_t remote_port);
void hombre_lwip_fail(const char* message, const char* file, int line);
void hombre_lwip_check_core_locked(void);

#ifdef __cplusplus
}
#endif

#endif
