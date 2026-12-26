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
#include "../types.hpp"
#include "../volume.hpp"
#include "theme_names.hpp"

// The monitor's prefs file: one line, theme=<name>. The first line alone is
// read; spaces and a final CR are ignored. A theme's prefs name and its
// aliases are read, whatever their case; a line that names none is as good as
// no file for the boot store, and means the default theme in the old file.
//
// The master volume has a file of its own, one line, volume=<0 to 100>, with
// " muted" after it when the sound is muted. Any other first line is as good
// as no file.
//
// The processor, chip set, floppy speed, keyboard joystick and maximum speed
// tick the monitor's Hardware tab chose have a file of their own, one line,
// cpu=<auto|68000|68020|68040> chipset=<ocs|ecs|aga|hombre>
// floppy=<normal|turbo> joystick=<off|on> maxspeed=<off|on>, whatever the
// case. The older words max68000= and max68020= are still read: either one
// with on turns maximum speed on, and a later maxspeed= wins over them. A
// word it does not know, or a part it does not name, keeps that part's
// default, which is turbo for the floppy drives, on for the keyboard joystick
// and off for the maximum speed tick, and a line that names none of them is
// as good as no file.

namespace hombre::monitor_prefs {

inline constexpr auto& kFile = theme_names::kLine;
inline constexpr auto& kName = theme_names::kPrefs;

// The name of a theme, the default's for one outside the list.
inline constexpr const char* theme_name(chrome::Theme theme) {
    const u32 index = static_cast<u32>(theme);
    return index < chrome::kThemeCount ? kName[index] : kName[0];
}

inline bool same_name(const char* a, const char* b) {
    for (;; ++a, ++b) {
        char x = *a;
        char y = *b;
        if (x >= 'A' && x <= 'Z') {
            x = static_cast<char>(x - 'A' + 'a');
        }
        if (y >= 'A' && y <= 'Z') {
            y = static_cast<char>(y - 'A' + 'a');
        }
        if (x != y) {
            return false;
        }
        if (x == '\0') {
            return true;
        }
    }
}

// The theme the first line names; false, with `out` left as it was, for a
// line that names none of the list.
inline bool parse_theme(const char* data, u32 length, chrome::Theme& out) {
    if (data == nullptr) {
        return false;
    }
    char line[32]{};
    u32 kept = 0;
    for (u32 i = 0; i < length && data[i] != '\n'; ++i) {
        const char c = data[i];
        if (c == '\r' || c == ' ' || c == '\t') {
            continue;
        }
        if (kept + 1 < sizeof line) {
            line[kept++] = c;
        }
    }
    line[kept] = '\0';
    constexpr u32 kPrefix = 6;
    if (kept < kPrefix) {
        return false;
    }
    char key[kPrefix + 1]{};
    for (u32 i = 0; i < kPrefix; ++i) {
        key[i] = line[i];
    }
    if (!same_name(key, "theme=")) {
        return false;
    }
    for (u32 i = 0; i < chrome::kThemeCount; ++i) {
        if (same_name(line + kPrefix, kName[i])) {
            out = static_cast<chrome::Theme>(i);
            return true;
        }
    }
    for (const theme_names::Alias* alias = theme_names::kAliases; alias->name != nullptr;
         ++alias) {
        if (same_name(line + kPrefix, alias->name)) {
            out = static_cast<chrome::Theme>(alias->theme);
            return true;
        }
    }
    return false;
}

// The theme the first line names, the default theme for anything else.
inline chrome::Theme parse_theme(const char* data, u32 length) {
    chrome::Theme theme = chrome::kDefaultTheme;
    return parse_theme(data, length, theme) ? theme : chrome::kDefaultTheme;
}

// Writes the file's one line, and how many bytes it takes; 0 when it does
// not fit.
inline u32 format_theme(chrome::Theme theme, char* out, u32 capacity) {
    if (out == nullptr) {
        return 0;
    }
    const char* line = kFile[static_cast<u32>(theme) < chrome::kThemeCount
                                 ? static_cast<u32>(theme)
                                 : 0];
    u32 length = 0;
    while (line[length] != '\0') {
        ++length;
    }
    if (length + 1 > capacity) {
        return 0;
    }
    for (u32 i = 0; i < length; ++i) {
        out[i] = line[i];
    }
    out[length] = '\0';
    return length;
}

// Steps over `word`, whatever its case, when the text at `at` starts with it.
inline bool take_word(const char* data, u32 end, u32& at, const char* word) {
    u32 i = at;
    for (; *word != '\0'; ++word, ++i) {
        if (i >= end) {
            return false;
        }
        char c = data[i];
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
        if (c != *word) {
            return false;
        }
    }
    at = i;
    return true;
}

// The volume the first line holds; false, with `out` left as it was, for a
// line that holds none.
inline bool parse_volume(const char* data, u32 length, Volume& out) {
    if (data == nullptr) {
        return false;
    }
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    u32 end = 0;
    while (end < length && data[end] != '\n') {
        ++end;
    }
    while (end > 0 && blank(data[end - 1])) {
        --end;
    }
    u32 at = 0;
    while (at < end && blank(data[at])) {
        ++at;
    }
    if (!take_word(data, end, at, "volume=")) {
        return false;
    }
    u32 level = 0;
    const u32 first_digit = at;
    for (; at < end && data[at] >= '0' && data[at] <= '9'; ++at) {
        level = level * 10 + static_cast<u32>(data[at] - '0');
        if (level > kFullVolume) {
            return false;
        }
    }
    if (at == first_digit) {
        return false;
    }
    bool muted = false;
    if (at < end) {
        if (!blank(data[at])) {
            return false;
        }
        while (at < end && blank(data[at])) {
            ++at;
        }
        if (!take_word(data, end, at, "muted") || at != end) {
            return false;
        }
        muted = true;
    }
    out = Volume{level, muted};
    return true;
}

// Writes the volume file's one line, and how many bytes it takes; 0 when it
// does not fit.
inline u32 format_volume(const Volume& volume, char* out, u32 capacity) {
    if (out == nullptr) {
        return 0;
    }
    char line[24]{};
    u32 length = 0;
    const auto add = [&](const char* text) {
        while (*text != '\0') {
            line[length++] = *text++;
        }
    };
    const u32 level = volume.level < kFullVolume ? volume.level : kFullVolume;
    add("volume=");
    if (level >= 100) {
        line[length++] = static_cast<char>('0' + level / 100);
    }
    if (level >= 10) {
        line[length++] = static_cast<char>('0' + level / 10 % 10);
    }
    line[length++] = static_cast<char>('0' + level % 10);
    if (volume.muted) {
        add(" muted");
    }
    add("\n");
    if (length + 1 > capacity) {
        return 0;
    }
    for (u32 i = 0; i < length; ++i) {
        out[i] = line[i];
    }
    out[length] = '\0';
    return length;
}

enum class CpuChoice : u8 { Auto = 0, M68000 = 1, M68020 = 2, M68040 = 3 };
enum class ChipsetChoice : u8 { Ocs = 0, Ecs = 1, Aga = 2, Hombre = 3 };
// How fast the floppy drives turn a disk: Normal as a real drive does, Turbo
// several times faster.
enum class FloppyChoice : u8 { Normal = 0, Turbo = 1 };
// Whether the cursor keys, Space and Right Ctrl can be the joystick in port 2.
enum class JoystickChoice : u8 { Off = 0, On = 1 };
// Whether the processor runs at its real chip's speed or as fast as the host.
enum class MaxSpeedChoice : u8 { Off = 0, On = 1 };

inline constexpr u32 kCpuChoices = 4;
inline constexpr u32 kChipsetChoices = 4;
inline constexpr u32 kFloppyChoices = 2;
inline constexpr u32 kJoystickChoices = 2;
inline constexpr u32 kMaxSpeedChoices = 2;
inline constexpr const char* kCpuWords[kCpuChoices] = {"auto", "68000", "68020", "68040"};
inline constexpr const char* kChipsetWords[kChipsetChoices] = {"ocs", "ecs", "aga", "hombre"};
inline constexpr const char* kCpuLabels[kCpuChoices] = {"Auto", "68000", "68020", "68040"};
inline constexpr const char* kChipsetLabels[kChipsetChoices] = {"OCS", "ECS", "AGA", "Hombre"};
inline constexpr const char* kFloppyWords[kFloppyChoices] = {"normal", "turbo"};
inline constexpr const char* kFloppyLabels[kFloppyChoices] = {"Normal", "Turbo"};
inline constexpr const char* kJoystickWords[kJoystickChoices] = {"off", "on"};
inline constexpr const char* kJoystickLabels[kJoystickChoices] = {"Off", "On"};
inline constexpr const char* kMaxSpeedWords[kMaxSpeedChoices] = {"off", "on"};
inline constexpr const char* kMaxSpeedLabels[kMaxSpeedChoices] = {"Off", "On"};

struct Hardware {
    CpuChoice cpu = CpuChoice::Auto;
    ChipsetChoice chipset = ChipsetChoice::Ecs;
    FloppyChoice floppy = FloppyChoice::Turbo;
    JoystickChoice joystick = JoystickChoice::On;
    MaxSpeedChoice max_speed = MaxSpeedChoice::Off;

    constexpr bool operator==(const Hardware&) const = default;
};

// The choice the codes name; a code outside its list keeps that part's
// default.
inline constexpr Hardware hardware_from_codes(u32 cpu, u32 chipset, u32 floppy,
                                              u32 joystick = 1, u32 max_speed = 0) {
    Hardware hardware;
    if (cpu < kCpuChoices) {
        hardware.cpu = static_cast<CpuChoice>(cpu);
    }
    if (chipset < kChipsetChoices) {
        hardware.chipset = static_cast<ChipsetChoice>(chipset);
    }
    if (floppy < kFloppyChoices) {
        hardware.floppy = static_cast<FloppyChoice>(floppy);
    }
    if (joystick < kJoystickChoices) {
        hardware.joystick = static_cast<JoystickChoice>(joystick);
    }
    if (max_speed < kMaxSpeedChoices) {
        hardware.max_speed = static_cast<MaxSpeedChoice>(max_speed);
    }
    return hardware;
}

inline constexpr const char* cpu_word(CpuChoice cpu) {
    const u32 i = static_cast<u32>(cpu);
    return i < kCpuChoices ? kCpuWords[i] : kCpuWords[0];
}
inline constexpr const char* chipset_word(ChipsetChoice chipset) {
    const u32 i = static_cast<u32>(chipset);
    return i < kChipsetChoices ? kChipsetWords[i] : kChipsetWords[1];
}
inline constexpr const char* cpu_label(CpuChoice cpu) {
    const u32 i = static_cast<u32>(cpu);
    return i < kCpuChoices ? kCpuLabels[i] : kCpuLabels[0];
}
inline constexpr const char* chipset_label(ChipsetChoice chipset) {
    const u32 i = static_cast<u32>(chipset);
    return i < kChipsetChoices ? kChipsetLabels[i] : kChipsetLabels[1];
}
inline constexpr const char* floppy_word(FloppyChoice floppy) {
    const u32 i = static_cast<u32>(floppy);
    return i < kFloppyChoices ? kFloppyWords[i] : kFloppyWords[1];
}
inline constexpr const char* floppy_label(FloppyChoice floppy) {
    const u32 i = static_cast<u32>(floppy);
    return i < kFloppyChoices ? kFloppyLabels[i] : kFloppyLabels[1];
}
inline constexpr const char* joystick_word(JoystickChoice joystick) {
    const u32 i = static_cast<u32>(joystick);
    return i < kJoystickChoices ? kJoystickWords[i] : kJoystickWords[1];
}
inline constexpr const char* joystick_label(JoystickChoice joystick) {
    const u32 i = static_cast<u32>(joystick);
    return i < kJoystickChoices ? kJoystickLabels[i] : kJoystickLabels[1];
}
inline constexpr const char* max_speed_word(MaxSpeedChoice max_speed) {
    const u32 i = static_cast<u32>(max_speed);
    return i < kMaxSpeedChoices ? kMaxSpeedWords[i] : kMaxSpeedWords[0];
}
inline constexpr const char* max_speed_label(MaxSpeedChoice max_speed) {
    const u32 i = static_cast<u32>(max_speed);
    return i < kMaxSpeedChoices ? kMaxSpeedLabels[i] : kMaxSpeedLabels[0];
}

// The log line that names the speed a session runs at, written when it
// starts and when the tick changes.
inline constexpr const char* speed_line(bool max_speed, CpuChoice cpu) {
    if (max_speed) {
        return "m68k: speed maximum";
    }
    switch (cpu) {
    case CpuChoice::M68000: return "m68k: speed of an A500";
    case CpuChoice::M68040: return "m68k: speed of an A4000";
    default: return "m68k: speed of an A1200";
    }
}

// The choice the first line holds; false, with `out` left as it was, for a
// line that names no processor, chip set, floppy speed, joystick or maximum
// speed choice this list has.
inline bool parse_hardware(const char* data, u32 length, Hardware& out) {
    if (data == nullptr) {
        return false;
    }
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    u32 end = 0;
    while (end < length && data[end] != '\n') {
        ++end;
    }
    Hardware read;
    bool known = false;
    u32 at = 0;
    while (at < end) {
        while (at < end && blank(data[at])) {
            ++at;
        }
        u32 word_end = at;
        while (word_end < end && !blank(data[word_end])) {
            ++word_end;
        }
        u32 value = at;
        if (take_word(data, word_end, value, "cpu=")) {
            for (u32 i = 0; i < kCpuChoices; ++i) {
                u32 after = value;
                if (take_word(data, word_end, after, kCpuWords[i]) && after == word_end) {
                    read.cpu = static_cast<CpuChoice>(i);
                    known = true;
                }
            }
        } else if (take_word(data, word_end, value, "chipset=")) {
            for (u32 i = 0; i < kChipsetChoices; ++i) {
                u32 after = value;
                if (take_word(data, word_end, after, kChipsetWords[i]) && after == word_end) {
                    read.chipset = static_cast<ChipsetChoice>(i);
                    known = true;
                }
            }
        } else if (take_word(data, word_end, value, "floppy=")) {
            for (u32 i = 0; i < kFloppyChoices; ++i) {
                u32 after = value;
                if (take_word(data, word_end, after, kFloppyWords[i]) && after == word_end) {
                    read.floppy = static_cast<FloppyChoice>(i);
                    known = true;
                }
            }
        } else if (take_word(data, word_end, value, "joystick=")) {
            for (u32 i = 0; i < kJoystickChoices; ++i) {
                u32 after = value;
                if (take_word(data, word_end, after, kJoystickWords[i]) && after == word_end) {
                    read.joystick = static_cast<JoystickChoice>(i);
                    known = true;
                }
            }
        } else if (take_word(data, word_end, value, "maxspeed=")) {
            for (u32 i = 0; i < kMaxSpeedChoices; ++i) {
                u32 after = value;
                if (take_word(data, word_end, after, kMaxSpeedWords[i]) && after == word_end) {
                    read.max_speed = static_cast<MaxSpeedChoice>(i);
                    known = true;
                }
            }
        } else if (take_word(data, word_end, value, "max68000=") ||
                   take_word(data, word_end, value, "max68020=")) {
            for (u32 i = 0; i < kMaxSpeedChoices; ++i) {
                u32 after = value;
                if (take_word(data, word_end, after, kMaxSpeedWords[i]) && after == word_end) {
                    if (i == static_cast<u32>(MaxSpeedChoice::On)) {
                        read.max_speed = MaxSpeedChoice::On;
                    }
                    known = true;
                }
            }
        }
        at = word_end;
    }
    if (!known) {
        return false;
    }
    out = read;
    return true;
}

// Writes the hardware file's one line, and how many bytes it takes; 0 when
// it does not fit.
inline u32 format_hardware(const Hardware& hardware, char* out, u32 capacity) {
    if (out == nullptr) {
        return 0;
    }
    char line[96]{};
    u32 length = 0;
    const auto add = [&](const char* text) {
        while (*text != '\0') {
            line[length++] = *text++;
        }
    };
    add("cpu=");
    add(cpu_word(hardware.cpu));
    add(" chipset=");
    add(chipset_word(hardware.chipset));
    add(" floppy=");
    add(floppy_word(hardware.floppy));
    add(" joystick=");
    add(joystick_word(hardware.joystick));
    add(" maxspeed=");
    add(max_speed_word(hardware.max_speed));
    add("\n");
    if (length + 1 > capacity) {
        return 0;
    }
    for (u32 i = 0; i < length; ++i) {
        out[i] = line[i];
    }
    out[length] = '\0';
    return length;
}

}
