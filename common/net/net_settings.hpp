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

#include "../crypto/pbkdf2.hpp"
#include "../crypto/wipe.hpp"
#include "../settings_store.hpp"
#include "net_types.hpp"
#include "wifi_station.hpp"

namespace hombre::net {

namespace net_settings_detail {

inline bool equals(const char* a, const char* b) {
    while (*a != '\0' && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

inline void load_ip4(const settings::Text& text, const char* key, u32& field) {
    char value[16]{};
    u32 parsed = 0;
    if (settings::get(text, key, value, sizeof(value)) && parse_ip4(value, parsed)) field = parsed;
}

inline bool store_ip4(settings::Text& text, const char* key, u32 address) {
    char dotted[16];
    return format_ip4(address, dotted, sizeof(dotted)) != 0 && settings::set(text, key, dotted);
}

// Joins "prefix.suffix" into key, which holds at least 16 bytes.
inline const char* key_name(char* key, const char* prefix, const char* suffix) {
    u32 at = 0;
    while (*prefix != '\0') key[at++] = *prefix++;
    key[at++] = '.';
    while (*suffix != '\0') key[at++] = *suffix++;
    key[at] = '\0';
    return key;
}

inline void load_iface(const settings::Text& text, const char* prefix, IfaceSettings& out) {
    char key[16], value[16]{};
    if (settings::get(text, key_name(key, prefix, "enabled"), value, sizeof(value)) &&
        equals(value, "off"))
        out.enabled = false;
    if (settings::get(text, key_name(key, prefix, "mode"), value, sizeof(value)) &&
        equals(value, "manual"))
        out.mode = AddressMode::Manual;
    load_ip4(text, key_name(key, prefix, "address"), out.address);
    load_ip4(text, key_name(key, prefix, "netmask"), out.netmask);
    load_ip4(text, key_name(key, prefix, "gateway"), out.gateway);
    load_ip4(text, key_name(key, prefix, "dns"), out.dns);
}

inline bool store_iface(settings::Text& text, const char* prefix, const IfaceSettings& in) {
    char key[16];
    return settings::set(text, key_name(key, prefix, "enabled"), in.enabled ? "on" : "off") &&
           settings::set(text, key_name(key, prefix, "mode"),
                         in.mode == AddressMode::Manual ? "manual" : "automatic") &&
           store_ip4(text, key_name(key, prefix, "address"), in.address) &&
           store_ip4(text, key_name(key, prefix, "netmask"), in.netmask) &&
           store_ip4(text, key_name(key, prefix, "gateway"), in.gateway) &&
           store_ip4(text, key_name(key, prefix, "dns"), in.dns);
}

inline bool hex_nibble(char c, u8& value) {
    if (c >= '0' && c <= '9') value = static_cast<u8>(c - '0');
    else if (c >= 'a' && c <= 'f') value = static_cast<u8>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F') value = static_cast<u8>(c - 'A' + 10);
    else return false;
    return true;
}

inline bool parse_ssid_hex(const char* hex, wifi::Ssid& ssid) {
    u32 length = 0;
    while (hex[length] != '\0') ++length;
    if (length < 2 || length > 2 * wifi::kSsidBytes || (length & 1) != 0) return false;
    for (u32 i = 0; i < length / 2; ++i) {
        u8 high = 0, low = 0;
        if (!hex_nibble(hex[2 * i], high) || !hex_nibble(hex[2 * i + 1], low)) return false;
        ssid.bytes[i] = static_cast<u8>((high << 4) | low);
    }
    ssid.length = static_cast<u8>(length / 2);
    return true;
}

inline void encode_hex(const u8* bytes, u32 count, char* out) {
    static constexpr char digits[] = "0123456789abcdef";
    for (u32 i = 0; i < count; ++i) {
        out[2 * i] = digits[bytes[i] >> 4];
        out[2 * i + 1] = digits[bytes[i] & 0x0F];
    }
    out[2 * count] = '\0';
}

}

// A field with a missing or bad value keeps its default; "manual" without a
// usable address, netmask and gateway falls back to automatic.
inline void load_settings(const settings::Text& text, NetSettings& out) {
    out = NetSettings{};
    net_settings_detail::load_iface(text, "wired", out.wired);
    if (out.wired.mode == AddressMode::Manual && !manual_settings_valid(out.wired))
        out.wired.mode = AddressMode::Automatic;
    net_settings_detail::load_iface(text, "wifi", out.wifi);
    if (out.wifi.mode == AddressMode::Manual && !manual_settings_valid(out.wifi))
        out.wifi.mode = AddressMode::Automatic;
}

inline bool store_settings(const NetSettings& in, settings::Text& text) {
    return net_settings_detail::store_iface(text, "wired", in.wired) &&
           net_settings_detail::store_iface(text, "wifi", in.wifi);
}

// The chosen network, as the three keys wifi.ssid, wifi.security and wifi.psk.
// A missing or bad ssid means none; wpa2 without a good psk loads with
// has_psk false.
inline void load_wifi_network(const settings::Text& text, wifi::SavedNetwork& out) {
    out = wifi::SavedNetwork{};
    char ssid_hex[2 * wifi::kSsidBytes + 1]{};
    if (!settings::get(text, "wifi.ssid", ssid_hex, sizeof(ssid_hex)) ||
        !net_settings_detail::parse_ssid_hex(ssid_hex, out.ssid)) {
        out.ssid = wifi::Ssid{};
        return;
    }
    char security[8]{};
    const bool wpa2 = settings::get(text, "wifi.security", security, sizeof(security)) &&
                      net_settings_detail::equals(security, "wpa2");
    out.security = wpa2 ? wifi::Security::Wpa2Psk : wifi::Security::Open;
    if (!wpa2) return;

    char psk_hex[2 * sizeof(out.psk) + 1]{};
    u8 psk[sizeof(out.psk)]{};
    if (settings::get(text, "wifi.psk", psk_hex, sizeof(psk_hex)) &&
        crypto::wpa_parse_hex_psk(psk_hex, psk)) {
        for (u32 i = 0; i < sizeof(out.psk); ++i) out.psk[i] = psk[i];
        out.has_psk = true;
    }
    crypto::secure_zero(psk, sizeof(psk));
    crypto::secure_zero(psk_hex, sizeof(psk_hex));
}

// An empty ssid removes all three keys. Wipes its own hex buffer.
inline bool store_wifi_network(const wifi::SavedNetwork& in, settings::Text& text) {
    if (in.ssid.length == 0) {
        return settings::remove(text, "wifi.ssid") &&
               settings::remove(text, "wifi.security") &&
               settings::remove(text, "wifi.psk");
    }
    if (static_cast<u32>(in.ssid.length) > wifi::kSsidBytes) return false;
    char ssid_hex[2 * wifi::kSsidBytes + 1]{};
    net_settings_detail::encode_hex(in.ssid.bytes, in.ssid.length, ssid_hex);
    const bool wpa2 = in.security == wifi::Security::Wpa2Psk;
    bool ok = settings::set(text, "wifi.ssid", ssid_hex) &&
              settings::set(text, "wifi.security", wpa2 ? "wpa2" : "open");
    if (wpa2 && in.has_psk) {
        char psk_hex[2 * sizeof(in.psk) + 1]{};
        net_settings_detail::encode_hex(in.psk, sizeof(in.psk), psk_hex);
        ok = ok && settings::set(text, "wifi.psk", psk_hex);
        crypto::secure_zero(psk_hex, sizeof(psk_hex));
    } else {
        ok = ok && settings::remove(text, "wifi.psk");
    }
    return ok;
}

}
