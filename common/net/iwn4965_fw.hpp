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

namespace hombre::net::iwn {

// A section of the firmware file, as a byte range inside it.
struct FwSection {
    u32 offset = 0, bytes = 0;
};

struct FwImage {
    u32 version = 0, api = 0;
    FwSection main_text, main_data, init_text, init_data, boot;
};

enum class FwError : u8 { None, TooShort, TlvFormat, OldApi, TooLarge, BootNotWords };

// Reads the legacy header of a version 2 or later file and locates the five
// sections. The 4965 cannot load a TLV file.
FwError parse_firmware(const u8* file, u32 bytes, FwImage& out);
const char* fw_error_text(FwError error);
// "228.61.2.24": major, minor, API and serial from the version's four bytes.
void format_fw_version(u32 version, char (&out)[24]);

}
