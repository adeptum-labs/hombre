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

#include "boot_log.hpp"

#include "../common/keymap_se.hpp"
#include "../common/serial.hpp"
#include "apic.hpp"
#include "clock.hpp"
#include "nap.hpp"
#include "splash.hpp"
#include "text_console.hpp"
#include "usb_keyboard.hpp"

namespace hombre::boot_log {

namespace {

constexpr u32 kForeground = 0xE0E0FF;
constexpr u32 kBackground = 0x000040;

constinit BootLogRing ring{};
constinit TextConsole console{};
constinit Framebuffer screen{};
constinit bool screen_ready = false;
constinit bool drawing = false;
constinit bool accept_shift = true;
constinit bool wait_for_key = false;
constinit u8 last_shift = 0;
// At a sad disk Shift turns the log off as well as on.
constinit bool toggles = false;
// Shift turned the log off; the sad disk clears it away.
constinit bool hidden = false;
// The page keys held in the last report, the pages they asked for since,
// and how many rows back from the newest the screen shows. While that is
// not 0 new lines go into the ring only.
constinit u8 last_pages = 0;
constinit i32 pages_asked = 0;
constinit u32 back = 0;
constinit bool scrolled = false;
// Held only for the brief look a character takes, and never waited for: a
// CPU that finds it taken drops the character from the screen instead.
constinit u32 painting = 0;

// The screen's part of a character, which the ring already has.
void show_char(char c) {
    if (!__atomic_load_n(&drawing, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&scrolled, __ATOMIC_ACQUIRE)) {
        return;
    }
    if (__atomic_exchange_n(&painting, 1u, __ATOMIC_ACQUIRE) != 0) {
        return;
    }
    console.put(c);
    Framebuffer::flush();
    __atomic_store_n(&painting, 0u, __ATOMIC_RELEASE);
}

// The ring gets every character with the port's lock held, so it holds the
// lines as the port sent them. The lines an interrupt writes stay off the
// screen.
void record_char(char c) {
    ring.put(c);
}

// The bits of the page keys a report holds: 1 for Page Up, 2 for Page Down.
u8 page_keys(const u8 report[8]) {
    u8 held = 0;
    for (u32 i = 2; i < 8; ++i) {
        held = static_cast<u8>(held | (report[i] == kUsagePageUp ? 1 : 0) |
                               (report[i] == kUsagePageDown ? 2 : 0));
    }
    return held;
}

// The rows a screen of the log shows: one is left for the row a line that
// ends at the right edge wraps onto.
u32 window_rows() {
    return console.rows() > 1 ? console.rows() - 1 : console.rows();
}

// Draws the screen of rows that ends `rows_back` rows before the newest.
// Takes no lock and never waits, as show.
void draw(u32 rows_back) {
    (void)__atomic_exchange_n(&painting, 1u, __ATOMIC_SEQ_CST);
    console.init(screen, 0, boot_log_scale(screen.width(), screen.height()), kForeground,
                 kBackground);
    const BootLogRing::Lines lines =
        BootLogRows(ring, console.columns()).window(window_rows(), rows_back);
    for (u32 i = 0; i < lines.length; ++i) {
        console.put(ring.at(lines.start + i));
    }
    // The replay stops before the newline that ended the last line; what is
    // written next starts a line of its own.
    const u32 end = lines.start + lines.length;
    if (rows_back == 0 && end != ring.written() && ring.at(end) == '\n') {
        console.put('\n');
    }
    Framebuffer::flush();
    back = rows_back;
    __atomic_store_n(&scrolled, rows_back != 0, __ATOMIC_RELEASE);
    __atomic_store_n(&drawing, true, __ATOMIC_RELEASE);
    __atomic_store_n(&painting, 0u, __ATOMIC_RELEASE);
}

// Whether every key a report holds is Page Up or Page Down.
bool only_page_keys(const u8 report[8]) {
    for (u32 i = 2; i < 8; ++i) {
        if (report[i] != 0 && report[i] != kUsagePageUp && report[i] != kUsagePageDown) {
            return false;
        }
    }
    return true;
}

bool key_down(const u8 report[8]) {
    if (report[0] != 0) {
        return true;
    }
    for (u32 i = 2; i < 8; ++i) {
        if (report[i] != 0) {
            return true;
        }
    }
    return false;
}

}

void start() {
    serial::mirror = &show_char;
    serial::record = &record_char;
}

u32 copy_newest(char* out, u32 capacity) {
    const u32 end = ring.written();
    const u32 first = ring.begin();
    u32 start = end - first > capacity ? end - capacity : first;
    // Text cut at the front starts at the next whole line.
    if (start != 0) {
        u32 at = start;
        while (at < end && ring.at(at - 1) != '\n') {
            ++at;
        }
        if (at < end) {
            start = at;
        }
    }
    u32 length = 0;
    for (u32 at = start; at != end; ++at) {
        out[length++] = ring.at(at);
    }
    return length;
}

const BootLogRing& log_ring() { return ring; }

void set_screen(Framebuffer fb) {
    screen = fb;
    __atomic_store_n(&screen_ready, true, __ATOMIC_RELEASE);
}

bool shown() { return __atomic_load_n(&drawing, __ATOMIC_ACQUIRE); }

void show() {
    if (!__atomic_load_n(&screen_ready, __ATOMIC_ACQUIRE)) {
        return;
    }
    splash_end();
    // A CPU that was painting when the machine stopped cannot give the
    // console back; draw takes it over, safe because nothing here waits.
    __atomic_store_n(&pages_asked, 0, __ATOMIC_RELEASE);
    draw(0);
}

void redraw() {
    if (shown()) {
        draw(back);
    }
}

void stop_drawing() {
    __atomic_store_n(&drawing, false, __ATOMIC_RELEASE);
    __atomic_store_n(&scrolled, false, __ATOMIC_RELEASE);
    __atomic_store_n(&accept_shift, false, __ATOMIC_RELEASE);
    __atomic_store_n(&toggles, false, __ATOMIC_RELEASE);
}

void hold() { __atomic_store_n(&toggles, false, __ATOMIC_RELEASE); }

void quiet_mirror() { serial::mirror = nullptr; }

void key_report(const u8 report[8]) {
    const u8 pages = page_keys(report);
    const u8 pages_before = __atomic_exchange_n(&last_pages, pages, __ATOMIC_SEQ_CST);
    const u8 pressed = static_cast<u8>(pages & ~pages_before);
    if (pressed != 0 && shown()) {
        const i32 turn = ((pressed & 1) != 0 ? 1 : 0) - ((pressed & 2) != 0 ? 1 : 0);
        __atomic_fetch_add(&pages_asked, turn, __ATOMIC_SEQ_CST);
    }
    constexpr u8 kShift = static_cast<u8>(kModLShift | kModRShift);
    const u8 now = static_cast<u8>(report[0] & kShift);
    const u8 before = __atomic_exchange_n(&last_shift, now, __ATOMIC_SEQ_CST);
    if (now == 0 || before != 0 || !__atomic_load_n(&accept_shift, __ATOMIC_ACQUIRE) ||
        !__atomic_load_n(&screen_ready, __ATOMIC_ACQUIRE)) {
        return;
    }
    if (__atomic_load_n(&toggles, __ATOMIC_ACQUIRE) && shown()) {
        // New lines stop at once; the sad disk clears the rest away.
        __atomic_store_n(&drawing, false, __ATOMIC_RELEASE);
        __atomic_store_n(&scrolled, false, __ATOMIC_RELEASE);
        __atomic_store_n(&wait_for_key, false, __ATOMIC_RELEASE);
        __atomic_store_n(&hidden, true, __ATOMIC_RELEASE);
        return;
    }
    __atomic_store_n(&wait_for_key, true, __ATOMIC_RELEASE);
    show();
}

void turn_pages() {
    // key_report runs from the timer interrupt of this CPU, which may show
    // the log or turn it off meanwhile: it waits for the page drawn here.
    const u64 flags = irq_save();
    const i32 pages = __atomic_exchange_n(&pages_asked, 0, __ATOMIC_SEQ_CST);
    const char* line = nullptr;
    if (pages != 0 && shown()) {
        const u32 total = BootLogRows(ring, console.columns()).count();
        const u32 to = boot_log_page_back(back, pages, window_rows(), total);
        if (to != back) {
            draw(to);
            line = to == 0 ? "boot log: newest lines\n" : "boot log: older lines\n";
        }
    }
    irq_restore(flags);
    // Drawn only at the newest lines, where it belongs.
    if (line != nullptr) {
        serial::write(line);
    }
}

bool make_way() {
    if (shown()) {
        return false;
    }
    if (!__atomic_load_n(&hidden, __ATOMIC_ACQUIRE)) {
        return true;
    }
    const u64 flags = irq_save();
    // Another CPU that was drawing a line when Shift came gets a frame to
    // finish it.
    const bool clear = !shown() && __atomic_exchange_n(&painting, 1u, __ATOMIC_ACQUIRE) == 0;
    if (clear) {
        screen.fill(0x000000);
        Framebuffer::flush();
        __atomic_store_n(&hidden, false, __ATOMIC_RELEASE);
        __atomic_store_n(&painting, 0u, __ATOMIC_RELEASE);
    }
    irq_restore(flags);
    if (clear) {
        serial::write("boot log: hidden\n");
    }
    return clear;
}

void wait_after_hardware_report() {
    if (!__atomic_exchange_n(&wait_for_key, false, __ATOMIC_SEQ_CST)) {
        return;
    }
    if (usb_keyboard_status() != UsbStatus::Ready) {
        return;
    }
    u8 report[8];
    // The reports queued before the wait are the press that showed the log;
    // only a later one counts.
    while (usb_keyboard_poll(report)) {
    }
    for (;;) {
        // Page Up and Page Down turn the log's pages instead.
        if (usb_keyboard_poll(report) && key_down(report) &&
            (report[0] != 0 || !only_page_keys(report))) {
            return;
        }
        turn_pages();
        nap_unless([] { return usb_key_waiting(); });
    }
}

bool wait_key(u64 timeout_us) {
    if (usb_keyboard_status() != UsbStatus::Ready) {
        return false;
    }
    u8 held[8] = {};
    u8 report[8];
    // What is queued already was pressed before the question was asked.
    while (usb_keyboard_poll(report)) {
        __builtin_memcpy(held, report, sizeof held);
    }
    const u64 start = clock_us();
    for (;;) {
        if (usb_keyboard_poll(report)) {
            if (key_newly_down(held, report)) {
                return true;
            }
            __builtin_memcpy(held, report, sizeof held);
        }
        if (timeout_us != 0 && clock_us() - start >= timeout_us) {
            return false;
        }
        nap_unless([] { return usb_key_waiting(); });
    }
}

void sad_disk_ready() {
    __atomic_store_n(&toggles, true, __ATOMIC_RELEASE);
    __atomic_store_n(&accept_shift, true, __ATOMIC_RELEASE);
}

void sad_disk_left() { __atomic_store_n(&toggles, false, __ATOMIC_RELEASE); }

void poll_input() {
    if (usb_keyboard_status() != UsbStatus::Ready) {
        return;
    }
    u8 report[8];
    while (usb_keyboard_poll(report)) {
    }
}

}
