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

#include "types.hpp"

namespace hombre {

// One line of text that leaves a serial port a part at a time, its newline
// after it. The text stays the caller's, unchanged until the line is out.
//
// Port is the port's own: room() tells how many bytes it takes now, none
// unless its transmitter is empty, put(c) hands it one of them without looking
// again, send(c) waits for room and sends, and spent() tells whether the time
// of a part is used up.
class LineDrain {
public:
    bool active() const { return next_ != nullptr; }

    void start(const char* line) { next_ = line; }

    // Sends the next part without waiting: as many bytes as the port has room
    // for, fewer once the time is used up. True while some of the line is left.
    template <typename Port>
    bool part(Port& port) {
        if (!active()) {
            return false;
        }
        for (u32 room = port.room(); room != 0 && active(); --room) {
            port.put(take());
            if (port.spent()) {
                break;
            }
        }
        return active();
    }

    // The rest of the line, waited for.
    template <typename Port>
    void finish(Port& port) {
        while (active()) {
            port.send(take());
        }
    }

    // One turn of another writer that has the character c to send: the next
    // byte of the line, or c once none is left. Without waiting, so nothing
    // while the port has no room. True once c is out.
    template <typename Port>
    bool turn(Port& port, char c) {
        if (port.room() == 0) {
            return false;
        }
        const bool own = !active();
        port.put(own ? c : take());
        return own;
    }

private:
    // The next byte, counted as gone before it is handed out: a CPU stopped
    // while the byte leaves has it sent once, not again by whoever takes the
    // port over.
    char take() {
        if (*next_ != '\0') {
            return *next_++;
        }
        next_ = nullptr;
        return '\n';
    }

    const char* next_ = nullptr;
};

}
