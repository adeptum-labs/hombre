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

#include "../native.hpp"
#include "../../types.hpp"
#include "../exec/exec.hpp"
#include "input_device.hpp"

// Writing InputEvents into the buffer of a program's read, which the devices
// that hand events to a program share.

namespace hombre {

// Fills the buffer of the read at request with as many whole events as it
// holds, linked by ie_NextEvent, and sets io_Actual and io_Error. next(e, secs)
// gives the event to write and its ie_TimeStamp's seconds, and returns false
// when there are no more.
template <typename Next>
void fill_input_events(native::Bus& b, u32 request, Next next) {
    u32 room = b.r32(request + ndk::io_Length) / ndk::ie_SIZEOF;
    const u32 data = b.r32(request + ndk::io_Data);
    u32 actual = 0;
    InputEventData e{};
    u32 secs = 0;
    for (; b.ok() && room != 0 && next(e, secs); --room) {
        const u32 at = data + actual;
        if (actual != 0) {
            b.w32(at - ndk::ie_SIZEOF + ndk::ie_NextEvent, at);
        }
        b.w32(at + ndk::ie_NextEvent, 0);
        b.w8(at + ndk::ie_Class, e.ie_class);
        b.w8(at + ndk::ie_SubClass, e.subclass);
        b.w16(at + ndk::ie_Code, e.code);
        b.w16(at + ndk::ie_Qualifier, e.qualifier);
        b.w16(at + ndk::ie_X, static_cast<u16>(e.x));
        b.w16(at + ndk::ie_Y, static_cast<u16>(e.y));
        b.w32(at + ndk::ie_TimeStamp, secs);
        b.w32(at + ndk::ie_TimeStamp + 4, 0);
        actual += ndk::ie_SIZEOF;
    }
    b.w32(request + ndk::io_Actual, actual);
    b.w8(request + ndk::io_Error, 0);
}

}
