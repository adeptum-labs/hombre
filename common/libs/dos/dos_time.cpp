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

#include "dos_internal.hpp"

#include "../con_handler.hpp"

namespace hombre {

using namespace dos_detail;

// --- time ----------------------------------------------------------------

DosStamp DosOps::current_stamp(const Dos& d) {
    if (d.now_ticks_ == nullptr) {
        return DosStamp{0u, 0u, 0u};
    }
    const u64 total = d.now_ticks_();
    constexpr u64 kTicksPerMin = detail::kTicksPerMinute;
    constexpr u64 kTicksPerDay = static_cast<u64>(detail::kMinutesPerDay) * kTicksPerMin;
    const u32 days = static_cast<u32>(total / kTicksPerDay);
    const u64 rem = total % kTicksPerDay;
    const u32 minutes = static_cast<u32>(rem / kTicksPerMin);
    const u32 ticks = static_cast<u32>(rem % kTicksPerMin);
    return DosStamp{days, minutes, ticks};
}

void DosOps::date_stamp(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 ds = m.cpu.d[1];
    const DosStamp s = current_stamp(d);
    b.w32(ds + ds_Days, s.days);
    b.w32(ds + ds_Minute, s.minutes);
    b.w32(ds + ds_Tick, s.ticks);
    native::set_result(m, ds);
}

// Returns < 0 if date1 is later than date2, 0 if equal, > 0 if earlier.
void DosOps::compare_dates(void*, Machine& m) {
    Bus b(m);
    const u32 a1 = m.cpu.d[1];
    const u32 a2 = m.cpu.d[2];
    const i64 d1 = static_cast<i32>(b.r32(a1 + ds_Days));
    const i64 m1 = static_cast<i32>(b.r32(a1 + ds_Minute));
    const i64 t1 = static_cast<i32>(b.r32(a1 + ds_Tick));
    const i64 d2 = static_cast<i32>(b.r32(a2 + ds_Days));
    const i64 m2 = static_cast<i32>(b.r32(a2 + ds_Minute));
    const i64 t2 = static_cast<i32>(b.r32(a2 + ds_Tick));
    if (!b.ok()) {
        return;
    }
    i32 cmp = 0;
    if (d1 != d2) {
        cmp = d1 < d2 ? 1 : -1;
    } else if (m1 != m2) {
        cmp = m1 < m2 ? 1 : -1;
    } else if (t1 != t2) {
        cmp = t1 < t2 ? 1 : -1;
    }
    native::set_result(m, static_cast<u32>(cmp));
}

void DosOps::date_to_str(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 dt = m.cpu.d[1];
    if (dt == 0) {
        native::set_result(m, DOSFALSE);
        return;
    }
    const DosStamp stamp{
        b.r32(dt + dat_Stamp + ds_Days),
        b.r32(dt + dat_Stamp + ds_Minute),
        b.r32(dt + dat_Stamp + ds_Tick),
    };
    const u8 format = static_cast<u8>(b.r8(dt + dat_Format));
    const u8 flags = static_cast<u8>(b.r8(dt + dat_Flags));
    const u32 str_day = b.r32(dt + dat_StrDay);
    const u32 str_date = b.r32(dt + dat_StrDate);
    const u32 str_time = b.r32(dt + dat_StrTime);
    if (!b.ok()) {
        return;
    }
    char day_buf[LEN_DATSTRING]{};
    char date_buf[LEN_DATSTRING]{};
    char time_buf[LEN_DATSTRING]{};
    const u32 today = current_stamp(d).days;
    const u32 ok = dos_format_date(
        stamp, format, flags, today,
        str_date != 0 ? date_buf : nullptr, str_date != 0 ? LEN_DATSTRING : 0u,
        str_day != 0 ? day_buf : nullptr, str_day != 0 ? LEN_DATSTRING : 0u,
        str_time != 0 ? time_buf : nullptr, str_time != 0 ? LEN_DATSTRING : 0u);
    if (ok == 0u) {
        native::set_result(m, DOSFALSE);
        return;
    }
    if (str_day != 0) {
        put_string(b, str_day, day_buf);
    }
    if (str_date != 0) {
        put_string(b, str_date, date_buf);
    }
    if (str_time != 0) {
        put_string(b, str_time, time_buf);
    }
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

void DosOps::str_to_date(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 dt = m.cpu.d[1];
    if (dt == 0) {
        native::set_result(m, DOSFALSE);
        return;
    }
    DosStamp stamp{
        b.r32(dt + dat_Stamp + ds_Days),
        b.r32(dt + dat_Stamp + ds_Minute),
        b.r32(dt + dat_Stamp + ds_Tick),
    };
    const u8 format = static_cast<u8>(b.r8(dt + dat_Format));
    const u32 str_day = b.r32(dt + dat_StrDay);
    const u32 str_date = b.r32(dt + dat_StrDate);
    const u32 str_time = b.r32(dt + dat_StrTime);
    if (!b.ok()) {
        return;
    }
    char day_buf[LEN_DATSTRING]{};
    char date_buf[LEN_DATSTRING]{};
    char time_buf[LEN_DATSTRING]{};
    if (str_day != 0) {
        b.string(str_day, day_buf, LEN_DATSTRING);
        if (!b.ok()) {
            return;
        }
    }
    if (str_date != 0 && !b.string(str_date, date_buf, LEN_DATSTRING)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    if (str_time != 0 && !b.string(str_time, time_buf, LEN_DATSTRING)) {
        if (b.ok()) {
            native::set_result(m, DOSFALSE);
        }
        return;
    }
    const u32 today = current_stamp(d).days;
    const u8 flags = static_cast<u8>(b.r8(dt + dat_Flags));
    if (!b.ok()) {
        return;
    }
    if (!dos_parse_date(str_date != 0 ? date_buf : nullptr,
                        str_time != 0 ? time_buf : nullptr, format, today, stamp, flags)) {
        native::set_result(m, DOSFALSE);
        return;
    }
    b.w32(dt + dat_Stamp + ds_Days, stamp.days);
    b.w32(dt + dat_Stamp + ds_Minute, stamp.minutes);
    b.w32(dt + dat_Stamp + ds_Tick, stamp.ticks);
    if (b.ok()) {
        native::set_result(m, DOSTRUE);
    }
}

// Blocks the calling task for d1 ticks (1/50 s each) and returns 0.
void DosOps::delay(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    const i32 ticks = static_cast<i32>(m.cpu.d[1]);
    if (ticks > 0 && d.exec_ != nullptr) {
        d.exec_->sleep_us(static_cast<u64>(ticks) * 20000ull);
    }
    native::set_result(m, 0);
}

// Reports whether the stream has a byte ready or becomes ready within the
// timeout (microseconds).
void DosOps::wait_for_char(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 fh = m.cpu.d[1];
    const u32 timeout = m.cpu.d[2];
    const i64 slot = handle_slot(d, fh);
    if (slot < 0) {
        fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
        return;
    }
    const Dos::FileSlot& f = d.files_[slot];
    if (f.stream == Dos::Stream::Con) {
        const bool ready = f.has_unget || d.con_->wait_char(f.con_port, timeout);
        native::set_result(m, ready ? DOSTRUE : DOSFALSE);
        return;
    }
    if (f.stream == Dos::Stream::Console) {
        if (available_bytes(d, f) > 0) {
            native::set_result(m, DOSTRUE);
            return;
        }
        const Dos::ConsoleBinding& c = d.consoles_[f.console];
        if (c.ready != nullptr && c.ready(c.read_ctx, timeout)) {
            native::set_result(m, DOSTRUE);
            return;
        }
    }
    native::set_result(m, DOSFALSE);
}

}
