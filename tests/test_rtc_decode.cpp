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

#include "check.hpp"
#include "rtc_decode.hpp"

#include <initializer_list>

using namespace hombre;

namespace {

void bcd_24h() {
    const RtcRegisters r{0x45, 0x30, 0x17, 0x18, 0x11, 0x26, 0x20, 0x02};
    CivilTime out{};
    CHECK(rtc_decode(r, out));
    CHECK_EQ(out.year, 2026u);
    CHECK_EQ(out.month, 11u);
    CHECK_EQ(out.day, 18u);
    CHECK_EQ(out.hour, 17u);
    CHECK_EQ(out.minute, 30u);
    CHECK_EQ(out.second, 45u);
}

void binary_24h() {
    const RtcRegisters r{59, 42, 23, 29, 2, 24, 20, 0x06};
    CivilTime out{};
    CHECK(rtc_decode(r, out));
    CHECK_EQ(out.year, 2024u);
    CHECK_EQ(out.month, 2u);
    CHECK_EQ(out.day, 29u);
    CHECK_EQ(out.hour, 23u);
    CHECK_EQ(out.minute, 42u);
    CHECK_EQ(out.second, 59u);
}

void bcd_12h_pm() {
    const RtcRegisters r{0x05, 0x09, 0x85, 0x01, 0x01, 0x26, 0x20, 0x00};
    CivilTime out{};
    CHECK(rtc_decode(r, out));
    CHECK_EQ(out.hour, 17u);
    CHECK_EQ(out.minute, 9u);
    CHECK_EQ(out.second, 5u);

    // 12 PM stays 12.
    const RtcRegisters noon{0x00, 0x00, 0x92, 0x01, 0x01, 0x26, 0x20, 0x00};
    CHECK(rtc_decode(noon, out));
    CHECK_EQ(out.hour, 12u);
}

void twelve_am_is_zero() {
    const RtcRegisters bcd{0x00, 0x00, 0x12, 0x01, 0x01, 0x26, 0x20, 0x00};
    CivilTime out{};
    CHECK(rtc_decode(bcd, out));
    CHECK_EQ(out.hour, 0u);

    const RtcRegisters bin{0, 0, 12, 1, 1, 26, 20, 0x04};
    CHECK(rtc_decode(bin, out));
    CHECK_EQ(out.hour, 0u);
}

void century_zero_is_2000s() {
    const RtcRegisters r{0x00, 0x15, 0x08, 0x07, 0x04, 0x26, 0x00, 0x02};
    CivilTime out{};
    CHECK(rtc_decode(r, out));
    CHECK_EQ(out.year, 2026u);
    CHECK_EQ(out.month, 4u);
    CHECK_EQ(out.day, 7u);
}

void century_ff_falls_back_to_2000s() {
    const RtcRegisters bcd{0x00, 0x15, 0x08, 0x07, 0x04, 0x26, 0xFF, 0x02};
    CivilTime out{};
    CHECK(rtc_decode(bcd, out));
    CHECK_EQ(out.year, 2026u);

    const RtcRegisters bin{0, 15, 8, 7, 4, 26, 0xFF, 0x06};
    CHECK(rtc_decode(bin, out));
    CHECK_EQ(out.year, 2026u);
}

void century_bad_bcd_falls_back() {
    const RtcRegisters bad_bcd{0x00, 0x15, 0x08, 0x07, 0x04, 0x26, 0xA0, 0x02};
    CivilTime out{};
    CHECK(rtc_decode(bad_bcd, out));
    CHECK_EQ(out.year, 2026u);

    const RtcRegisters low{0x00, 0x15, 0x08, 0x07, 0x04, 0x26, 0x18, 0x02};
    CHECK(rtc_decode(low, out));
    CHECK_EQ(out.year, 2026u);

    const RtcRegisters high{0x00, 0x15, 0x08, 0x07, 0x04, 0x26, 0x22, 0x02};
    CHECK(rtc_decode(high, out));
    CHECK_EQ(out.year, 2026u);

    const RtcRegisters c19{0x00, 0x15, 0x08, 0x07, 0x04, 0x26, 0x19, 0x02};
    CHECK(rtc_decode(c19, out));
    CHECK_EQ(out.year, 1926u);

    const RtcRegisters c21{0x00, 0x15, 0x08, 0x07, 0x04, 0x26, 0x21, 0x02};
    CHECK(rtc_decode(c21, out));
    CHECK_EQ(out.year, 2126u);
}

void invalid_bcd_digit_fails() {
    CivilTime out{1, 2, 3, 4, 5, 6};
    const RtcRegisters bad_sec{0x0A, 0x00, 0x12, 0x01, 0x01, 0x26, 0x20, 0x02};
    CHECK(!rtc_decode(bad_sec, out));
    CHECK_EQ(out.year, 1u);

    const RtcRegisters bad_hour{0x00, 0x00, 0x1F, 0x01, 0x01, 0x26, 0x20, 0x02};
    CHECK(!rtc_decode(bad_hour, out));
}

void invalid_month_fails() {
    CivilTime out{};
    const RtcRegisters month_zero{0x00, 0x00, 0x12, 0x01, 0x00, 0x26, 0x20, 0x02};
    CHECK(!rtc_decode(month_zero, out));

    const RtcRegisters month_13{0x00, 0x00, 0x12, 0x01, 0x13, 0x26, 0x20, 0x02};
    CHECK(!rtc_decode(month_13, out));

    const RtcRegisters day_zero{0x00, 0x00, 0x12, 0x00, 0x01, 0x26, 0x20, 0x02};
    CHECK(!rtc_decode(day_zero, out));

    const RtcRegisters hour_24{0x00, 0x00, 0x24, 0x01, 0x01, 0x26, 0x20, 0x02};
    CHECK(!rtc_decode(hour_24, out));

    const RtcRegisters hour_12h_zero{0x00, 0x00, 0x00, 0x01, 0x01, 0x26, 0x20, 0x00};
    CHECK(!rtc_decode(hour_12h_zero, out));

    const RtcRegisters sec_60{60, 0, 12, 1, 1, 26, 20, 0x06};
    CHECK(!rtc_decode(sec_60, out));
}

// A time encoded in each format reads back as itself, and a register that
// held no century keeps what it held.
void encoded_times_read_back() {
    const CivilTime times[] = {{2026, 12, 25, 0, 0, 0},    {2026, 12, 25, 11, 59, 59},
                               {2024, 2, 29, 12, 0, 1},    {2031, 5, 17, 23, 20, 30},
                               {1999, 12, 31, 13, 45, 10}};
    for (const u8 status_b : {u8{0x00}, u8{0x02}, u8{0x04}, u8{0x06}}) {
        for (const CivilTime& time : times) {
            const u8 century = (status_b & 0x04) != 0 ? 20 : 0x20;
            const RtcRegisters now{0, 0, 0, 1, 1, 7, century, status_b};
            RtcRegisters raw{};
            CivilTime back{};
            CHECK(rtc_encode(time, now, raw));
            CHECK_EQ(raw.status_b, status_b);
            CHECK(rtc_decode(raw, back));
            CHECK_EQ(back.year, time.year);
            CHECK_EQ(back.month, time.month);
            CHECK_EQ(back.day, time.day);
            CHECK_EQ(back.hour, time.hour);
            CHECK_EQ(back.minute, time.minute);
            CHECK_EQ(back.second, time.second);
        }
    }
    RtcRegisters raw{};
    const RtcRegisters other{0, 0, 0, 1, 1, 7, 0x5A, 0x02};
    CHECK(rtc_encode(times[0], other, raw));
    CHECK_EQ(raw.century, 0x5Au);
    CHECK(!rtc_encode(CivilTime{2200, 1, 1, 0, 0, 0}, other, raw));
}

}  // namespace

int main() {
    encoded_times_read_back();
    bcd_24h();
    binary_24h();
    bcd_12h_pm();
    twelve_am_is_zero();
    century_zero_is_2000s();
    century_ff_falls_back_to_2000s();
    century_bad_bcd_falls_back();
    invalid_bcd_digit_fails();
    invalid_month_fails();
    return check::finish("test_rtc_decode");
}
