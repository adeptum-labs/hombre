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
#include "iwn4965_regs.hpp"
#include "wifi_radio.hpp"

namespace hombre::net::iwn {

inline constexpr u32 kEepromWords = 512;   // 1 KiB, as read from the card

struct Eeprom {
    u16 sku_cap = 0, rfcfg = 0;
    u8 mac[6]{};
    char domain[5]{};
    u8 maxpwr_2ghz = 38, maxpwr_5ghz = 38;      // range-checked as iwn4965_read_eeprom does
    i16 voltage = 0;
    Eeprom4965Band bands[8]{};
    wifi::RadioChannel channels[wifi::kMaxChannels]{};
    u32 channel_count = 0;
    i8 maxpwr[256]{};                           // per channel number, dBm, 0 = not allowed
};

// Reads the EEPROM as 512 little-endian words as the card presents them.
// five_ghz=false keeps only the 2.4 GHz channel group; the 40 MHz groups
// are always skipped. Returns false when the image is shorter than 1 KiB.
bool parse_eeprom(const u16* words, u32 count, bool five_ghz, Eeprom& out);

}
