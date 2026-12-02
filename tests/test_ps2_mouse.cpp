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
#include "hid_mouse.hpp"
#include "ps2_mouse.hpp"

using namespace hombre;

namespace {

struct Mouse {
    Ps2MouseDecoder decoder;
    u8 report[4] = {};

    // Feeds a packet and returns the reports it gave; report is the last.
    u32 feed(const u8* bytes, usize count) {
        bool complete = false;
        for (usize i = 0; i < count; ++i) {
            complete = decoder.feed(bytes[i]);
        }
        u32 reports = 0;
        if (complete) {
            while (decoder.next(report)) {
                ++reports;
            }
        }
        return reports;
    }
};

void a_three_byte_packet_gives_buttons_and_counts() {
    Mouse m;
    const u8 packet[] = {0x09, 5, 3};
    CHECK_EQ(m.feed(packet, sizeof packet), 1u);
    CHECK_EQ(m.report[0], kMouseLeft);
    CHECK_EQ(static_cast<i8>(m.report[1]), 5);
    // Up is positive on the wire and down in the report.
    CHECK_EQ(static_cast<i8>(m.report[2]), -3);
    CHECK_EQ(m.report[3], 0);
}

void the_report_decodes_as_a_usb_mouse_report() {
    Mouse m;
    const u8 packet[] = {0x1F, 0xFB, 0x04};
    m.feed(packet, sizeof packet);
    MouseSample sample{};
    CHECK(decode_mouse_report(m.report, 4, sample));
    CHECK_EQ(sample.buttons, kMouseLeft | kMouseRight | kMouseMiddle);
    CHECK_EQ(sample.dx, -5);
    CHECK_EQ(sample.dy, -4);
}

void the_sign_bits_make_nine_bit_counts() {
    Mouse m;
    // The low byte 0xFB with the sign bit is -5, 0xFE is -2.
    const u8 packet[] = {0x09 | 0x10 | 0x20, 0xFB, 0xFE};
    CHECK_EQ(m.feed(packet, sizeof packet), 1u);
    CHECK_EQ(static_cast<i8>(m.report[1]), -5);
    CHECK_EQ(static_cast<i8>(m.report[2]), 2);
}

void a_count_beyond_a_byte_comes_as_two_reports() {
    Mouse m;
    // dx = +200 and dy = -200 on the wire: 127 and 73 in two reports, and
    // down is positive in them.
    const u8 packet[] = {0x08 | 0x20, 200, 56};
    CHECK_EQ(m.feed(packet, sizeof packet), 2u);
    CHECK_EQ(static_cast<i8>(m.report[1]), 73);
    CHECK_EQ(static_cast<i8>(m.report[2]), 73);
}

void the_first_of_two_reports_is_full_scale() {
    Mouse m;
    const u8 packet[] = {0x08, 200, 0};
    m.decoder.feed(packet[0]);
    m.decoder.feed(packet[1]);
    CHECK(m.decoder.feed(packet[2]));
    CHECK(m.decoder.pending());
    CHECK(m.decoder.next(m.report));
    CHECK_EQ(static_cast<i8>(m.report[1]), 127);
    CHECK(m.decoder.next(m.report));
    CHECK_EQ(static_cast<i8>(m.report[1]), 73);
    CHECK(!m.decoder.next(m.report));
    CHECK(!m.decoder.pending());
}

void the_buttons_are_in_every_report_of_a_packet() {
    Mouse m;
    Ps2MouseDecoder& d = m.decoder;
    d.feed(0x0A);
    d.feed(0xF0);
    d.feed(0x00);
    u8 first[4];
    u8 second[4];
    CHECK(d.next(first));
    CHECK(d.next(second));
    CHECK_EQ(first[0], kMouseRight);
    CHECK_EQ(second[0], kMouseRight);
}

void a_button_change_without_movement_still_reports() {
    Mouse m;
    const u8 down[] = {0x0C, 0, 0};
    CHECK_EQ(m.feed(down, sizeof down), 1u);
    CHECK_EQ(m.report[0], kMouseMiddle);
    CHECK_EQ(m.report[1], 0);
    const u8 up[] = {0x08, 0, 0};
    CHECK_EQ(m.feed(up, sizeof up), 1u);
    CHECK_EQ(m.report[0], 0);
}

// The sums of the reports a packet gives.
struct Totals {
    i32 x = 0;
    i32 y = 0;
};

Totals totals_of(const u8* bytes, usize count) {
    Mouse m;
    Totals total;
    bool complete = false;
    for (usize i = 0; i < count; ++i) {
        complete = m.decoder.feed(bytes[i]);
    }
    CHECK(complete);
    while (m.decoder.next(m.report)) {
        total.x += static_cast<i8>(m.report[1]);
        total.y += static_cast<i8>(m.report[2]);
    }
    return total;
}

void overflow_saturates_in_the_direction_of_the_sign() {
    const u8 right[] = {0x08 | 0x40, 0x12, 0};
    CHECK_EQ(totals_of(right, sizeof right).x, 255);
    const u8 left[] = {0x08 | 0x40 | 0x10, 0x34, 0};
    CHECK_EQ(totals_of(left, sizeof left).x, -256);
    // Up on the wire is negative in the report.
    const u8 up[] = {0x08 | 0x80, 0, 0x55};
    CHECK_EQ(totals_of(up, sizeof up).y, -255);
    const u8 down[] = {0x08 | 0x80 | 0x20, 0, 0x55};
    CHECK_EQ(totals_of(down, sizeof down).y, 256);
}

void the_nine_bit_extremes_are_kept() {
    const u8 far_right[] = {0x08, 0xFF, 0};
    CHECK_EQ(totals_of(far_right, sizeof far_right).x, 255);
    const u8 far_left[] = {0x08 | 0x10, 0x00, 0};
    CHECK_EQ(totals_of(far_left, sizeof far_left).x, -256);
}

void a_bad_first_byte_is_skipped_to_find_the_sync() {
    Mouse m;
    // 0x00 has no bit 3: it cannot start a packet.
    CHECK(!m.decoder.feed(0x00));
    CHECK(!m.decoder.feed(0x35));
    const u8 packet[] = {0x09, 1, 2};
    CHECK_EQ(m.feed(packet, sizeof packet), 1u);
    CHECK_EQ(static_cast<i8>(m.report[1]), 1);
    CHECK_EQ(static_cast<i8>(m.report[2]), -2);
}

void a_lost_byte_costs_one_packet_at_most() {
    Mouse m;
    // The first packet loses its last byte: 09 05 and the 08 that starts the
    // next one make a packet of their own, and the two bytes after it start
    // with a byte no packet starts with and are skipped.
    const u8 broken[] = {0x09, 0x05, 0x08, 0x01, 0x02};
    for (const u8 byte : broken) {
        m.decoder.feed(byte);
    }
    while (m.decoder.next(m.report)) {
    }
    // The next packet is read in step again.
    const u8 good[] = {0x0A, 4, 4};
    CHECK_EQ(m.feed(good, sizeof good), 1u);
    CHECK_EQ(m.report[0], kMouseRight);
    CHECK_EQ(static_cast<i8>(m.report[1]), 4);
}

void a_wheel_packet_has_four_bytes() {
    Mouse m;
    m.decoder.set_wheel(true);
    const u8 packet[] = {0x09, 1, 2, 0xFF};
    CHECK_EQ(m.feed(packet, sizeof packet), 1u);
    // 0xFF is one notch toward the user: down, and negative in the report.
    CHECK_EQ(static_cast<i8>(m.report[3]), 1);
    const u8 up[] = {0x08, 0, 0, 0x01};
    CHECK_EQ(m.feed(up, sizeof up), 1u);
    CHECK_EQ(static_cast<i8>(m.report[3]), -1);
    MouseSample sample{};
    CHECK(decode_mouse_report(m.report, 4, sample));
    CHECK_EQ(sample.wheel, -1);
}

void the_wheel_byte_at_its_limit_takes_two_reports() {
    Mouse m;
    m.decoder.set_wheel(true);
    const u8 most_negative[] = {0x08, 0, 0, 0x80};
    CHECK_EQ(m.feed(most_negative, sizeof most_negative), 2u);
    CHECK_EQ(static_cast<i8>(m.report[3]), 1);
}

void a_standard_mouse_ignores_a_fourth_byte_as_the_next_packet() {
    Mouse m;
    const u8 packet[] = {0x09, 1, 1, 0x09, 2, 2};
    CHECK_EQ(m.feed(packet, 3), 1u);
    CHECK_EQ(m.feed(packet + 3, 3), 1u);
    CHECK_EQ(static_cast<i8>(m.report[1]), 2);
}

void reset_drops_a_half_packet_and_the_reports_waiting() {
    Mouse m;
    m.decoder.feed(0x09);
    m.decoder.feed(0x05);
    m.decoder.reset();
    const u8 packet[] = {0x0A, 1, 1};
    CHECK_EQ(m.feed(packet, sizeof packet), 1u);
    CHECK_EQ(m.report[0], kMouseRight);

    m.decoder.feed(0x08);
    m.decoder.feed(200);
    CHECK(m.decoder.feed(0));
    m.decoder.reset();
    CHECK(!m.decoder.pending());
    CHECK(!m.decoder.next(m.report));
}

void switching_to_the_wheel_starts_a_new_packet() {
    Mouse m;
    m.decoder.feed(0x09);
    m.decoder.set_wheel(true);
    const u8 packet[] = {0x09, 3, 0, 0};
    CHECK_EQ(m.feed(packet, sizeof packet), 1u);
    CHECK_EQ(static_cast<i8>(m.report[1]), 3);
}

}

int main() {
    a_three_byte_packet_gives_buttons_and_counts();
    the_report_decodes_as_a_usb_mouse_report();
    the_sign_bits_make_nine_bit_counts();
    a_count_beyond_a_byte_comes_as_two_reports();
    the_first_of_two_reports_is_full_scale();
    the_buttons_are_in_every_report_of_a_packet();
    a_button_change_without_movement_still_reports();
    overflow_saturates_in_the_direction_of_the_sign();
    the_nine_bit_extremes_are_kept();
    a_bad_first_byte_is_skipped_to_find_the_sync();
    a_lost_byte_costs_one_packet_at_most();
    a_wheel_packet_has_four_bytes();
    the_wheel_byte_at_its_limit_takes_two_reports();
    a_standard_mouse_ignores_a_fourth_byte_as_the_next_packet();
    reset_drops_a_half_packet_and_the_reports_waiting();
    switching_to_the_wheel_starts_a_new_packet();
    return check::finish("test_ps2_mouse");
}
