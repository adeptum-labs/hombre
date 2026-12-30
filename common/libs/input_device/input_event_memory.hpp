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
#include "input_device.hpp"

// Writing an InputEvent into guest memory, as the fields of struct
// InputEvent have them. The devices that hand events to a program share it.

namespace hombre {

// Writes the event at `at`, with the timestamp (secs, micro) and the address
// of the event that follows it in `next`, 0 for the last one.
inline void write_input_event(native::Bus& b, u32 at, const InputEventData& e, u32 secs,
                              u32 micro, u32 next) {
    b.w32(at + ndk::ie_NextEvent, next);
    b.w8(at + ndk::ie_Class, e.ie_class);
    b.w8(at + ndk::ie_SubClass, e.subclass);
    b.w16(at + ndk::ie_Code, e.code);
    b.w16(at + ndk::ie_Qualifier, e.qualifier);
    b.w16(at + ndk::ie_X, static_cast<u16>(e.x));
    b.w16(at + ndk::ie_Y, static_cast<u16>(e.y));
    b.w32(at + ndk::ie_TimeStamp, secs);
    b.w32(at + ndk::ie_TimeStamp + 4, micro);
}

}  // namespace hombre