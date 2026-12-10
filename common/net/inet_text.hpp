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

// IPv4 address text in the forms BSD programs and their databases use.

namespace hombre::net::text {

namespace detail {

inline u32 digit_value(char c) {
    if (c >= '0' && c <= '9') return static_cast<u32>(c - '0');
    if (c >= 'a' && c <= 'f') return static_cast<u32>(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return static_cast<u32>(c - 'A' + 10);
    return 16;
}

// Reads one part as decimal, octal or hexadecimal. A part wider than 32 bits
// has no meaning in any of the address forms.
inline bool parse_number(const char*& at, u64& value) {
    const char* p = at;
    u32 base = 10;
    if (p[0] == '0') {
        base = 8;
        if (p[1] == 'x' || p[1] == 'X') {
            base = 16;
            p += 2;
            if (digit_value(p[0]) >= base) return false;
        }
    }
    u64 acc = 0;
    u32 digits = 0;
    while (digit_value(*p) < base) {
        acc = acc * base + digit_value(*p);
        if (acc > 0xFFFFFFFFull) return false;
        ++p;
        ++digits;
    }
    if (digits == 0) return false;
    value = acc;
    at = p;
    return true;
}

inline bool parse_parts(const char* text, u64 (&parts)[4], u32& count, const char*& end) {
    if (text == nullptr) return false;
    count = 0;
    const char* at = text;
    for (;;) {
        if (count == 4) return false;
        u64 value = 0;
        if (!parse_number(at, value)) return false;
        parts[count++] = value;
        if (*at != '.') break;
        ++at;
    }
    end = at;
    return true;
}

}

// inet_aton: the last part carries whatever bits the earlier parts leave.
inline bool parse_inet_aton(const char* text, u32& out) {
    u64 parts[4];
    u32 count = 0;
    const char* end = nullptr;
    if (!detail::parse_parts(text, parts, count, end)) return false;
    if (*end != '\0' && *end != ' ' && *end != '\t' && *end != '\n') return false;
    u32 address = 0;
    for (u32 i = 0; i + 1 < count; ++i) {
        if (parts[i] > 0xFFull) return false;
        address = (address << 8) | static_cast<u32>(parts[i]);
    }
    const u32 last_bits = 8 * (5 - count);
    if (last_bits == 32) {
        address = static_cast<u32>(parts[count - 1]);
    } else {
        if (parts[count - 1] > ((1ull << last_bits) - 1)) return false;
        address = (address << last_bits) | static_cast<u32>(parts[count - 1]);
    }
    out = address;
    return true;
}

// inet_network: the parts fill the low-order bytes from the left.
inline u32 parse_inet_network(const char* text) {
    u64 parts[4];
    u32 count = 0;
    const char* end = nullptr;
    if (!detail::parse_parts(text, parts, count, end) || *end != '\0') return 0xFFFFFFFFu;
    u32 network = 0;
    for (u32 i = 0; i < count; ++i) {
        if (parts[i] > 0xFFull) return 0xFFFFFFFFu;
        network = (network << 8) | static_cast<u32>(parts[i]);
    }
    return network;
}

// inet_pton: exactly four canonical decimal octets.
inline bool parse_dotted_quad(const char* text, u32& out) {
    if (text == nullptr) return false;
    u32 address = 0;
    const char* at = text;
    for (u32 part = 0; part < 4; ++part) {
        const char* start = at;
        u32 value = 0;
        while (*at >= '0' && *at <= '9') {
            value = value * 10 + static_cast<u32>(*at - '0');
            if (value > 255) return false;
            ++at;
        }
        const u32 digits = static_cast<u32>(at - start);
        if (digits == 0) return false;
        if (digits > 1 && *start == '0') return false;
        address = (address << 8) | value;
        if (part == 3) break;
        if (*at != '.') return false;
        ++at;
    }
    if (*at != '\0') return false;
    out = address;
    return true;
}

inline u32 format_dotted(u32 address, char (&out)[16]) {
    u32 length = 0;
    for (u32 shift = 24;; shift -= 8) {
        const u32 octet = (address >> shift) & 0xFFu;
        if (octet >= 100) out[length++] = static_cast<char>('0' + octet / 100);
        if (octet >= 10) out[length++] = static_cast<char>('0' + (octet / 10) % 10);
        out[length++] = static_cast<char>('0' + octet % 10);
        if (shift == 0) break;
        out[length++] = '.';
    }
    out[length] = '\0';
    return length;
}

inline u32 lna_of(u32 address) {
    if ((address & 0x80000000u) == 0) return address & 0x00FFFFFFu;
    if ((address & 0xC0000000u) == 0x80000000u) return address & 0xFFFFu;
    return address & 0xFFu;
}

inline u32 net_of(u32 address) {
    if ((address & 0x80000000u) == 0) return address >> 24;
    if ((address & 0xC0000000u) == 0x80000000u) return address >> 16;
    return address >> 8;
}

inline u32 make_addr(u32 net, u32 host) {
    if (net < 128) return (net << 24) | (host & 0x00FFFFFFu);
    if (net < 65536) return (net << 16) | (host & 0xFFFFu);
    if (net < 16777216) return (net << 8) | (host & 0xFFu);
    return net | host;
}

inline bool parse_port(const char* text, u16& out) {
    if (text == nullptr) return false;
    u32 value = 0;
    u32 digits = 0;
    for (const char* at = text; *at != '\0'; ++at) {
        if (*at < '0' || *at > '9') return false;
        if (++digits > 5) return false;
        value = value * 10 + static_cast<u32>(*at - '0');
    }
    if (digits == 0 || value > 65535) return false;
    out = static_cast<u16>(value);
    return true;
}

}
