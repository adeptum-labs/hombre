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

#include "../common/rtc_decode.hpp"

namespace hombre {

// Reads the PC CMOS real-time clock into out. The kernel reads the clock once
// at boot and advances it with the TSC clock. Returns false if the RTC stays
// busy updating, consecutive reads do not agree, or decoding fails.
bool rtc_read(CivilTime& out);

// Sets the PC CMOS real-time clock. False if the clock cannot show the year.
bool rtc_write(const CivilTime& time);

}  // namespace hombre
