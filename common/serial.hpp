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
#include "line_drain.hpp"
#include "port_io.hpp"
#include "spin_lock.hpp"
#include "types.hpp"

namespace hombre::serial {

constexpr u16 com1 = 0x3F8;
constexpr u8 line_status_transmit_empty = 0x20;

// Shows every character written to the port but those of the lines interrupts
// write, when set. Called without the lock: it may draw on the screen.
inline void (*mirror)(char) = nullptr;

// Receives every character in the order the port gets them, when set. Called
// with the lock held: it only records them and never waits.
inline void (*record)(char) = nullptr;

// A line has been started and not ended, so an interrupt that writes now
// would break into it.
inline volatile bool mid_line = false;

// How many bytes the port takes once its transmitter is empty: 16 with the
// FIFO of a 16550A, one until init finds that FIFO.
inline u32 transmit_room = 1;

inline void init() {
    outb(com1 + 1, 0x00);  // no interrupts
    outb(com1 + 3, 0x80);  // unlock the baud rate divisor
    outb(com1 + 0, 0x01);  // divisor 1: 115200 baud
    outb(com1 + 1, 0x00);
    outb(com1 + 3, 0x03);  // 8 data bits, no parity, 1 stop bit
    outb(com1 + 2, 0xC7);  // enable and clear the FIFOs
    outb(com1 + 4, 0x0B);  // DTR, RTS and OUT2
    // Both bits read set only where the FIFOs work.
    constexpr u8 kFifosOn = 0xC0;
    transmit_room = (inb(com1 + 2) & kFifosOn) == kFifosOn ? 16 : 1;
}

// Set once the port stayed busy for kSendTries looks: a machine without one
// may read so. What is written after that is not sent, until the port is seen
// ready again. A look takes a microsecond or more, and a full FIFO empties in
// one and a half milliseconds.
inline volatile bool port_dead = false;
constexpr u32 kSendTries = 1u << 17;

inline bool port_ready() {
    const bool ready = (inb(com1 + 5) & line_status_transmit_empty) != 0;
    if (ready) {
        port_dead = false;
    }
    return ready;
}

inline void send(char c) {
    if (record != nullptr) {
        record(c);
    }
    for (u32 tries = 0; !port_ready(); ++tries) {
        if (port_dead || tries == kSendTries) {
            port_dead = true;
            return;
        }
    }
    outb(com1, static_cast<u8>(c));
}

// Held, with interrupts off, around each character with its mid_line mark,
// around a whole line from an interrupt and around each part of a line that
// drains, so that such lines stay whole whatever the other CPUs write.
inline constinit IrqSpinLock<> lock;

// A CPU may write before it knows its own number, so the lock records none.
constexpr u32 lock_owner = 0;

// The line from an interrupt that leaves a part at a time, under the lock. Any
// other writer sends the rest of it before writing anything of its own.
inline constinit LineDrain drain;

// The port as the draining line uses it. Spent tells whether the time of a
// part is used up.
template <typename Spent>
struct DrainPort {
    Spent spent;

    u32 room() const {
        return port_ready() || port_dead ? transmit_room : 0;
    }

    void put(char c) const {
        if (record != nullptr) {
            record(c);
        }
        if (!port_dead) {
            outb(com1, static_cast<u8>(c));
        }
    }

    void send(char c) const { serial::send(c); }
};

// Called with the lock held, or with the port taken over.
inline void finish_drain() {
    const auto unbounded = [] { return false; };
    DrainPort<decltype(unbounded)> port{unbounded};
    drain.finish(port);
}

// Starts a line from an interrupt that drain_line then sends; the text must
// stay as it is until drain_line answers false. False, with nothing started,
// while a line is unfinished or drains, or another CPU writes.
inline bool start_line(const char* line) {
    u64 saved = 0;
    if (!lock.try_lock(lock_owner, saved)) {
        return false;
    }
    const bool free = !mid_line && !drain.active();
    if (free) {
        drain.start(line);
    }
    lock.unlock(saved);
    return free;
}

// Sends the next part of the line start_line took, without waiting for the port
// or the lock. False once none is left, whoever sent the rest.
template <typename Spent>
inline bool drain_line(Spent spent) {
    u64 saved = 0;
    if (!lock.try_lock(lock_owner, saved)) {
        return true;
    }
    // A writer that could not take the lock may be in the middle of a line.
    if (!mid_line) {
        DrainPort<Spent> port{spent};
        drain.part(port);
    }
    const bool more = drain.active();
    lock.unlock(saved);
    return more;
}

// A whole line and its newline, to the port and the record, after the draining
// line. Called with the lock held.
inline void put_line(const char* line) {
    finish_drain();
    for (; *line; ++line) {
        send(*line);
    }
    send('\n');
}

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
        put_line(line);
    }
    lock.unlock(saved);
    return between_lines;
}

// A whole line from a CPU about to restart the machine, which may be in an
// interrupt: it waits for another CPU's write, whose holder has interrupts off
// and so is not what this CPU interrupted, and ends an unfinished line, whose
// writer may never run again.
inline void write_line_before_restart(const char* line) {
    const u64 saved = lock.lock(lock_owner);
    if (mid_line) {
        send('\n');
        mid_line = false;
    }
    put_line(line);
    lock.unlock(saved);
}

// Waits for the port with interrupts on: they are off only while one byte,
// of the draining line or c itself, is handed to a port that has room.
inline void write_char_waiting(char c) {
    const auto unbounded = [] { return false; };
    DrainPort<decltype(unbounded)> port{unbounded};
    for (u32 tries = 0;; ++tries) {
        const u64 saved = lock.lock(lock_owner);
        if (tries >= kSendTries) {
            port_dead = true;
        }
        // Marked before the first character leaves, and unmarked after the
        // last.
        if (!drain.active() && c != '\n') {
            mid_line = true;
        }
        const bool out = drain.turn(port, c);
        if (out && c == '\n') {
            mid_line = false;
        }
        lock.unlock(saved);
        if (out) {
            return;
        }
        CpuInterrupts::wait();
    }
}

// For a caller with interrupts off, which may be an interrupt handler and so
// does not wait for the lock: it tries once and writes either way, as a line
// broken into is better than one lost.
inline void write_char_at_once(char c) {
    u64 saved = 0;
    const bool locked = lock.try_lock(lock_owner, saved);
    // Without the lock the draining line is left to its holder, and broken
    // into like any other.
    if (locked) {
        finish_drain();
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
}

inline void write_char(char c) {
    if (CpuInterrupts::enabled()) {
        write_char_waiting(c);
    } else {
        write_char_at_once(c);
    }
    if (mirror != nullptr) {
        mirror(c);
    }
}

// For a CPU that has stopped the others, or is about to reset the machine:
// frees the port whoever held it, sends the rest of a draining line and ends a
// line that was cut off.
inline void take_over() {
    lock.break_lock();
    finish_drain();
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
