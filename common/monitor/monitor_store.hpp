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

#include "../libs/chrome_theme.hpp"
#include "../settings_store.hpp"
#include "../types.hpp"
#include "monitor_prefs.hpp"

// The monitor's three settings in the boot store, as the keys monitor.theme,
// monitor.volume and monitor.hardware. Each load returns false, leaving its
// value alone, when the key is absent or does not name a choice; each store
// sets the key and keeps the rest of the text.

namespace hombre::monitor_store {

inline constexpr char kThemeKey[] = "monitor.theme";
inline constexpr char kVolumeKey[] = "monitor.volume";
inline constexpr char kHardwareKey[] = "monitor.hardware";

namespace monitor_store_detail {

inline u32 length_of(const char* text) {
    u32 length = 0;
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}

// Joins prefix and value into out, returning its length or 0 when it does not
// fit.
inline u32 joined(const char* prefix, const char* value, char* out, u32 capacity) {
    u32 at = 0;
    const auto add = [&](const char* text) {
        for (; *text != '\0'; ++text) {
            if (at + 1 >= capacity) {
                return false;
            }
            out[at++] = *text;
        }
        return true;
    };
    if (!add(prefix) || !add(value)) {
        return 0;
    }
    out[at] = '\0';
    return at;
}

// The value of a formatted prefs line without its prefix and trailing
// newline; false when the line is not in that form.
inline bool value_of(const char* line, u32 prefix, u32 bytes, char* out, u32 capacity) {
    if (bytes <= prefix || line[bytes - 1] != '\n') {
        return false;
    }
    const u32 length = bytes - prefix - 1;
    if (length + 1 > capacity) {
        return false;
    }
    for (u32 i = 0; i < length; ++i) {
        out[i] = line[prefix + i];
    }
    out[length] = '\0';
    return true;
}

}

inline bool load_theme(const settings::Text& text, chrome::Theme& out) {
    char value[64]{};
    if (!settings::get(text, kThemeKey, value, sizeof value)) {
        return false;
    }
    char line[80]{};
    const u32 bytes = monitor_store_detail::joined("theme=", value, line, sizeof line);
    chrome::Theme theme = chrome::kDefaultTheme;
    if (bytes == 0 || !monitor_prefs::parse_theme(line, bytes, theme)) {
        return false;
    }
    out = theme;
    return true;
}

inline bool store_theme(chrome::Theme theme, settings::Text& text) {
    char line[40]{};
    const u32 bytes = monitor_prefs::format_theme(theme, line, sizeof line);
    char value[32]{};
    return monitor_store_detail::value_of(line, 6, bytes, value, sizeof value) &&
           settings::set(text, kThemeKey, value);
}

inline bool load_volume(const settings::Text& text, monitor_prefs::Volume& out) {
    char value[64]{};
    if (!settings::get(text, kVolumeKey, value, sizeof value)) {
        return false;
    }
    char line[80]{};
    const u32 bytes = monitor_store_detail::joined("volume=", value, line, sizeof line);
    monitor_prefs::Volume volume;
    if (bytes == 0 || !monitor_prefs::parse_volume(line, bytes, volume)) {
        return false;
    }
    out = volume;
    return true;
}

inline bool store_volume(const monitor_prefs::Volume& volume, settings::Text& text) {
    char line[32]{};
    const u32 bytes = monitor_prefs::format_volume(volume, line, sizeof line);
    char value[32]{};
    return monitor_store_detail::value_of(line, 7, bytes, value, sizeof value) &&
           settings::set(text, kVolumeKey, value);
}

inline bool load_hardware(const settings::Text& text, monitor_prefs::Hardware& out) {
    char value[96]{};
    if (!settings::get(text, kHardwareKey, value, sizeof value)) {
        return false;
    }
    monitor_prefs::Hardware hardware;
    if (!monitor_prefs::parse_hardware(value, monitor_store_detail::length_of(value),
                                      hardware)) {
        return false;
    }
    out = hardware;
    return true;
}

inline bool store_hardware(const monitor_prefs::Hardware& hardware, settings::Text& text) {
    char line[96]{};
    const u32 bytes = monitor_prefs::format_hardware(hardware, line, sizeof line);
    char value[96]{};
    return monitor_store_detail::value_of(line, 0, bytes, value, sizeof value) &&
           settings::set(text, kHardwareKey, value);
}

}
