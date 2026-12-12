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
#include "libs/bsdsocket/bsdsocket_lvo.hpp"
#include "net/bsd_abi.hpp"

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

using hombre::bsd::FunctionInfo;
using hombre::bsd::kFunctions;
using hombre::u32;

namespace {

constexpr u32 kFirstLvo = 30;
constexpr u32 kStride = 6;
constexpr u32 kEntryCount = 133;
constexpr u32 kLastLvo = kFirstLvo + kStride * (kEntryCount - 1);
constexpr u32 kNamedCount = 121;
const char* const kSfdPath = "docs/NDK/SANA+RoadshowTCP-IP/sfd/bsdsocket_lib.sfd";

std::string trimmed(const std::string& line) {
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos) {
        return {};
    }
    const auto last = line.find_last_not_of(" \t\r");
    return line.substr(first, last - first + 1);
}

bool read_function(const std::string& line, std::string& name, std::string& registers) {
    const auto open = line.find('(');
    if (open == std::string::npos) {
        return false;
    }
    std::size_t start = open;
    while (start > 0 && (std::isalnum(static_cast<unsigned char>(line[start - 1])) != 0 ||
                         line[start - 1] == '_')) {
        --start;
    }
    name = line.substr(start, open - start);
    const auto group = line.rfind('(');
    const auto close = line.find(')', group);
    if (close == std::string::npos) {
        return false;
    }
    registers.clear();
    for (std::size_t i = group + 1; i < close; ++i) {
        const auto c = static_cast<unsigned char>(line[i]);
        if (std::isspace(c) == 0) {
            registers += static_cast<char>(std::tolower(c));
        }
    }
    return true;
}

void the_table_has_one_entry_per_vector() {
    CHECK_EQ(static_cast<u32>(sizeof(kFunctions) / sizeof(kFunctions[0])), kEntryCount);
    for (u32 i = 0; i < kEntryCount; ++i) {
        CHECK_EQ(kFunctions[i].lvo, kFirstLvo + kStride * i);
    }
}

void entries_name_their_vectors() {
    CHECK_EQ(kFunctions[0].lvo, 30u);
    CHECK(std::strcmp(kFunctions[0].name, "socket") == 0);
    CHECK(std::strcmp(kFunctions[0].registers, "d0,d1,d2") == 0);
    const FunctionInfo& wait_select = kFunctions[(126 - 30) / 6];
    CHECK(std::strcmp(wait_select.name, "WaitSelect") == 0);
    CHECK(std::strcmp(wait_select.registers, "d0,a0,a1,a2,a3,d1") == 0);
    CHECK_EQ(kFunctions[46].lvo, 306u);
    CHECK(std::strcmp(kFunctions[46].name, "") == 0);
    CHECK(std::strcmp(kFunctions[46].registers, "") == 0);
    const FunctionInfo& last = kFunctions[kEntryCount - 1];
    CHECK_EQ(last.lvo, 822u);
    CHECK(std::strcmp(last.name, "getnameinfo") == 0);
    CHECK(std::strcmp(last.registers, "a0,d0,a1,d1,a2,d2,d3") == 0);
    CHECK_EQ(hombre::bsdsocket_lvo::gethostbyname, 210u);
    CHECK_EQ(hombre::bsdsocket_lvo::getaddrinfo, 810u);
}

void tag_macros_match_the_interface() {
    CHECK_EQ(hombre::bsd::sbtm_setval(hombre::bsd::kSbtcErrnolongptr), 0x80000031u);
    CHECK_EQ(hombre::bsd::sbtm_getref(hombre::bsd::kSbtcErrno), 0x8000800Cu);
    CHECK_EQ(hombre::bsd::sbtm_code(0x80000031u), 24u);
    CHECK(hombre::bsd::sbtm_set(0x80000031u));
    CHECK(hombre::bsd::sbtm_ref(0x8000800Cu));
    CHECK(!hombre::bsd::sbtm_set(0x80000030u));
    CHECK(!hombre::bsd::sbtm_ref(0x80000030u));
}

void the_sfd_file_agrees_when_present() {
    std::ifstream sfd(kSfdPath);
    if (!sfd) {
        std::printf("test_bsd_abi: SFD absent, skipped\n");
        return;
    }
    u32 lvo = kFirstLvo;
    u32 compared = 0;
    bool alias = false;
    std::string line;
    while (std::getline(sfd, line)) {
        line = trimmed(line);
        if (line.empty() || line.front() == '*') {
            continue;
        }
        if (line.rfind("==", 0) == 0) {
            if (line.rfind("==reserve", 0) == 0) {
                lvo += kStride * static_cast<u32>(std::strtoul(line.c_str() + 9, nullptr, 10));
            } else if (line == "==varargs") {
                alias = true;
            }
            continue;
        }
        if (alias) {
            alias = false;
            continue;
        }
        std::string name;
        std::string registers;
        if (!read_function(line, name, registers)) {
            continue;
        }
        if (lvo <= kLastLvo) {
            const u32 index = (lvo - kFirstLvo) / kStride;
            CHECK(name == kFunctions[index].name);
            CHECK(registers == kFunctions[index].registers);
            ++compared;
        }
        lvo += kStride;
    }
    CHECK_EQ(compared, kNamedCount);
}

}

int main() {
    the_table_has_one_entry_per_vector();
    entries_name_their_vectors();
    tag_macros_match_the_interface();
    the_sfd_file_agrees_when_present();
    return check::finish("test_bsd_abi");
}
