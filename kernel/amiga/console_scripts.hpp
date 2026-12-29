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

#include "consoles.hpp"

#include "../../common/nothrow_array.hpp"
#include "../../common/shell/shell_script.hpp"

// The scripts a console runs: Execute's, the Startup-Sequence and a new
// shell's.
namespace hombre::amiga {

// What a script on the console runs through.
ScriptHost script_host(Console& c);

// Reads the whole script name into text; false, with error set, when it
// cannot be read.
bool read_script(const char* name, NothrowArray<char>& text, u32& error);

// Runs the text of a script as it stands; early_break as in run_script_file.
u32 run_script_text(Console& c, const NothrowArray<char>& text, bool early_break);

// Runs the script in the file name as it stands. Only with early_break does a
// Ctrl+D typed before the script starts stop it, so one held through the boot
// skips the Startup-Sequence.
u32 run_script_file(Console& c, const char* name, bool early_break = false);

// Execute: runs the script the first word of args names, with the rest of
// args put in for the names its .KEY gives.
u32 execute_script(Console& c, const char* args);

// Runs a line that nobody typed at a prompt, from a script or Execute
// Command, and says so when it fails; at a prompt the shell does not. The
// line of a script that failed was told of already.
u32 run_unattended(Console& c, const ShellHost& host, const char* line);

}