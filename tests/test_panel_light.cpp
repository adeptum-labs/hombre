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
#include "panel_light.hpp"

#include <map>
#include <string>
#include <vector>

using namespace hombre;

namespace {

using Bytes = std::vector<u8>;

void add(Bytes& to, const Bytes& more) {
    to.insert(to.end(), more.begin(), more.end());
}

Bytes name(const std::string& text) {
    return Bytes(text.begin(), text.end());
}

// A field list behind its length, which takes two bytes.
Bytes field(const std::string& region, const Bytes& list) {
    Bytes out{0x5B, 0x81};
    const u32 length = 2 + 4 + 1 + static_cast<u32>(list.size());
    out.push_back(static_cast<u8>(0x40 | (length & 0xF)));
    out.push_back(static_cast<u8>(length >> 4));
    add(out, name(region));
    out.push_back(0x01);
    add(out, list);
    return out;
}

// A gap of that many bytes in a field list.
Bytes gap(u32 bytes) {
    const u32 bits = bytes * 8;
    return Bytes{0x00, static_cast<u8>(0x80 | (bits & 0xF)), static_cast<u8>(bits >> 4),
                 static_cast<u8>(bits >> 12)};
}

Bytes whole(const std::string& text) {
    Bytes out = name(text);
    out.push_back(8);
    return out;
}

struct Tables {
    Bytes fadt = Bytes(116);
    Bytes dsdt = Bytes(36);

    void put_u32(Bytes& table, u32 at, u32 value) {
        for (u32 i = 0; i < 4; ++i) {
            table[at + i] = static_cast<u8>(value >> (8 * i));
        }
    }

    explicit Tables(bool with_question = true) {
        put_u32(fadt, 4, 116);
        put_u32(fadt, 48, 0xB2);
        fadt[52] = 0xF0;
        fadt[53] = 0xF1;
        put_u32(fadt, 64, 0x1004);
        add(dsdt, {0x5B, 0x80, 'I', 'O', '_', 'T', 0x01, 0x0B, 0x00, 0x08, 0x0A, 0x10});
        Bytes list = gap(8);
        add(list, whole("TRP0"));
        add(dsdt, field("IO_T", list));
        add(dsdt, {0x5B, 0x80, 'G', 'N', 'V', 'S', 0x00, 0x0C, 0x00, 0x10, 0xE7, 0x3F, 0x0A, 0xFF});
        list = name("OSYS");
        list.push_back(16);
        add(list, whole("SMIF"));
        add(list, whole("PRM0"));
        add(dsdt, field("GNVS", list));
        add(dsdt, {0x5B, 0x80, 'E', 'R', 'A', 'M', 0x03, 0x00, 0x0A, 0xFF});
        list = gap(0x90);
        add(list, {'L', 'I', 'D', 'S', 1, 0x00, 7, 0x01, 0x00, 0x00});
        add(list, gap(0x12));
        add(list, whole("BNDT"));
        add(list, gap(0x45));
        add(list, whole("NBTP"));
        add(dsdt, field("ERAM", list));
        add(dsdt, {0x5B, 0x80, 'B', 'D', 'A', 'B', 0x00, 0x0B, 0x00, 0x04, 0x0A, 0xFF});
        list = gap(0xB1);
        add(list, whole("BDB1"));
        add(dsdt, field("BDAB", list));
        if (with_question) {
            add(dsdt, Bytes(std::begin(panel_light_detail::kAskForTemperature),
                            std::end(panel_light_detail::kAskForTemperature)));
        }
        put_u32(dsdt, 4, static_cast<u32>(dsdt.size()));
    }

    PanelLightMap map() const { return panel_light_map(fadt.data(), dsdt.data()); }
};

void the_tables_tell_where_everything_is() {
    const PanelLightMap map = Tables().map();
    CHECK(map.present);
    CHECK_EQ(map.smi_port, 0xB2u);
    CHECK_EQ(map.acpi_on, 0xF0u);
    CHECK_EQ(map.acpi_off, 0xF1u);
    CHECK_EQ(map.control_port, 0x1004u);
    CHECK_EQ(map.function, 0x3FE71002u);
    CHECK_EQ(map.parameter, 0x3FE71003u);
    CHECK_EQ(map.trap_port, 0x808u);
    CHECK_EQ(map.answer, 0x4B1u);
    CHECK_EQ(map.light, 0xA3u);
    CHECK_EQ(map.temperature, 0xE9u);
}

void another_machine_is_left_alone() {
    CHECK(!Tables(false).map().present);
    Tables no_mode;
    no_mode.fadt[52] = 0;
    CHECK(!no_mode.map().present);
    Tables short_fadt;
    short_fadt.put_u32(short_fadt.fadt, 4, 60);
    CHECK(!short_fadt.map().present);
    CHECK(!panel_light_map(nullptr, nullptr).present);
}

// A table cut off anywhere is read no further than it goes.
void a_cut_table_is_refused() {
    const Tables tables;
    for (u32 length = 36; length < tables.dsdt.size(); ++length) {
        Tables cut;
        cut.dsdt.resize(length);
        cut.dsdt.shrink_to_fit();
        cut.put_u32(cut.dsdt, 4, length);
        CHECK(!cut.map().present);
    }
}

// The laptop as the driver sees it: the controller takes a step for each
// look at its status.
struct Laptop {
    u8 registers[256]{};
    std::map<u64, u8> memory;
    std::vector<u8> questions;
    std::vector<std::pair<u16, u8>> firmware;
    bool acpi = false;
    bool dead = false;
    u8 reply = 0;
    bool full = false;
    u8 command = 0;
    std::vector<u8> data;

    u16 in16(u16 port) {
        CHECK_EQ(port, 0x1004u);
        return acpi ? 0x1C01 : 0x1C00;
    }
    u8 in8(u16 port) {
        if (port == 0x62) {
            CHECK(full);
            full = false;
            return reply;
        }
        CHECK_EQ(port, 0x66u);
        return static_cast<u8>((dead ? 0x02 : 0) | (full ? 0x01 : 0) |
                               (questions.empty() ? 0 : 0x20));
    }
    void answer(u8 value) {
        reply = value;
        full = true;
    }
    void out8(u16 port, u8 value) {
        if (port == 0x66) {
            CHECK(!full);
            command = value;
            data.clear();
            if (value == 0x84) {
                answer(questions.empty() ? 0 : questions.front());
                if (!questions.empty()) {
                    questions.erase(questions.begin());
                }
            }
        } else if (port == 0x62) {
            data.push_back(value);
            if (command == 0x80) {
                answer(registers[value]);
            } else if (command == 0x81 && data.size() == 2) {
                registers[data[0]] = data[1];
            }
        } else {
            firmware.emplace_back(port, value);
            if (port == 0xB2) {
                acpi = value == 0xF0;
            }
            if (port == 0x808) {
                CHECK_EQ(memory[0x3FE71002], 0x89u);
                CHECK_EQ(memory[0x3FE71003], 0x35u);
                memory[0x4B1] = 0x3D;
            }
        }
    }
    u8 peek(u64 phys) { return memory[phys]; }
    void poke(u64 phys, u8 value) { memory[phys] = value; }
};

struct Rig {
    Laptop laptop;
    PanelLight<Laptop> light;
    u64 now = 1000;

    Rig() { light.start(Tables().map()); }

    // The levels told of in that many milliseconds.
    std::vector<u32> run(u32 ms) {
        std::vector<u32> levels;
        for (u32 i = 0; i < ms; ++i, now += 1000) {
            u32 level = 99;
            if (light.tick(laptop, now, level)) {
                levels.push_back(level);
            }
        }
        return levels;
    }
};

void the_firmware_mode_is_on_for_a_moment() {
    Rig r;
    r.run(100);
    CHECK_EQ(r.laptop.firmware.size(), usize{2});
    CHECK(r.laptop.firmware[0] == std::make_pair(u16{0xB2}, u8{0xF0}));
    CHECK(r.laptop.firmware[1] == std::make_pair(u16{0xB2}, u8{0xF1}));
}

void only_a_change_of_the_light_is_told() {
    Rig r;
    r.laptop.registers[0xA3] = 7;
    CHECK(r.run(500).empty());
    r.laptop.registers[0xA3] = 6;
    CHECK(r.run(500) == std::vector<u32>{6});
    r.laptop.registers[0xA3] = 0;
    CHECK(r.run(500) == std::vector<u32>{0});
    r.laptop.registers[0xA3] = 0x80;
    CHECK(r.run(500).empty());
}

void the_question_for_the_temperature_is_answered() {
    Rig r;
    r.laptop.registers[0xA3] = 7;
    r.laptop.questions = {0x14, 0x63};
    CHECK(r.run(3000).empty());
    CHECK(r.laptop.questions.empty());
    CHECK_EQ(r.laptop.registers[0xE9], 0x3Du);
    CHECK_EQ(r.laptop.firmware.size(), usize{3});
}

void a_reply_left_from_before_is_dropped() {
    Rig r;
    r.laptop.answer(5);
    r.laptop.registers[0xA3] = 7;
    CHECK(r.run(500).empty());
    r.laptop.registers[0xA3] = 4;
    CHECK(r.run(500) == std::vector<u32>{4});
}

void a_controller_that_never_answers_is_given_up() {
    Rig r;
    r.laptop.dead = true;
    r.run(20000);
    CHECK(!r.light.running());
}

void nothing_is_touched_without_such_a_laptop() {
    Laptop laptop;
    PanelLight<Laptop> light;
    light.start(PanelLightMap{});
    u32 level = 0;
    CHECK(!light.tick(laptop, 1, level));
    CHECK(laptop.firmware.empty());
    CHECK(!light.running());
}

}

int main() {
    the_tables_tell_where_everything_is();
    another_machine_is_left_alone();
    a_cut_table_is_refused();
    the_firmware_mode_is_on_for_a_moment();
    only_a_change_of_the_light_is_told();
    the_question_for_the_temperature_is_answered();
    a_reply_left_from_before_is_dropped();
    a_controller_that_never_answers_is_given_up();
    nothing_is_touched_without_such_a_laptop();
    return check::finish("test_panel_light");
}
