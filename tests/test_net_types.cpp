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
#include "net/net_types.hpp"

#include <initializer_list>
#include <string>

using namespace hombre::net;
using hombre::u32;
using hombre::u8;

namespace {

void format_ip4_writes_dotted_decimal() {
    char text[16];
    CHECK_EQ(format_ip4(0x0A00020F, text, 16), 9u);
    CHECK(std::string(text) == "10.0.2.15");
    CHECK_EQ(format_ip4(0, text, 16), 7u);
    CHECK(std::string(text) == "0.0.0.0");
    CHECK_EQ(format_ip4(0xFFFFFFFF, text, 16), 15u);
    CHECK(std::string(text) == "255.255.255.255");
    CHECK_EQ(format_ip4(0xFFFFFFFF, text, 15), 0u);
}

void parse_ip4_reads_dotted_decimal() {
    u32 address = 0;
    CHECK(parse_ip4("10.0.2.15", address));
    CHECK_EQ(address, 0x0A00020Fu);
    CHECK(parse_ip4("255.255.255.255", address));
    CHECK_EQ(address, 0xFFFFFFFFu);
    CHECK(parse_ip4("0.0.0.0", address));
    CHECK_EQ(address, 0u);
    for (const char* bad : {"", "10.0.2", "10.0.2.15.1", "256.0.0.1", "1..2.3", ".1.2.3",
                            "1.2.3.", "0001.1.1.1", " 1.2.3.4", "1.2.3.4 ", "a.b.c.d",
                            "1.2.3.-4"})
        CHECK(!parse_ip4(bad, address));
}

void netmask_prefix_counts_the_ones() {
    u32 prefix = 0;
    CHECK(netmask_prefix(0xFFFFFF00, prefix));
    CHECK_EQ(prefix, 24u);
    CHECK(!netmask_prefix(0xFF00FF00, prefix));
    CHECK(netmask_prefix(0xFFFFFFFF, prefix));
    CHECK_EQ(prefix, 32u);
    CHECK(netmask_prefix(0x80000000, prefix));
    CHECK_EQ(prefix, 1u);
    CHECK(netmask_prefix(0, prefix));
    CHECK_EQ(prefix, 0u);
}

void manual_settings_accept_a_host_address() {
    const IfaceSettings settings{true, AddressMode::Manual, 0x0A000232, 0xFFFFFF00,
                                 0x0A000202, 0x0A000203};
    CHECK(manual_settings_valid(settings));
    IfaceSettings without_gateway = settings;
    without_gateway.gateway = 0;
    CHECK(manual_settings_valid(without_gateway));
    without_gateway.dns = 0;
    CHECK(manual_settings_valid(without_gateway));
}

void manual_settings_reject_bad_fields() {
    const auto invalid = [](u32 address, u32 netmask, u32 gateway, u32 dns) {
        const IfaceSettings settings{true, AddressMode::Manual, address, netmask, gateway, dns};
        return !manual_settings_valid(settings);
    };
    CHECK(invalid(0x0A000232, 0xFF00FF00, 0x0A000202, 0x0A000203));
    CHECK(invalid(0x0A000232, 0xFFFFFFFE, 0x0A000202, 0x0A000203));
    CHECK(invalid(0x0A000200, 0xFFFFFF00, 0x0A000202, 0x0A000203));
    CHECK(invalid(0x0A0002FF, 0xFFFFFF00, 0x0A000202, 0x0A000203));
    CHECK(invalid(0x0A000232, 0xFFFFFF00, 0x0A000301, 0x0A000203));
    CHECK(invalid(0x0A000232, 0xFFFFFF00, 0x0A000232, 0x0A000203));
    CHECK(invalid(0x7F000001, 0xFF000000, 0, 0));
    CHECK(invalid(0xE0000001, 0xFFFFFF00, 0, 0));
    CHECK(invalid(0x0A000232, 0xFFFFFF00, 0x0A000202, 0xFFFFFFFF));
}

void format_mac_uses_lower_case_colons() {
    char mac[18];
    format_mac({0x52, 0x54, 0, 0x12, 0x34, 0x56}, mac);
    CHECK(std::string(mac) == "52:54:00:12:34:56");
}

void iface_names_match_the_log_lines() {
    CHECK(std::string(iface_name(Iface::Wired)) == "wired");
    CHECK(std::string(iface_name(Iface::Wireless)) == "wifi");
}

}

int main() {
    format_ip4_writes_dotted_decimal();
    parse_ip4_reads_dotted_decimal();
    netmask_prefix_counts_the_ones();
    manual_settings_accept_a_host_address();
    manual_settings_reject_bad_fields();
    format_mac_uses_lower_case_colons();
    iface_names_match_the_log_lines();
    return check::finish("test_net_types");
}
