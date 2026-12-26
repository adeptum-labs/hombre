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

#include "check.hpp"
#include "monitor/monitor_prefs.hpp"
#include "theme_lookup.hpp"

#include <cctype>
#include <cstring>
#include <string>
#include <vector>

using namespace hombre;

namespace {

chrome::Theme parse(const char* text) {
    return monitor_prefs::parse_theme(text, static_cast<u32>(std::strlen(text)));
}

void every_name_is_read_and_written() {
    for (u32 index = 0; index < chrome::kThemeCount; ++index) {
        const chrome::Theme theme = static_cast<chrome::Theme>(index);
        char line[40]{};
        const u32 bytes = monitor_prefs::format_theme(theme, line, sizeof line);
        CHECK(bytes != 0);
        CHECK_EQ(static_cast<char>('\n'), line[bytes - 1]);
        CHECK(parse(line) == theme);
        CHECK(parse(monitor_prefs::kFile[index]) == theme);
        CHECK(std::strcmp(monitor_prefs::theme_name(theme), monitor_prefs::kName[index]) == 0);
        // The line is the prefs name, in upper case too.
        std::string upper = std::string("THEME=") + monitor_prefs::kName[index];
        for (char& c : upper) {
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
        CHECK(parse(upper.c_str()) == theme);
    }
    for (const theme_names::Alias* alias = theme_names::kAliases; alias->name != nullptr; ++alias) {
        CHECK(alias->theme < chrome::kThemeCount);
        CHECK(parse((std::string("theme=") + alias->name).c_str()) ==
              static_cast<chrome::Theme>(alias->theme));
    }
    for (const char* prefs : test::kShippedPrefs) {
        const u32 index = test::theme_index(prefs);
        CHECK(index < chrome::kThemeCount);
        CHECK(std::string(monitor_prefs::kFile[index]) == std::string("theme=") + prefs + "\n");
    }
}

// The names every theme brings fit where they are shown and written, no two
// themes or aliases share a name in any case, and an alias names a theme
// of the list.
void the_names_of_every_theme_fit_and_stay_apart() {
    std::vector<std::string> taken;
    const auto lower = [](const char* name) {
        std::string text = name;
        for (char& c : text) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return text;
    };
    for (u32 index = 0; index < chrome::kThemeCount; ++index) {
        const usize shown = std::strlen(theme_names::kShown[index]);
        CHECK(shown >= 1 && shown <= 16);
        const usize prefs = std::strlen(theme_names::kPrefs[index]);
        CHECK(prefs >= 1 && prefs <= 25);
        taken.push_back(lower(theme_names::kPrefs[index]));
        // The name written back is the line the prefs file holds.
        CHECK(std::string(theme_names::kLine[index]) ==
              std::string("theme=") + theme_names::kPrefs[index] + "\n");
    }
    for (const theme_names::Alias* alias = theme_names::kAliases; alias->name != nullptr; ++alias) {
        CHECK(alias->theme < chrome::kThemeCount);
        const usize length = std::strlen(alias->name);
        CHECK(length >= 1 && length <= 25);
        taken.push_back(lower(alias->name));
    }
    for (usize a = 0; a < taken.size(); ++a) {
        for (usize b = a + 1; b < taken.size(); ++b) {
            CHECK(taken[a] != taken[b]);
        }
    }
    // The default theme is the first.
    CHECK_EQ(static_cast<u32>(chrome::kDefaultTheme), 0u);
}

void reading_ignores_case_spaces_and_a_carriage_return() {
    CHECK(parse("theme=workbench31\r\n") == chrome::Theme::Workbench31);
    CHECK(parse(" THEME = OS4 \r\n") == chrome::Theme::OS4);
    CHECK(parse("theme=elementary") == chrome::Theme::Elementary);
    CHECK(parse("theme=WORKBENCH 31") == chrome::Theme::Workbench31);
    CHECK(parse("\ttheme=hombre\t\r\n") == chrome::Theme::Hombre);
}

void only_the_first_line_counts() {
    CHECK(parse("theme=os4\ntheme=elementary\n") == chrome::Theme::OS4);
    CHECK(parse("theme=elementary\njunk") == chrome::Theme::Elementary);
    CHECK(parse("junk\ntheme=elementary") == chrome::Theme::Hombre);
    CHECK(parse("theme=elementary\ntheme=hombre") == chrome::Theme::Elementary);
}

void anything_else_is_the_default_theme() {
    CHECK(parse("") == chrome::Theme::Hombre);
    CHECK(parse("theme=") == chrome::Theme::Hombre);
    CHECK(parse("theme=unknown") == chrome::Theme::Hombre);
    CHECK(parse("theme=amigaos4") == chrome::Theme::Hombre);
    CHECK(parse("hombre") == chrome::Theme::Hombre);
    CHECK(parse("other=os4") == chrome::Theme::Hombre);
    CHECK(parse("theme") == chrome::Theme::Hombre);
    CHECK(parse("themeworkbench31") == chrome::Theme::Hombre);
    char binary[4] = {'t', 'h', '\0', 'x'};
    CHECK(monitor_prefs::parse_theme(binary, sizeof binary) == chrome::Theme::Hombre);
}

void the_line_needs_room_for_its_newline() {
    char line[32]{};
    CHECK_EQ(monitor_prefs::format_theme(chrome::Theme::Hombre, nullptr, sizeof line), 0u);
    CHECK_EQ(monitor_prefs::format_theme(chrome::Theme::Hombre, line, 13), 0u);
    CHECK_EQ(monitor_prefs::format_theme(chrome::Theme::Hombre, line, 14), 13u);
    CHECK(std::strcmp(line, "theme=hombre\n") == 0);
    CHECK_EQ(monitor_prefs::format_theme(chrome::Theme::Elementary, line, 18), 17u);
    CHECK(std::strcmp(line, "theme=elementary\n") == 0);
}

bool read_volume(const char* text, Volume& out) {
    return monitor_prefs::parse_volume(text, static_cast<u32>(std::strlen(text)), out);
}

void the_volume_starts_at_forty_percent_unmuted() {
    const Volume volume;
    CHECK_EQ(volume.level, 40u);
    CHECK(!volume.muted);
}

void every_volume_is_written_and_read_back() {
    for (u32 level = 0; level <= 100; ++level) {
        for (const bool muted : {false, true}) {
            char line[32]{};
            const u32 bytes = monitor_prefs::format_volume({level, muted}, line, sizeof line);
            CHECK(bytes != 0);
            CHECK_EQ(static_cast<char>('\n'), line[bytes - 1]);
            const std::string expected =
                "volume=" + std::to_string(level) + (muted ? " muted\n" : "\n");
            CHECK(std::string(line) == expected);
            Volume read{(level + 1) % 100, !muted};
            CHECK(read_volume(line, read));
            CHECK_EQ(read.level, level);
            CHECK(read.muted == muted);
        }
    }
}

void a_volume_line_ignores_case_outer_spaces_and_what_follows() {
    Volume volume;
    CHECK(read_volume("  VOLUME=7 \t MUTED \r\nvolume=90\n", volume));
    CHECK_EQ(volume.level, 7u);
    CHECK(volume.muted);
    CHECK(read_volume("volume=100", volume));
    CHECK_EQ(volume.level, 100u);
    CHECK(!volume.muted);
}

// A line that is not a volume is as good as no file: nothing is changed.
void anything_else_is_no_volume() {
    for (const char* text :
         {"", "\n", "volume=", "volume= 40", "volume =40", "volume=101", "volume=1000",
          "volume=4294967336", "volume=-1", "volume=4x", "volume=40muted", "volume=40 mute",
          "volume=40 muted now", "volume=40 50", "theme=hombre", "40", "\nvolume=40"}) {
        Volume volume{12, true};
        CHECK(!read_volume(text, volume));
        CHECK_EQ(volume.level, 12u);
        CHECK(volume.muted);
    }
    Volume volume;
    CHECK(!monitor_prefs::parse_volume(nullptr, 0, volume));
}

void the_volume_line_needs_room_for_its_newline() {
    char line[32]{};
    CHECK_EQ(monitor_prefs::format_volume({40, false}, nullptr, sizeof line), 0u);
    CHECK_EQ(monitor_prefs::format_volume({40, false}, line, 10), 0u);
    CHECK_EQ(monitor_prefs::format_volume({40, false}, line, 11), 10u);
    CHECK(std::strcmp(line, "volume=40\n") == 0);
    // A level beyond full is written as full.
    CHECK_EQ(monitor_prefs::format_volume({250, true}, line, sizeof line), 17u);
    CHECK(std::strcmp(line, "volume=100 muted\n") == 0);
}

bool parse_hw(const char* text, monitor_prefs::Hardware& out) {
    return monitor_prefs::parse_hardware(text, static_cast<u32>(std::strlen(text)), out);
}

void every_hardware_choice_is_written_and_read_back() {
    using monitor_prefs::Hardware;
    for (u32 cpu = 0; cpu < monitor_prefs::kCpuChoices; ++cpu) {
        for (u32 chipset = 0; chipset < monitor_prefs::kChipsetChoices; ++chipset) {
            for (u32 floppy = 0; floppy < monitor_prefs::kFloppyChoices; ++floppy) {
                for (u32 joystick = 0; joystick < monitor_prefs::kJoystickChoices; ++joystick) {
                    for (u32 max_speed = 0; max_speed < monitor_prefs::kMaxSpeedChoices;
                         ++max_speed) {
                        const Hardware written = monitor_prefs::hardware_from_codes(
                            cpu, chipset, floppy, joystick, max_speed);
                        char line[96]{};
                        const u32 bytes =
                            monitor_prefs::format_hardware(written, line, sizeof line);
                        CHECK(bytes > 0);
                        Hardware read{monitor_prefs::CpuChoice::M68020,
                                      monitor_prefs::ChipsetChoice::Aga,
                                      monitor_prefs::FloppyChoice::Normal,
                                      monitor_prefs::JoystickChoice::Off,
                                      monitor_prefs::MaxSpeedChoice::Off};
                        CHECK(monitor_prefs::parse_hardware(line, bytes, read));
                        CHECK(read == written);
                    }
                }
            }
        }
    }
    char line[96]{};
    CHECK_EQ(monitor_prefs::format_hardware({}, line, sizeof line), 59u);
    CHECK(std::strcmp(line, "cpu=auto chipset=ecs floppy=turbo joystick=on maxspeed=off\n") ==
          0);
    CHECK_EQ(monitor_prefs::format_hardware({monitor_prefs::CpuChoice::M68000,
                                             monitor_prefs::ChipsetChoice::Ocs,
                                             monitor_prefs::FloppyChoice::Normal},
                                            line, sizeof line),
             61u);
    CHECK(std::strcmp(line,
                      "cpu=68000 chipset=ocs floppy=normal joystick=on maxspeed=off\n") == 0);
    CHECK_EQ(monitor_prefs::format_hardware(
                 {monitor_prefs::CpuChoice::M68000, monitor_prefs::ChipsetChoice::Ocs,
                  monitor_prefs::FloppyChoice::Normal, monitor_prefs::JoystickChoice::Off,
                  monitor_prefs::MaxSpeedChoice::On},
                 line, sizeof line),
             61u);
    CHECK(std::strcmp(line,
                      "cpu=68000 chipset=ocs floppy=normal joystick=off maxspeed=on\n") == 0);
}

void the_hardware_line_needs_room_for_its_newline() {
    const monitor_prefs::Hardware longest{monitor_prefs::CpuChoice::M68020,
                                          monitor_prefs::ChipsetChoice::Hombre,
                                          monitor_prefs::FloppyChoice::Normal,
                                          monitor_prefs::JoystickChoice::Off,
                                          monitor_prefs::MaxSpeedChoice::Off};
    char line[96]{};
    CHECK_EQ(monitor_prefs::format_hardware(longest, nullptr, sizeof line), 0u);
    CHECK_EQ(monitor_prefs::format_hardware(longest, line, 65), 0u);
    CHECK_EQ(monitor_prefs::format_hardware(longest, line, 66), 65u);
    CHECK(std::strcmp(line,
                      "cpu=68020 chipset=hombre floppy=normal joystick=off maxspeed=off\n") ==
          0);
}

void a_hardware_line_ignores_case_blanks_and_unknown_words() {
    using monitor_prefs::ChipsetChoice;
    using monitor_prefs::CpuChoice;
    using monitor_prefs::FloppyChoice;
    using monitor_prefs::Hardware;
    using monitor_prefs::JoystickChoice;
    using monitor_prefs::MaxSpeedChoice;
    Hardware read;
    CHECK(parse_hw("CPU=68020 ChipSet=AGA\r\n", read));
    CHECK(read == (Hardware{CpuChoice::M68020, ChipsetChoice::Aga, FloppyChoice::Turbo}));
    CHECK(parse_hw("  chipset=hombre  ", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Hombre, FloppyChoice::Turbo}));
    CHECK(parse_hw("cpu=68000\nchipset=ocs", read));
    CHECK(read == (Hardware{CpuChoice::M68000, ChipsetChoice::Ecs, FloppyChoice::Turbo}));
    CHECK(parse_hw("cpu=68040 chipset=aga", read));
    CHECK(read == (Hardware{CpuChoice::M68040, ChipsetChoice::Aga, FloppyChoice::Turbo}));
    CHECK(parse_hw("cpu=68030 chipset=ocs extra=1", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ocs, FloppyChoice::Turbo}));
    CHECK(parse_hw("cpu=68000 FLOPPY=Normal", read));
    CHECK(read == (Hardware{CpuChoice::M68000, ChipsetChoice::Ecs, FloppyChoice::Normal}));
    // A speed it does not know is turbo, with the rest read.
    CHECK(parse_hw("chipset=ocs floppy=fast", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ocs, FloppyChoice::Turbo}));
    CHECK(parse_hw("floppy=normal", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Normal}));
    CHECK(parse_hw("JOYSTICK=Off", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::Off}));
    CHECK(parse_hw("cpu=68000 joystick=ON", read));
    CHECK(read == (Hardware{CpuChoice::M68000, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On}));
    // A joystick word it does not know is on, with the rest read.
    CHECK(parse_hw("chipset=ocs joystick=fast", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ocs, FloppyChoice::Turbo,
                            JoystickChoice::On}));
    CHECK(parse_hw("MAXSPEED=ON", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::On}));
    CHECK(parse_hw("cpu=68000 maxspeed=off", read));
    CHECK(read == (Hardware{CpuChoice::M68000, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::Off}));
    // A tick word it does not know is off, with the rest read.
    CHECK(parse_hw("chipset=ocs maxspeed=yes", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ocs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::Off}));
}

// A file written before the floppy speed was a choice has no entry for it,
// which is turbo; one written before the joystick choice has none, which is
// on.
void a_file_without_the_floppy_entry_means_turbo() {
    using monitor_prefs::ChipsetChoice;
    using monitor_prefs::CpuChoice;
    using monitor_prefs::FloppyChoice;
    using monitor_prefs::Hardware;
    using monitor_prefs::JoystickChoice;
    Hardware read{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Normal,
                  JoystickChoice::Off};
    CHECK(parse_hw("cpu=68000 chipset=ocs\n", read));
    CHECK(read == (Hardware{CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Turbo,
                            JoystickChoice::On}));
    CHECK(read.floppy == FloppyChoice::Turbo);
    CHECK(Hardware{}.floppy == FloppyChoice::Turbo);
    CHECK(Hardware{}.joystick == JoystickChoice::On);
}

void a_file_without_the_joystick_entry_means_on() {
    using monitor_prefs::ChipsetChoice;
    using monitor_prefs::CpuChoice;
    using monitor_prefs::FloppyChoice;
    using monitor_prefs::Hardware;
    using monitor_prefs::JoystickChoice;
    Hardware read{CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Normal,
                  JoystickChoice::Off};
    CHECK(parse_hw("cpu=68000 chipset=ocs floppy=normal\n", read));
    CHECK(read == (Hardware{CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Normal,
                            JoystickChoice::On}));
    CHECK(read.joystick == JoystickChoice::On);
}

// A file written before the maximum speed tick was a choice has no entry
// for it, which is off.
void a_file_without_the_max_speed_entry_means_off() {
    using monitor_prefs::ChipsetChoice;
    using monitor_prefs::CpuChoice;
    using monitor_prefs::FloppyChoice;
    using monitor_prefs::Hardware;
    using monitor_prefs::JoystickChoice;
    using monitor_prefs::MaxSpeedChoice;
    Hardware read{CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Normal,
                  JoystickChoice::Off, MaxSpeedChoice::On};
    CHECK(parse_hw("cpu=68000 chipset=ocs floppy=normal joystick=off\n", read));
    CHECK(read == (Hardware{CpuChoice::M68000, ChipsetChoice::Ocs, FloppyChoice::Normal,
                            JoystickChoice::Off, MaxSpeedChoice::Off}));
    CHECK(read.max_speed == MaxSpeedChoice::Off);
    CHECK(Hardware{}.max_speed == MaxSpeedChoice::Off);
}

void a_maximum_speed_word_alone_is_known() {
    using monitor_prefs::ChipsetChoice;
    using monitor_prefs::CpuChoice;
    using monitor_prefs::FloppyChoice;
    using monitor_prefs::Hardware;
    using monitor_prefs::JoystickChoice;
    using monitor_prefs::MaxSpeedChoice;
    Hardware read;
    CHECK(parse_hw("maxspeed=on", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::On}));
    CHECK(parse_hw("maxspeed=off", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::Off}));
    CHECK(parse_hw("MaxSpeed=oN", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::On}));
    // The old words are still read: either one on turns maximum speed on.
    CHECK(parse_hw("max68000=on", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::On}));
    CHECK(parse_hw("max68020=on", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::On}));
    CHECK(parse_hw("max68000=off max68020=off", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::Off}));
    CHECK(parse_hw("Max68000=oN MAX68020=OFF", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::On}));
    CHECK(parse_hw("max68020=on max68000=off", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::On}));
    // A later maxspeed= wins over an old word.
    CHECK(parse_hw("max68000=on maxspeed=off", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::Off}));
    CHECK(parse_hw("max68020=off maxspeed=on", read));
    CHECK(read == (Hardware{CpuChoice::Auto, ChipsetChoice::Ecs, FloppyChoice::Turbo,
                            JoystickChoice::On, MaxSpeedChoice::On}));
}

void anything_else_is_no_hardware_choice() {
    using monitor_prefs::Hardware;
    const Hardware kept{monitor_prefs::CpuChoice::M68020, monitor_prefs::ChipsetChoice::Aga,
                        monitor_prefs::FloppyChoice::Normal};
    for (const char* text : {"", "cpu=68030", "floppy=fast", "joystick=fast", "maxspeed=yes",
                             "max68000=yes", "max68020=fast", "volume=40",
                             "cpu=68000chipset=ocs", "cpu=68000joystick=on", "cpu= 68000",
                             "theme=hombre"}) {
        Hardware read = kept;
        CHECK(!parse_hw(text, read));
        CHECK(read == kept);
    }
    CHECK(monitor_prefs::hardware_from_codes(1, 0, 0) ==
          (Hardware{monitor_prefs::CpuChoice::M68000, monitor_prefs::ChipsetChoice::Ocs,
                    monitor_prefs::FloppyChoice::Normal}));
    CHECK(monitor_prefs::hardware_from_codes(4, 4, 2) == Hardware{});
    CHECK(monitor_prefs::hardware_from_codes(2, 9, 0) ==
          (Hardware{monitor_prefs::CpuChoice::M68020, monitor_prefs::ChipsetChoice::Ecs,
                    monitor_prefs::FloppyChoice::Normal}));
    CHECK(monitor_prefs::hardware_from_codes(1, 0, 0, 0) ==
          (Hardware{monitor_prefs::CpuChoice::M68000, monitor_prefs::ChipsetChoice::Ocs,
                    monitor_prefs::FloppyChoice::Normal, monitor_prefs::JoystickChoice::Off}));
    CHECK(monitor_prefs::hardware_from_codes(4, 4, 2, 9) == Hardware{});
    CHECK(monitor_prefs::hardware_from_codes(1, 0, 0, 0, 1) ==
          (Hardware{monitor_prefs::CpuChoice::M68000, monitor_prefs::ChipsetChoice::Ocs,
                    monitor_prefs::FloppyChoice::Normal, monitor_prefs::JoystickChoice::Off,
                    monitor_prefs::MaxSpeedChoice::On}));
    CHECK(monitor_prefs::hardware_from_codes(1, 0, 0, 0, 2) ==
          (Hardware{monitor_prefs::CpuChoice::M68000, monitor_prefs::ChipsetChoice::Ocs,
                    monitor_prefs::FloppyChoice::Normal, monitor_prefs::JoystickChoice::Off,
                    monitor_prefs::MaxSpeedChoice::Off}));
}

// A session runs a 68000, a 68020 or a 68040, never Auto: Auto gets the A1200 text,
// the same as any processor that is not a 68000.
void a_speed_line_names_each_speed_and_auto_gets_the_a1200_text() {
    for (const monitor_prefs::CpuChoice cpu :
         {monitor_prefs::CpuChoice::Auto, monitor_prefs::CpuChoice::M68000,
          monitor_prefs::CpuChoice::M68020}) {
        CHECK(std::strcmp(monitor_prefs::speed_line(true, cpu), "m68k: speed maximum") == 0);
    }
    CHECK(std::strcmp(monitor_prefs::speed_line(false, monitor_prefs::CpuChoice::M68000),
                      "m68k: speed of an A500") == 0);
    CHECK(std::strcmp(monitor_prefs::speed_line(false, monitor_prefs::CpuChoice::M68020),
                      "m68k: speed of an A1200") == 0);
    CHECK(std::strcmp(monitor_prefs::speed_line(false, monitor_prefs::CpuChoice::M68040),
                      "m68k: speed of an A4000") == 0);
    CHECK(std::strcmp(monitor_prefs::speed_line(false, monitor_prefs::CpuChoice::Auto),
                      "m68k: speed of an A1200") == 0);
}

}

int main() {
    every_name_is_read_and_written();
    the_names_of_every_theme_fit_and_stay_apart();
    reading_ignores_case_spaces_and_a_carriage_return();
    only_the_first_line_counts();
    anything_else_is_the_default_theme();
    the_line_needs_room_for_its_newline();
    the_volume_starts_at_forty_percent_unmuted();
    every_volume_is_written_and_read_back();
    a_volume_line_ignores_case_outer_spaces_and_what_follows();
    anything_else_is_no_volume();
    the_volume_line_needs_room_for_its_newline();
    every_hardware_choice_is_written_and_read_back();
    the_hardware_line_needs_room_for_its_newline();
    a_hardware_line_ignores_case_blanks_and_unknown_words();
    a_file_without_the_floppy_entry_means_turbo();
    a_file_without_the_joystick_entry_means_on();
    a_file_without_the_max_speed_entry_means_off();
    a_maximum_speed_word_alone_is_known();
    anything_else_is_no_hardware_choice();
    a_speed_line_names_each_speed_and_auto_gets_the_a1200_text();
    return check::finish("test_monitor_prefs");
}
