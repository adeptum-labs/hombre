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
#include "boot_log.hpp"
#include "hw_report.hpp"

#include <string>

using namespace hombre;

namespace {

std::string text(const BootLogRing& ring, BootLogRing::Lines lines) {
    std::string out;
    for (u32 i = 0; i < lines.length; ++i) {
        out.push_back(ring.at(lines.start + i));
    }
    return out;
}

void keeps_the_last_lines() {
    BootLogRing ring;
    for (const char* c = "one\ntwo\nthree"; *c != '\0'; ++c) {
        ring.put(*c);
    }
    CHECK_EQ(ring.written(), 13u);
    CHECK_EQ(ring.begin(), 0u);
    CHECK_EQ(ring.size(), 13u);

    CHECK(text(ring, ring.last_lines(2)) == "two\nthree");
    CHECK(text(ring, ring.last_lines(1)) == "three");
    CHECK(text(ring, ring.last_lines(5)) == "one\ntwo\nthree");
    CHECK_EQ(ring.last_lines(0).length, 0u);
}

void leaves_the_trailing_newline_off() {
    BootLogRing ring;
    for (const char* c = "one\ntwo\n"; *c != '\0'; ++c) {
        ring.put(*c);
    }
    CHECK(text(ring, ring.last_lines(1)) == "two");
    CHECK(text(ring, ring.last_lines(2)) == "one\ntwo");

    BootLogRing empty;
    CHECK_EQ(empty.last_lines(3).length, 0u);
}

void wraps_in_the_fixed_ring() {
    BootLogRing ring;
    constexpr u32 kExtra = 10;
    const u32 total = BootLogRing::kBytes + kExtra;
    for (u32 i = 0; i < total; ++i) {
        ring.put(static_cast<char>('a' + i % 26));
    }
    CHECK_EQ(ring.written(), total);
    CHECK_EQ(ring.begin(), kExtra);
    CHECK_EQ(ring.size(), BootLogRing::kBytes);
    for (u32 i = 0; i < 256; ++i) {
        const u32 at = ring.begin() + i;
        CHECK_EQ(ring.at(at), static_cast<char>('a' + at % 26));
    }
    CHECK_EQ(ring.at(ring.written() - 1), static_cast<char>('a' + (total - 1) % 26));

    // A line written after the wrap still replays whole.
    for (const char* c = "\nlast"; *c != '\0'; ++c) {
        ring.put(*c);
    }
    CHECK(text(ring, ring.last_lines(1)) == "last");
}

void replays_from_absolute_indices() {
    BootLogRing ring;
    for (u32 i = 0; i < BootLogRing::kBytes + 3; ++i) {
        ring.put('x');
    }
    ring.put('\n');
    ring.put('y');
    const BootLogRing::Lines lines = ring.last_lines(1);
    CHECK_EQ(lines.start, BootLogRing::kBytes + 4);
    CHECK_EQ(lines.length, 1u);
    CHECK_EQ(ring.at(lines.start), 'y');
}

void reads_forward_from_a_cursor() {
    BootLogRing ring;
    for (const char* c = "abcdef"; *c != '\0'; ++c) {
        ring.put(*c);
    }
    char out[4];
    u32 cursor = 0;
    u32 lost = 1;
    CHECK_EQ(ring.read_from(cursor, out, 4, lost), 4u);
    CHECK_EQ(lost, 0u);
    CHECK(std::string(out, 4) == "abcd");
    CHECK_EQ(cursor, 4u);

    CHECK_EQ(ring.read_from(cursor, out, 4, lost), 2u);
    CHECK(std::string(out, 2) == "ef");
    CHECK_EQ(cursor, 6u);
    CHECK_EQ(ring.read_from(cursor, out, 4, lost), 0u);
    CHECK_EQ(cursor, 6u);
}

void reports_the_bytes_the_ring_dropped() {
    BootLogRing ring;
    constexpr u32 kExtra = 3;
    for (u32 i = 0; i < BootLogRing::kBytes + kExtra; ++i) {
        ring.put('x');
    }
    char out[2];
    u32 cursor = 0;
    u32 lost = 0;
    CHECK_EQ(ring.read_from(cursor, out, 2, lost), 0u);
    CHECK_EQ(lost, kExtra);
    CHECK_EQ(cursor, kExtra);

    CHECK_EQ(ring.read_from(cursor, out, 2, lost), 2u);
    CHECK_EQ(lost, 0u);
    CHECK(std::string(out, 2) == "xx");
    CHECK_EQ(cursor, kExtra + 2);
}

void put_text(BootLogRing& ring, const char* text) {
    for (const char* c = text; *c != '\0'; ++c) {
        ring.put(*c);
    }
}

void counts_the_rows_its_lines_take() {
    BootLogRing empty;
    CHECK_EQ(BootLogRows(empty, 4).count(), 0u);
    BootLogRing ring;
    put_text(ring, "ab");
    CHECK_EQ(BootLogRows(ring, 4).count(), 1u);
    put_text(ring, "\n");
    CHECK_EQ(BootLogRows(ring, 4).count(), 1u);
    // Four columns: "abcd" fills its row and wraps onto an empty one, as the
    // console does; ten characters take three rows; an empty line one.
    put_text(ring, "abcd\n0123456789\n\nz");
    CHECK_EQ(BootLogRows(ring, 4).count(), 1u + 2u + 3u + 1u + 1u);
    CHECK_EQ(BootLogRows(ring, 80).count(), 5u);
    // A tab goes to the next multiple of 8, and past the edge wraps.
    BootLogRing tabs;
    put_text(tabs, "a\tb\tc");
    CHECK_EQ(BootLogRows(tabs, 20).count(), 1u);
    CHECK_EQ(BootLogRows(tabs, 16).count(), 2u);
}

void gives_the_rows_further_back() {
    BootLogRing ring;
    put_text(ring, "one\ntwo\nthree\nfour\nfive\n");
    const BootLogRows rows(ring, 80);
    CHECK(text(ring, rows.window(2, 0)) == "four\nfive");
    CHECK(text(ring, rows.window(2, 1)) == "three\nfour");
    CHECK(text(ring, rows.window(2, 3)) == "one\ntwo");
    CHECK(text(ring, rows.window(2, 4)) == "one");
    CHECK_EQ(rows.window(2, 5).length, 0u);
    CHECK_EQ(rows.window(0, 1).length, 0u);
    CHECK(text(ring, rows.window(9, 2)) == "one\ntwo\nthree");
    for (u32 count = 1; count < 7; ++count) {
        CHECK(text(ring, rows.window(count, 0)) == text(ring, ring.last_lines(count)));
    }

    // Lines that wrap are cut at a row: "0123456789" on four columns is the
    // rows "0123", "4567" and "89".
    BootLogRing wrapped;
    put_text(wrapped, "top\n0123456789\nend");
    const BootLogRows narrow(wrapped, 4);
    CHECK(text(wrapped, narrow.window(2, 0)) == "89\nend");
    CHECK(text(wrapped, narrow.window(2, 1)) == "456789");
    CHECK(text(wrapped, narrow.window(1, 2)) == "4567");
    CHECK(text(wrapped, narrow.window(2, 3)) == "top\n0123");
    CHECK(text(wrapped, narrow.window(9, 0)) == "top\n0123456789\nend");

    // After a wrap of the ring the oldest line, cut short, is the furthest
    // back.
    BootLogRing full;
    for (u32 i = 0; i < BootLogRing::kBytes; ++i) {
        full.put('x');
    }
    put_text(full, "\nlast\nnewest");
    const BootLogRows wide(full, 1u << 20);
    CHECK_EQ(wide.count(), 3u);
    CHECK(text(full, wide.window(1, 1)) == "last");
    const BootLogRing::Lines oldest = wide.window(1, 2);
    CHECK_EQ(oldest.start, full.begin());
    CHECK_EQ(oldest.length, BootLogRing::kBytes - 12);
}

void pages_stop_at_the_oldest_and_newest() {
    // 100 rows on screens of 30: back 0 is the newest screen, 70 the oldest.
    CHECK_EQ(boot_log_page_back(0, 1, 30, 100), 30u);
    CHECK_EQ(boot_log_page_back(30, 1, 30, 100), 60u);
    CHECK_EQ(boot_log_page_back(60, 1, 30, 100), 70u);
    CHECK_EQ(boot_log_page_back(70, 1, 30, 100), 70u);
    CHECK_EQ(boot_log_page_back(70, -1, 30, 100), 40u);
    CHECK_EQ(boot_log_page_back(40, -1, 30, 100), 10u);
    CHECK_EQ(boot_log_page_back(10, -1, 30, 100), 0u);
    CHECK_EQ(boot_log_page_back(0, -1, 30, 100), 0u);
    CHECK_EQ(boot_log_page_back(0, 3, 30, 100), 70u);
    CHECK_EQ(boot_log_page_back(70, -5, 30, 100), 0u);
    CHECK_EQ(boot_log_page_back(20, 0, 30, 100), 20u);
    // A log that fits on one screen does not move.
    CHECK_EQ(boot_log_page_back(0, 1, 30, 30), 0u);
    CHECK_EQ(boot_log_page_back(0, 1, 30, 12), 0u);
    CHECK_EQ(boot_log_page_back(0, 1, 30, 0), 0u);
    // A ring that lost rows since takes the view back within it.
    CHECK_EQ(boot_log_page_back(90, 0, 30, 100), 70u);
    CHECK_EQ(boot_log_page_back(0, 1, 0, 100), 0u);
}

void scales_the_console_to_the_screen() {
    CHECK_EQ(boot_log_scale(640, 480), 1u);
    CHECK_EQ(boot_log_scale(1024, 768), 2u);
    CHECK_EQ(boot_log_scale(1280, 800), 2u);
    CHECK_EQ(boot_log_scale(1920, 1200), 3u);
    CHECK_EQ(boot_log_scale(2560, 1440), 4u);
    CHECK_EQ(boot_log_scale(320, 200), 1u);
}

void names_region_types() {
    CHECK(std::string(memory_type_name(MemType::Usable)) == "usable");
    CHECK(std::string(memory_type_name(MemType::Reserved)) == "reserved");
    CHECK(std::string(memory_type_name(MemType::AcpiReclaimable)) == "acpi-reclaimable");
    CHECK(std::string(memory_type_name(MemType::AcpiNvs)) == "acpi-nvs");
    CHECK(std::string(memory_type_name(MemType::Mmio)) == "mmio");
    CHECK(std::string(memory_type_name(MemType::Loader)) == "loader");
}

void counts_pci_bars_per_header() {
    CHECK_EQ(pci_bar_count(0x00), 6u);
    CHECK_EQ(pci_bar_count(0x01), 2u);
    CHECK_EQ(pci_bar_count(0x02), 1u);
    CHECK_EQ(pci_bar_count(0x80), 6u);
    CHECK_EQ(pci_bar_count(0x81), 2u);
    CHECK_EQ(pci_bar_count(0x7F), 0u);
}

}

int main() {
    keeps_the_last_lines();
    leaves_the_trailing_newline_off();
    wraps_in_the_fixed_ring();
    replays_from_absolute_indices();
    reads_forward_from_a_cursor();
    reports_the_bytes_the_ring_dropped();
    counts_the_rows_its_lines_take();
    gives_the_rows_further_back();
    pages_stop_at_the_oldest_and_newest();
    scales_the_console_to_the_screen();
    names_region_types();
    counts_pci_bars_per_header();
    return check::finish("test_boot_log");
}
