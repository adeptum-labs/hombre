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

#include "check.hpp"
#include "types.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

// GNU objdump as a reference disassembler for the decoder tests.
namespace m68k_objdump {

using namespace hombre;

constexpr const char* kObjdump = "/usr/bin/m68k-linux-gnu-objdump";

struct Item {
    std::vector<u16> words;
};

// Runs objdump over the items and returns how many of them it agreed with
// before the first disagreement; sets bad to the disagreement, if any.
inline size_t run_objdump(const std::vector<Item>& items, size_t first, size_t count,
                          const char* machine, std::string& bad) {
    char name[] = "/tmp/m68k_decode_XXXXXX";
    int fd = mkstemp(name);
    CHECK(fd >= 0);
    std::vector<u32> offsets;
    u32 offset = 0;
    std::vector<u8> bytes;
    for (size_t i = first; i < first + count; ++i) {
        offsets.push_back(offset);
        for (u16 w : items[i].words) {
            bytes.push_back(static_cast<u8>(w >> 8));
            bytes.push_back(static_cast<u8>(w));
            offset += 2;
        }
    }
    CHECK(write(fd, bytes.data(), bytes.size()) == static_cast<long>(bytes.size()));
    close(fd);

    std::string command = std::string("LC_ALL=C ") + kObjdump +
                          " -D -z -b binary -m " + machine +
                          " --no-show-raw-insn " + name;
    FILE* pipe = popen(command.c_str(), "r");
    CHECK(pipe != nullptr);
    std::vector<std::pair<u32, std::string>> printed;
    char line[512];
    while (fgets(line, sizeof line, pipe) != nullptr) {
        char* colon = nullptr;
        unsigned long address = std::strtoul(line, &colon, 16);
        if (colon == line || *colon != ':' || colon[1] != '\t') {
            continue;
        }
        printed.emplace_back(static_cast<u32>(address), std::string(colon + 2));
    }
    CHECK(pclose(pipe) == 0);
    unlink(name);

    for (size_t i = 0; i < count; ++i) {
        const Item& item = items[first + i];
        char note[160];
        if (i >= printed.size()) {
            std::snprintf(note, sizeof note, "opcode %04x: objdump stopped early", item.words[0]);
            bad = note;
            return i;
        }
        const std::string& text = printed[i].second;
        if (printed[i].first != offsets[i]) {
            std::snprintf(note, sizeof note, "after opcode %04x (%u words): objdump has the next "
                          "instruction at %x, we expect %x", items[first + i - (i > 0)].words[0],
                          static_cast<unsigned>(items[first + i - (i > 0)].words.size()),
                          printed[i].first, offsets[i]);
            bad = note;
            return i;
        }
        if (text.compare(0, 6, ".short") == 0 || text.compare(0, 5, ".word") == 0 ||
            text.compare(0, 5, "(bad)") == 0) {
            std::snprintf(note, sizeof note, "opcode %04x: objdump prints %s", item.words[0],
                          text.c_str());
            bad = note;
            return i;
        }
    }
    return count;
}

}
