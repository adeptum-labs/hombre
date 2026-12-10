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

inline constexpr u32 kMacBytes = 6;
inline constexpr u32 kMaxFrameBytes = 1518;  // no FCS, one VLAN tag

enum class LinkKind : u8 { Wired, Wireless };
enum class Iface : u8 { Wired = 0, Wireless = 1 };
inline constexpr u32 kIfaceCount = 2;

enum class AddressMode : u8 { Automatic, Manual };

struct IfaceSettings {
    bool enabled = true;
    AddressMode mode = AddressMode::Automatic;
    u32 address = 0, netmask = 0, gateway = 0, dns = 0;
};

struct NetSettings {
    IfaceSettings wired{};
    IfaceSettings wifi{};
};

struct LinkStatus {
    bool up = false;
    u32 mbps = 0;
    bool full_duplex = false;
};

enum class IfaceState : u8 { NoCard, Off, NoLink, Configuring, Up };

struct IfaceStatus {
    IfaceState state = IfaceState::NoCard;
    char card[16]{};
    u8 mac[kMacBytes]{};
    LinkStatus link{};
    AddressMode mode = AddressMode::Automatic;
    u32 address = 0, netmask = 0, gateway = 0, dns = 0;  // in force
    bool gateway_answers = false;
    u64 rx_frames = 0, tx_frames = 0, rx_dropped = 0, tx_dropped = 0;
};

inline const char* iface_name(Iface iface) {
    switch (iface) {
    case Iface::Wired: return "wired";
    case Iface::Wireless: return "wifi";
    }
    return "";
}

inline u32 format_ip4(u32 address, char* out, u32 capacity) {
    char text[15];
    u32 length = 0;
    for (u32 shift = 24;; shift -= 8) {
        const u32 octet = (address >> shift) & 0xFFu;
        if (octet >= 100) text[length++] = static_cast<char>('0' + octet / 100);
        if (octet >= 10) text[length++] = static_cast<char>('0' + (octet / 10) % 10);
        text[length++] = static_cast<char>('0' + octet % 10);
        if (shift == 0) break;
        text[length++] = '.';
    }
    if (out == nullptr || capacity <= length) return 0;
    for (u32 i = 0; i < length; ++i) out[i] = text[i];
    out[length] = '\0';
    return length;
}

inline bool parse_ip4(const char* text, u32& out) {
    if (text == nullptr) return false;
    u32 result = 0;
    const char* at = text;
    for (u32 part = 0; part < 4; ++part) {
        u32 digits = 0;
        u32 octet = 0;
        while (*at >= '0' && *at <= '9') {
            octet = octet * 10 + static_cast<u32>(*at - '0');
            ++at;
            if (++digits > 3) return false;
        }
        if (digits == 0 || octet > 255) return false;
        result = (result << 8) | octet;
        if (part == 3) break;
        if (*at != '.') return false;
        ++at;
    }
    if (*at != '\0') return false;
    out = result;
    return true;
}

inline bool netmask_prefix(u32 netmask, u32& prefix) {
    const u32 host_bits = ~netmask;
    if ((host_bits & (host_bits + 1)) != 0) return false;
    u32 ones = 0;
    for (u32 bit = 0x80000000u; bit != 0 && (netmask & bit) != 0; bit >>= 1) ++ones;
    prefix = ones;
    return true;
}

inline bool manual_settings_valid(const IfaceSettings& settings) {
    u32 prefix = 0;
    if (!netmask_prefix(settings.netmask, prefix) || prefix < 1 || prefix > 30) return false;
    const u32 network = settings.address & settings.netmask;
    const u32 broadcast = network | ~settings.netmask;
    if (settings.address == 0 || (settings.address & 0xFF000000u) == 0x7F000000u ||
        settings.address >= 0xE0000000u)
        return false;
    if (settings.address == network || settings.address == broadcast) return false;
    if (settings.gateway != 0) {
        if ((settings.gateway & settings.netmask) != network) return false;
        if (settings.gateway == settings.address || settings.gateway == network ||
            settings.gateway == broadcast)
            return false;
    }
    return settings.dns < 0xE0000000u;
}

inline void format_mac(const u8 (&mac)[kMacBytes], char (&out)[18]) {
    static constexpr char digits[] = "0123456789abcdef";
    u32 at = 0;
    for (u32 i = 0; i < kMacBytes; ++i) {
        if (i != 0) out[at++] = ':';
        out[at++] = digits[mac[i] >> 4];
        out[at++] = digits[mac[i] & 0x0Fu];
    }
    out[at] = '\0';
}

}
