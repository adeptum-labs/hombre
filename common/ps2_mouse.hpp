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

// Decodes the packets of a PS/2 mouse in stream mode into the 4-byte
// reports of a USB boot mouse with a wheel: the buttons in byte 0 (left,
// right and middle in bits 0 to 2), then the signed X, Y and wheel counts.
// Y grows downwards and the wheel away from the user in the report, the
// other ways round on the wire.
//
// A standard mouse sends three bytes: the buttons with the sign and
// overflow bits of both counts, always with bit 3 set, then the low eight
// bits of X and Y. An IntelliMouse (device id 3) adds a fourth byte, the
// wheel. The counts are nine bits wide, so one packet can move more than
// one report holds: it then comes out as several reports, each within a
// signed byte, with the buttons repeated.
class Ps2MouseDecoder {
public:
    // Four bytes per packet, as a mouse of device id 3 sends.
    void set_wheel(bool wheel) {
        wheel_ = wheel;
        reset();
    }

    // Takes one byte of the mouse. Returns true when it completed a packet:
    // reports are then waiting, which next gives, all of them before the
    // next packet is fed, or the buttons of the first are lost. A first byte without bit 3
    // cannot start a packet and is skipped, so a byte lost on the way costs
    // one packet and not the sync of all that follow.
    bool feed(u8 byte);

    // Gives the next waiting report. False when none is left.
    bool next(u8 report[4]);

    // Whether next has a report to give.
    bool pending() const { return dx_ != 0 || dy_ != 0 || wheel_count_ != 0 || fresh_; }

    // Forgets a half-read packet and the reports waiting.
    void reset() {
        have_ = 0;
        dx_ = 0;
        dy_ = 0;
        wheel_count_ = 0;
        fresh_ = false;
    }

private:
    static i32 clamp8(i32 value) { return value < -128 ? -128 : value > 127 ? 127 : value; }

    bool wheel_ = false;
    u8 packet_[4] = {};
    u32 have_ = 0;
    u8 buttons_ = 0;
    // The counts still to report, in the report's directions.
    i32 dx_ = 0;
    i32 dy_ = 0;
    i32 wheel_count_ = 0;
    // A packet with no movement still reports its buttons once.
    bool fresh_ = false;
};

inline bool Ps2MouseDecoder::feed(u8 byte) {
    if (have_ == 0 && (byte & 0x08) == 0) {
        return false;
    }
    packet_[have_++] = byte;
    if (have_ < (wheel_ ? 4u : 3u)) {
        return false;
    }
    have_ = 0;
    // The packet's counts join what has not been reported yet.
    const u8 flags = packet_[0];
    i32 dx = packet_[1];
    i32 dy = packet_[2];
    if ((flags & 0x10) != 0) {
        dx -= 256;
    }
    if ((flags & 0x20) != 0) {
        dy -= 256;
    }
    // An overflowing count says no more than its direction.
    if ((flags & 0x40) != 0) {
        dx = (flags & 0x10) != 0 ? -256 : 255;
    }
    if ((flags & 0x80) != 0) {
        dy = (flags & 0x20) != 0 ? -256 : 255;
    }
    buttons_ = static_cast<u8>(flags & 7u);
    dx_ += dx;
    dy_ -= dy;
    if (wheel_) {
        wheel_count_ -= static_cast<i32>(static_cast<i8>(packet_[3]));
    }
    fresh_ = true;
    return true;
}

inline bool Ps2MouseDecoder::next(u8 report[4]) {
    if (!pending()) {
        return false;
    }
    const i32 x = clamp8(dx_);
    const i32 y = clamp8(dy_);
    const i32 z = clamp8(wheel_count_);
    dx_ -= x;
    dy_ -= y;
    wheel_count_ -= z;
    fresh_ = false;
    report[0] = buttons_;
    report[1] = static_cast<u8>(x);
    report[2] = static_cast<u8>(y);
    report[3] = static_cast<u8>(z);
    return true;
}

}
