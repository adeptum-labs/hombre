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
#include "line_drain.hpp"

#include <string>

using namespace hombre;

namespace {

// A serial port with a transmit FIFO. A byte costs byte_us of the processor's
// time, and what a part may take of it is budget_us, 0 for no bound.
struct FakePort {
    u32 room() {
        ++looks;
        used_us = 0;
        return empty ? fifo : 0;
    }
    void put(char c) { out += c; used_us += byte_us; ++in_part; }
    void send(char c) { out += c; }
    bool spent() const { return budget_us != 0 && used_us >= budget_us; }

    // One part, answering whether more of the line is left.
    bool part(LineDrain& drain) {
        in_part = 0;
        return drain.part(*this);
    }

    bool empty = true;
    u32 fifo = 16;
    u32 byte_us = 0;
    u32 budget_us = 0;
    u32 used_us = 0;
    u32 looks = 0;
    u32 in_part = 0;
    std::string out;
};

const char* const kLine = "chipset: 50 frames drawn, 1 beam wakes late by 2 us";

void a_port_that_is_never_ready_gets_nothing() {
    LineDrain drain;
    FakePort port;
    port.empty = false;
    drain.start(kLine);
    for (u32 i = 0; i < 1000; ++i) {
        CHECK(port.part(drain));
    }
    CHECK(port.out.empty());
    CHECK_EQ(port.looks, 1000u);  // one look a part, and no wait
}

void a_slow_port_gets_a_byte_a_part() {
    LineDrain drain;
    FakePort port;
    port.byte_us = 55;
    port.budget_us = 32;
    drain.start(kLine);
    u32 parts = 1;
    while (port.part(drain)) {
        CHECK_EQ(port.in_part, 1u);
        ++parts;
    }
    CHECK(port.out == std::string(kLine) + "\n");
    CHECK_EQ(parts, port.out.size());
    CHECK(!drain.active());
}

void a_fast_port_gets_a_fifo_a_part() {
    LineDrain drain;
    FakePort port;
    drain.start(kLine);
    CHECK(port.part(drain));
    CHECK_EQ(port.in_part, port.fifo);
    while (port.part(drain)) {
        CHECK(port.in_part <= port.fifo);
    }
    CHECK(port.out == std::string(kLine) + "\n");
}

void a_port_without_a_fifo_gets_a_byte_a_look() {
    LineDrain drain;
    FakePort port;
    port.fifo = 1;
    drain.start(kLine);
    while (port.part(drain)) {
        CHECK_EQ(port.in_part, 1u);
    }
    CHECK(port.out == std::string(kLine) + "\n");
    CHECK_EQ(port.looks, port.out.size());
}

void a_part_ends_once_its_time_is_used() {
    LineDrain drain;
    FakePort port;
    port.byte_us = 10;
    port.budget_us = 32;
    drain.start(kLine);
    CHECK(port.part(drain));
    CHECK_EQ(port.in_part, 4u);
}

void another_writer_gets_the_rest_of_the_line_out_first() {
    LineDrain drain;
    FakePort port;
    port.byte_us = 55;
    port.budget_us = 32;
    drain.start(kLine);
    CHECK(port.part(drain));
    CHECK(port.part(drain));
    drain.finish(port);
    port.send('X');
    CHECK(port.out == std::string(kLine) + "\nX");
}

void a_line_another_writer_finished_is_not_sent_again() {
    LineDrain drain;
    FakePort port;
    drain.start(kLine);
    CHECK(port.part(drain));
    drain.finish(port);
    CHECK(!drain.active());
    CHECK(!port.part(drain));
    drain.finish(port);
    CHECK(port.out == std::string(kLine) + "\n");
}

void an_empty_line_is_its_newline() {
    LineDrain drain;
    FakePort port;
    drain.start("");
    CHECK(drain.active());
    CHECK(!port.part(drain));
    CHECK(port.out == "\n");
}

// Another writer's character, a turn at a time: a turn never waits for the port
// and sends one byte at the most, so the lock is let go between them.
void another_writer_takes_turns_behind_the_line() {
    LineDrain drain;
    FakePort port;
    drain.start("tick");
    port.in_part = 0;
    CHECK(!drain.turn(port, 'x'));
    CHECK_EQ(port.in_part, 1u);
    CHECK(port.out == "t");
    port.empty = false;
    for (u32 i = 0; i < 100; ++i) {
        CHECK(!drain.turn(port, 'x'));
    }
    CHECK(port.out == "t");
    port.empty = true;
    u32 turns = 0;
    while (!drain.turn(port, 'x')) {
        ++turns;
    }
    CHECK_EQ(turns, 4u);
    CHECK(port.out == "tick\nx");
}

void a_turn_with_no_line_is_the_character() {
    LineDrain drain;
    FakePort port;
    CHECK(drain.turn(port, 'x'));
    CHECK(port.out == "x");
}

}  // namespace

int main() {
    another_writer_takes_turns_behind_the_line();
    a_turn_with_no_line_is_the_character();
    a_port_that_is_never_ready_gets_nothing();
    a_slow_port_gets_a_byte_a_part();
    a_fast_port_gets_a_fifo_a_part();
    a_port_without_a_fifo_gets_a_byte_a_look();
    a_part_ends_once_its_time_is_used();
    another_writer_gets_the_rest_of_the_line_out_first();
    a_line_another_writer_finished_is_not_sent_again();
    an_empty_line_is_its_newline();
    return check::finish("test_line_drain");
}
