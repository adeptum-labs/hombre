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
#include "net_types.hpp"

namespace hombre::net::wifi {

inline constexpr u32 kSsidBytes = 32;
inline constexpr u32 kPassphraseMax = 64;   // 63 characters or 64 hex digits
inline constexpr u32 kMaxScanEntries = 16;

struct Ssid {
    u8 bytes[kSsidBytes]{};
    u8 length = 0;
};

inline bool ssid_equal(const Ssid& a, const Ssid& b) {
    if (a.length != b.length) {
        return false;
    }
    const u32 declared = a.length;
    const u32 length = declared < kSsidBytes ? declared : kSsidBytes;
    for (u32 i = 0; i < length; ++i) {
        if (a.bytes[i] != b.bytes[i]) {
            return false;
        }
    }
    return true;
}

// Bytes 0x20..0x7E as they are, any other byte as '?'; NUL-terminated.
inline void format_ssid(const Ssid& ssid, char (&out)[kSsidBytes + 1]) {
    const u32 declared = ssid.length;
    const u32 length = declared < kSsidBytes ? declared : kSsidBytes;
    for (u32 i = 0; i < length; ++i) {
        const u8 byte = ssid.bytes[i];
        out[i] = byte >= 0x20 && byte <= 0x7E ? static_cast<char>(byte) : '?';
    }
    out[length] = '\0';
}

enum class Security : u8 { Open, Wpa2Psk, Unsupported };

enum class WifiState : u8 {
    NoCard, NoFirmware, SwitchedOff, Off, Starting, CardFailed, NoNetwork,
    Deriving, Searching, Joining, Handshaking, WrongPassword, Unsupported, Connected
};

struct WifiStatus {
    WifiState state = WifiState::NoCard;
    char card[24]{};            // "Intel 4965AGN", "sim-radio"
    u8 mac[kMacBytes]{};
    Ssid network{};             // the chosen network; length 0 for none
    Security security = Security::Open;
    bool has_key = false;       // a key is held for it; never the key
    u8 bssid[kMacBytes]{};
    u8 channel = 0;
    i8 signal_dbm = 0;
    bool scanning = false;
    u32 scan_generation = 0;    // grows by one per finished scan
};

struct ScanEntry {
    Ssid ssid{};
    i8 signal_dbm = 0;
    u8 channel = 0;
    Security security = Security::Open;
};

}
