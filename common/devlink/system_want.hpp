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

#include "../types.hpp"

namespace hombre::devlink {

// How long a request for the system lives without being asked again. A PC
// asks again every second while it waits, so this is above that and one
// round trip.
inline constexpr u64 kSystemWantMs = 2500;

// A paired PC asked, before the DevLink task ran, for something that needs
// dos. The sad disk then starts the system without a disk. The request
// belongs to the connection that made it and lives only while that
// connection is open and keeps asking: a request that was given up on, or
// that came while the System screen was open, never starts anything later.
// All calls come from the tick; the sad disk reads a copy of wanted().
class SystemWant {
public:
    enum class Ask : u8 {
        Covered,  // the System screen is open: nothing is kept
        First,    // kept, and this connection had not asked before
        Again,    // kept, or its time renewed
    };

    Ask ask(u32 connection, u64 now_ms, bool covered) {
        if (covered) {
            wanted_ = false;
            return Ask::Covered;
        }
        wanted_ = true;
        connection_ = connection;
        until_ms_ = now_ms + kSystemWantMs;
        if (logged_ == connection) {
            return Ask::Again;
        }
        logged_ = connection;
        return Ask::First;
    }

    // The connection ended.
    void released(u32 connection) {
        if (wanted_ && connection_ == connection) {
            wanted_ = false;
        }
    }

    void expire(u64 now_ms) {
        if (wanted_ && now_ms >= until_ms_) {
            wanted_ = false;
        }
    }

    // Drops the request whoever made it.
    void clear() { wanted_ = false; }

    bool wanted() const { return wanted_; }

private:
    bool wanted_ = false;
    u32 connection_ = 0;
    u64 until_ms_ = 0;
    u32 logged_ = 0;
};

}
