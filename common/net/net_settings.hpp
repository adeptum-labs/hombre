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

#include "../settings_store.hpp"
#include "net_types.hpp"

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

}

// A field with a missing or bad value keeps its default; "manual" without a
// usable address, netmask and gateway falls back to automatic.
inline void load_settings(const settings::Text& text, NetSettings& out) {
    out = NetSettings{};
    char value[16]{};
    if (settings::get(text, "wired.enabled", value, sizeof(value)) &&
        net_settings_detail::equals(value, "off"))
        out.wired.enabled = false;
    if (settings::get(text, "wired.mode", value, sizeof(value)) &&
        net_settings_detail::equals(value, "manual"))
        out.wired.mode = AddressMode::Manual;
    net_settings_detail::load_ip4(text, "wired.address", out.wired.address);
    net_settings_detail::load_ip4(text, "wired.netmask", out.wired.netmask);
    net_settings_detail::load_ip4(text, "wired.gateway", out.wired.gateway);
    net_settings_detail::load_ip4(text, "wired.dns", out.wired.dns);
    if (out.wired.mode == AddressMode::Manual && !manual_settings_valid(out.wired))
        out.wired.mode = AddressMode::Automatic;
}

inline bool store_settings(const NetSettings& in, settings::Text& text) {
    return settings::set(text, "wired.enabled", in.wired.enabled ? "on" : "off") &&
           settings::set(text, "wired.mode",
                         in.wired.mode == AddressMode::Manual ? "manual" : "automatic") &&
           net_settings_detail::store_ip4(text, "wired.address", in.wired.address) &&
           net_settings_detail::store_ip4(text, "wired.netmask", in.wired.netmask) &&
           net_settings_detail::store_ip4(text, "wired.gateway", in.wired.gateway) &&
           net_settings_detail::store_ip4(text, "wired.dns", in.wired.dns);
}

}
