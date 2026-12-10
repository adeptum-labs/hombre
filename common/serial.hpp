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

#include "format.hpp"
#include "port_io.hpp"
#include "spin_lock.hpp"
#include "types.hpp"

namespace hombre::serial {

constexpr u16 com1 = 0x3F8;
constexpr u8 line_status_transmit_empty = 0x20;

// Receives every character written to the port, when set.
inline void (*mirror)(char) = nullptr;

// Receives the characters of each line an interrupt writes, which the
// mirror does not get, when set. It only records them and never waits.
inline void (*record)(char) = nullptr;

// A line has been started and not ended, so an interrupt that writes now
// would break into it.
inline volatile bool mid_line = false;

inline void init() {
    outb(com1 + 1, 0x00);  // no interrupts
    outb(com1 + 3, 0x80);  // unlock the baud rate divisor
    outb(com1 + 0, 0x01);  // divisor 1: 115200 baud
    outb(com1 + 1, 0x00);
    outb(com1 + 3, 0x03);  // 8 data bits, no parity, 1 stop bit
    outb(com1 + 2, 0xC7);  // enable and clear the FIFOs
    outb(com1 + 4, 0x0B);  // DTR, RTS and OUT2
}

// Set once the port stayed busy for kSendTries looks: a machine without one
// may read so, and what is written after that is not sent.
inline volatile bool port_dead = false;
constexpr u32 kSendTries = 1u << 20;

inline void send(char c) {
    if (port_dead) {
        return;
    }
    for (u32 tries = 0; !(inb(com1 + 5) & line_status_transmit_empty); ++tries) {
        if (tries == kSendTries) {
            port_dead = true;
            return;
        }
    }
    outb(com1, static_cast<u8>(c));
}

// Held, with interrupts off, around each character with its mid_line mark, and
// around a whole line from an interrupt, so that such a line stays whole
// whatever the other CPUs write.
inline constinit IrqSpinLock<> lock;

// A CPU may write before it knows its own number, so the lock records none.
constexpr u32 lock_owner = 0;

// A whole line from an interrupt, which only the port and the record get:
// the mirror draws on the screen. False, with nothing written, while a line is unfinished or
// another CPU writes: an interrupt does not wait.
inline bool write_line_from_interrupt(const char* line) {
    u64 saved = 0;
    if (!lock.try_lock(lock_owner, saved)) {
        return false;
    }
    const bool between_lines = !mid_line;
    if (between_lines) {
        for (; *line; ++line) {
            send(*line);
            if (record != nullptr) {
                record(*line);
            }
        }
        send('\n');
        if (record != nullptr) {
            record('\n');
        }
    }
    lock.unlock(saved);
    return between_lines;
}

inline void write_char(char c) {
    // A caller with interrupts off may be an interrupt handler, which does not
    // wait: it tries once and writes either way, as a line broken into is
    // better than one lost.
    u64 saved = 0;
    bool locked = true;
    if (CpuInterrupts::enabled()) {
        saved = lock.lock(lock_owner);
    } else {
        locked = lock.try_lock(lock_owner, saved);
    }
    // Marked before the first character leaves, and unmarked after the last.
    if (c != '\n') {
        mid_line = true;
    }
    send(c);
    if (c == '\n') {
        mid_line = false;
    }
    if (locked) {
        lock.unlock(saved);
    }
    if (mirror != nullptr) {
        mirror(c);
    }
}

// For a CPU that has stopped the others, or is about to reset the machine:
// frees the port whoever held it and ends a line that was cut off.
inline void take_over() {
    lock.break_lock();
    if (mid_line) {
        send('\n');
        mid_line = false;
        if (mirror != nullptr) {
            mirror('\n');
        }
    }
}

inline void write(const char* text) {
    for (; *text; ++text) {
        write_char(*text);
    }
}

// Both writers print through format_u64: lowercase hex without padding and
// without a "0x" prefix (callers print any prefix), or plain decimal.
inline void write_number(u64 value, unsigned base) {
    char text[21];  // 20 decimal digits for u64 max, plus the terminator
    if (format_u64(text, sizeof(text), value, base) != 0) {
        write(text);
    }
}

inline void write_hex(u64 value) {
    write_number(value, 16);
}

inline void write_dec(u64 value) {
    write_number(value, 10);
}

}
