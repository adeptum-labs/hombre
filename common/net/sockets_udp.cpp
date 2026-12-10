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

// Datagram sockets. TODO: carry datagrams; until then none can be opened.

#include "sockets_internal.hpp"

#include "bsd_abi.hpp"

namespace hombre::net::sock::detail {

int udp_open(Record&) {
    return bsd::kEOPNOTSUPP;
}

void udp_close(Record&) {}

int udp_bind(Record&, Endpoint) {
    return bsd::kEOPNOTSUPP;
}

int udp_connect(Record&, Endpoint) {
    return bsd::kEOPNOTSUPP;
}

int udp_send_to(Record&, const u8*, u32, const Endpoint*, u32&) {
    return bsd::kEOPNOTSUPP;
}

int udp_receive_from(Record&, u8*, u32, bool, u32&, u32&, Endpoint&) {
    return bsd::kEOPNOTSUPP;
}

u32 udp_readiness(const Record&) {
    return 0;
}

u32 udp_readable(const Record&) {
    return 0;
}

int udp_shutdown(Record&, u32) {
    return bsd::kEOPNOTSUPP;
}

}
