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

// The resolver databases and error texts the socket library hands out, as
// AmiTCP 4 and Roadshow publish them.

namespace hombre::net::netdb {

struct Service {
    const char* name;
    u16 port;
    const char* proto;
    const char* aliases[3];
};

struct Protocol {
    const char* name;
    i32 number;
    const char* aliases[2];
};

struct Network {
    const char* name;
    u32 number;
    const char* aliases[2];
};

extern const Service kServices[];
extern const u32 kServiceCount;
extern const Protocol kProtocols[];
extern const u32 kProtocolCount;
extern const Network kNetworks[];
extern const u32 kNetworkCount;

const Service* find_service(const char* name, const char* proto);
const Service* find_service_port(u16 port, const char* proto);
const Protocol* find_protocol(const char* name);
const Protocol* find_protocol_number(i32 number);
const Network* find_network(const char* name);
const Network* find_network_number(u32 net, i32 type);

const char* errno_text(i32 code);
const char* herrno_text(i32 code);
const char* gai_text(i32 code);

}
