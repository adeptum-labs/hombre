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

#include "../common/types.hpp"

namespace hombre::bios_log {

// The BIOS loader's log: every line goes to COM1 at 115200 baud, as the
// kernel's does, and to the text screen, written straight into its memory
// below what stage 1 printed. A line written with detail() goes to COM1
// only.

void init();

void write(const char* text);
void write_hex(u64 value);
void write_dec(u64 value);

// Writes text through the BIOS teletype, which understands backspace, and
// keeps the log's cursor position in step. For the installer's echo.
void tty_write(const char* text);

// Between these, what is written goes to COM1 only, as one line that
// starts with "bios: ".
void detail_begin();
void detail_end();

// Starts a step: logs "bios: <what>" and remembers it for fatal().
void step(const char* what);

// Logs "bios: error: <why>" and the step it stopped in, in red on the
// screen, and halts. The keyboard can still reset the machine.
[[noreturn]] void fatal(const char* why);

// fatal() with the two texts one after the other.
[[noreturn]] void fatal(const char* why, const char* more);

// fatal() with a number after the text.
[[noreturn]] void fatal_hex(const char* why, u64 value);

}
