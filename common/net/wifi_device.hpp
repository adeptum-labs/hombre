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

#include "net_device.hpp"
#include "wifi_radio.hpp"

namespace hombre::net::wifi {

class Station;

// The station as a card of the network stack: the stack sends and receives
// Ethernet frames here, and each poll moves the station on.
class WifiDevice {
public:
    void bind(Station& station, const Radio& radio);
    NetDevice device();

private:
    static bool transmit_entry(void* ctx, const u8* frame, u32 bytes);
    static u32 receive_entry(void* ctx, u8* out, u32 capacity);
    static LinkStatus service_entry(void* ctx);

    Station* station_ = nullptr;
    const Radio* radio_ = nullptr;
};

}
