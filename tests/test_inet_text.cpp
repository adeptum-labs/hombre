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
#include "net/inet_text.hpp"

#include <initializer_list>
#include <string>

using hombre::u16;
using hombre::u32;
using namespace hombre::net::text;

namespace {

void inet_aton_reads_one_to_four_parts() {
    u32 address = 0;
    CHECK(parse_inet_aton("10.0.2.15", address));
    CHECK_EQ(address, 0x0A00020Fu);
    CHECK(parse_inet_aton("127.1", address));
    CHECK_EQ(address, 0x7F000001u);
    CHECK(parse_inet_aton("1.2.3", address));
    CHECK_EQ(address, 0x01020003u);
    CHECK(parse_inet_aton("1.16777215", address));
    CHECK_EQ(address, 0x01FFFFFFu);
    CHECK(parse_inet_aton("4294967295", address));
    CHECK_EQ(address, 0xFFFFFFFFu);
}

void inet_aton_reads_octal_and_hex_parts() {
    u32 address = 0;
    CHECK(parse_inet_aton("0x7f.1", address));
    CHECK_EQ(address, 0x7F000001u);
    CHECK(parse_inet_aton("010.0.0.1", address));
    CHECK_EQ(address, 0x08000001u);
    CHECK(parse_inet_aton("0X7F", address));
    CHECK_EQ(address, 0x0000007Fu);
}

void inet_aton_allows_one_trailing_space() {
    u32 address = 0;
    CHECK(parse_inet_aton("1.2.3.4 junk", address));
    CHECK_EQ(address, 0x01020304u);
    CHECK(parse_inet_aton("1.2.3.4\tjunk", address));
    CHECK_EQ(address, 0x01020304u);
    CHECK(parse_inet_aton("1.2.3.4\n", address));
    CHECK_EQ(address, 0x01020304u);
}

void inet_aton_rejects_out_of_range_and_malformed() {
    u32 address = 0;
    for (const char* bad : {"1.16777216", "4294967296", "256.1.1.1", "1.2.3.4.5", "1..2", "",
                            "1.2.3.4x", "08"})
        CHECK(!parse_inet_aton(bad, address));
}

void inet_network_packs_parts_from_the_right() {
    CHECK_EQ(parse_inet_network("10"), 0x0Au);
    CHECK_EQ(parse_inet_network("10.1"), 0x0A01u);
    CHECK_EQ(parse_inet_network("128.10.0"), 0x800A00u);
    CHECK_EQ(parse_inet_network("0x7f"), 0x7Fu);
    CHECK_EQ(parse_inet_network("127"), 0x7Fu);
}

void inet_network_rejects_bad_text() {
    for (const char* bad : {"256", "1.2.3.4.5", ""})
        CHECK_EQ(parse_inet_network(bad), 0xFFFFFFFFu);
}

void dotted_quad_reads_four_decimal_octets() {
    u32 address = 0;
    CHECK(parse_dotted_quad("192.168.1.1", address));
    CHECK_EQ(address, 0xC0A80101u);
    CHECK(parse_dotted_quad("0.0.0.0", address));
    CHECK_EQ(address, 0u);
}

void dotted_quad_rejects_non_canonical_octets() {
    u32 address = 0;
    for (const char* bad : {"192.168.01.1", "1.2.3", "1.2.3.256", " 1.2.3.4", "1.2.3.4 ",
                            "0x1.2.3.4"})
        CHECK(!parse_dotted_quad(bad, address));
}

void format_dotted_writes_the_octets_in_order() {
    char text[16];
    CHECK_EQ(format_dotted(0xC0A80101u, text), 11u);
    CHECK(std::string(text) == "192.168.1.1");
    CHECK_EQ(format_dotted(0xFFFFFFFFu, text), 15u);
    CHECK(std::string(text) == "255.255.255.255");
}

void classful_parts_split_network_and_host() {
    CHECK_EQ(lna_of(0x0A01020Fu), 0x0001020Fu);
    CHECK_EQ(net_of(0x0A01020Fu), 0x0Au);
    CHECK_EQ(lna_of(0x8C010203u), 0x0203u);
    CHECK_EQ(net_of(0x8C010203u), 0x8C01u);
    CHECK_EQ(lna_of(0xC0A80101u), 0x01u);
    CHECK_EQ(net_of(0xC0A80101u), 0xC0A801u);
    CHECK_EQ(net_of(0xE0000001u), 0xE00000u);
}

void make_addr_joins_network_and_host() {
    CHECK_EQ(make_addr(0x0Au, 0x01020Fu), 0x0A01020Fu);
    CHECK_EQ(make_addr(0x8C01u, 0x0203u), 0x8C010203u);
    CHECK_EQ(make_addr(0xC0A801u, 0x01u), 0xC0A80101u);
}

void parse_port_reads_plain_decimal() {
    u16 port = 0;
    CHECK(parse_port("80", port));
    CHECK_EQ(port, 80);
    CHECK(parse_port("65535", port));
    CHECK_EQ(port, 65535);
    for (const char* bad : {"65536", "", "-1", "8 0", "http"})
        CHECK(!parse_port(bad, port));
}

}

int main() {
    inet_aton_reads_one_to_four_parts();
    inet_aton_reads_octal_and_hex_parts();
    inet_aton_allows_one_trailing_space();
    inet_aton_rejects_out_of_range_and_malformed();
    inet_network_packs_parts_from_the_right();
    inet_network_rejects_bad_text();
    dotted_quad_reads_four_decimal_octets();
    dotted_quad_rejects_non_canonical_octets();
    format_dotted_writes_the_octets_in_order();
    classful_parts_split_network_and_host();
    make_addr_joins_network_and_host();
    parse_port_reads_plain_decimal();
    return check::finish("test_inet_text");
}
