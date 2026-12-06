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


#include "log.hpp"

#include "../common/format.hpp"
#include "../common/port_io.hpp"
#include "bios_call.hpp"

namespace hombre::bios_log {

namespace {

constexpr u16 com1 = 0x3F8;

// The BIOS data area: video mode, columns, cursor of page 0, CRT
// controller port and rows less one.
constexpr usize bda_mode = 0x449;
constexpr usize bda_columns = 0x44A;
constexpr usize bda_cursor = 0x450;
constexpr usize bda_crtc = 0x463;
constexpr usize bda_rows = 0x484;

constexpr u8 attr_normal = 0x07;
constexpr u8 attr_error = 0x0C;

constinit volatile u16* screen = nullptr;
constinit u32 columns = 80;
constinit u32 rows = 25;
constinit u32 column = 0;
constinit u32 row = 0;
constinit u16 crtc = 0x3D4;
constinit u8 attribute = attr_normal;
constinit bool screen_too = true;
constinit const char* current_step = "starting";

template <typename T>
T bda(usize address) {
    return *reinterpret_cast<volatile T*>(address);
}

void serial_char(char c) {
    // Without a UART the status reads 0xFF, which says ready.
    while ((inb(com1 + 5) & 0x20) == 0) {
    }
    outb(com1, static_cast<u8>(c));
}

void move_cursor() {
    const u32 at = row * columns + column;
    *reinterpret_cast<volatile u8*>(bda_cursor) = static_cast<u8>(column);
    *reinterpret_cast<volatile u8*>(bda_cursor + 1) = static_cast<u8>(row);
    outb(crtc, 0x0E);
    outb(static_cast<u16>(crtc + 1), static_cast<u8>(at >> 8));
    outb(crtc, 0x0F);
    outb(static_cast<u16>(crtc + 1), static_cast<u8>(at));
}

void new_line() {
    column = 0;
    if (row + 1 < rows) {
        ++row;
        return;
    }
    for (u32 i = 0; i < (rows - 1) * columns; ++i) {
        screen[i] = screen[i + columns];
    }
    for (u32 i = 0; i < columns; ++i) {
        screen[(rows - 1) * columns + i] = static_cast<u16>(attr_normal << 8 | ' ');
    }
}

void screen_char(char c) {
    if (screen == nullptr) {
        return;
    }
    if (c == '\n') {
        new_line();
    } else {
        screen[row * columns + column] = static_cast<u16>(attribute << 8 | static_cast<u8>(c));
        if (++column == columns) {
            new_line();
        }
    }
}

void put(char c) {
    serial_char(c);
    if (screen_too) {
        screen_char(c);
    }
}

void put_text(const char* text) {
    for (; *text; ++text) {
        put(*text);
    }
    if (screen_too && screen != nullptr) {
        move_cursor();
    }
}

void put_number(u64 value, unsigned base) {
    char digits[21];
    if (format_u64(digits, sizeof(digits), value, base) != 0) {
        put_text(digits);
    }
}

}

void init() {
    outb(com1 + 1, 0x00);
    outb(com1 + 3, 0x80);
    outb(com1 + 0, 0x01);
    outb(com1 + 1, 0x00);
    outb(com1 + 3, 0x03);
    outb(com1 + 2, 0xC7);
    outb(com1 + 4, 0x0B);

    u8 mode = bda<u8>(bda_mode) & 0x7F;
    if (mode != 2 && mode != 3 && mode != 7) {
        BiosRegs regs{};
        regs.eax = 0x0003;
        bios_call(0x10, &regs);
        mode = 3;
    }
    screen = reinterpret_cast<volatile u16*>(mode == 7 ? 0xB0000 : 0xB8000);
    columns = bda<u16>(bda_columns);
    rows = bda<u8>(bda_rows) + 1u;
    if (columns < 40 || columns > 132) {
        columns = 80;
    }
    if (rows < 25 || rows > 60) {
        rows = 25;
    }
    column = bda<u8>(bda_cursor);
    row = bda<u8>(bda_cursor + 1);
    if (column >= columns || row >= rows) {
        column = 0;
        row = 0;
    }
    const u16 port = bda<u16>(bda_crtc);
    crtc = port == 0x3B4 || port == 0x3D4 ? port : 0x3D4;
}

void write(const char* text) {
    put_text(text);
}

void write_hex(u64 value) {
    put_text("0x");
    put_number(value, 16);
}

void write_dec(u64 value) {
    put_number(value, 10);
}

void tty_write(const char* text) {
    for (; *text; ++text) {
        serial_char(*text);
        if (screen == nullptr) {
            continue;
        }
        BiosRegs regs{};
        regs.eax = 0x0E00 | static_cast<u8>(*text);
        regs.ebx = 0x0007;
        bios_call(0x10, &regs);
    }
    if (screen != nullptr) {
        column = bda<u8>(bda_cursor);
        row = bda<u8>(bda_cursor + 1);
        if (column >= columns || row >= rows) {
            column = 0;
            row = 0;
        }
    }
}

void detail_begin() {
    screen_too = false;
    put_text("bios: ");
}

void detail_end() {
    put_text("\n");
    screen_too = true;
}

void step(const char* what) {
    current_step = what;
    put_text("bios: ");
    put_text(what);
    put_text("\n");
}

void fatal(const char* why) {
    fatal(why, "");
}

void fatal(const char* why, const char* more) {
    attribute = attr_error;
    put_text("bios: error: ");
    put_text(why);
    put_text(more);
    put_text("\nbios: stopped while ");
    put_text(current_step);
    put_text("\n");
    bios_halt();
}

void fatal_hex(const char* why, u64 value) {
    attribute = attr_error;
    put_text("bios: error: ");
    put_text(why);
    put_text(" ");
    write_hex(value);
    put_text("\nbios: stopped while ");
    put_text(current_step);
    put_text("\n");
    bios_halt();
}

}
