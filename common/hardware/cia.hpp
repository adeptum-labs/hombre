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

// One 8520: the two timers, the serial and interrupt registers, and the
// 24-bit time of day counter. CIA-A's counter ticks once a video frame and
// CIA-B's once a horizontal line, so they run at 50 Hz and 15625 Hz. The
// counter is read and written through registers 8, 9 and 10, and the CRB
// alarm bit decides whether a write reaches the counter or the alarm.

namespace hombre {

enum class CiaId { A, B };

class Cia {
public:
    void reset(CiaId id);
    u8 read(u32 reg, u64 now_us);
    void write(u32 reg, u8 value, u64 now_us);

private:
    u32 rate_count(u64 now_us);
    u32 live_tod(u64 now_us);
    u8 read_tod(u32 reg, u64 now_us);
    void write_tod(u32 reg, u8 value, u64 now_us);

    u8 is_a_;
    u8 shadow_[16];
    u32 tod_offset_;
    u8 tod_stopped_;
    u32 tod_stopped_value_;
    u8 tod_latched_;
    u32 tod_latched_value_;
    u8 alarm_[3];
};

}
