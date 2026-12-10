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
#include "net/netdb_table.hpp"

#include <cstring>
#include <string>

using namespace hombre::net::netdb;
using hombre::i32;
using hombre::u32;

namespace {

void services_match_names_aliases_and_protocols() {
    const Service* http = find_service("http", "tcp");
    CHECK(http != nullptr);
    CHECK_EQ(http->port, 80);
    const Service* www = find_service("www", nullptr);
    CHECK(www != nullptr);
    CHECK_EQ(www->port, 80);
    CHECK(find_service("http", "udp") == nullptr);
    const Service* domain = find_service("domain", "udp");
    CHECK(domain != nullptr);
    CHECK(std::string(domain->proto) == "udp");
    CHECK(find_service("HTTP", "tcp") == nullptr);
    CHECK(find_service("no-such-service", nullptr) == nullptr);
}

void services_by_port_return_the_first_match() {
    const Service* auth = find_service_port(113, "tcp");
    CHECK(auth != nullptr);
    CHECK(std::string(auth->name) == "auth");
    const Service* domain = find_service_port(53, nullptr);
    CHECK(domain != nullptr);
    CHECK(std::string(domain->proto) == "tcp");
    CHECK(find_service_port(1, nullptr) == nullptr);
}

void protocols_match_names_aliases_and_numbers() {
    const Protocol* udp = find_protocol("UDP");
    CHECK(udp != nullptr);
    CHECK_EQ(udp->number, 17);
    const Protocol* tcp = find_protocol_number(6);
    CHECK(tcp != nullptr);
    CHECK(std::string(tcp->name) == "tcp");
    CHECK(find_protocol_number(99) == nullptr);
}

void networks_match_names_and_numbers() {
    const Network* loopback = find_network("loopback");
    CHECK(loopback != nullptr);
    CHECK_EQ(loopback->number, 127u);
    CHECK(find_network_number(127, 2) != nullptr);
    CHECK(find_network_number(127, 10) == nullptr);
}

void error_texts_cover_known_and_unknown_codes() {
    CHECK(std::string(errno_text(61)) == "Connection refused");
    CHECK(std::string(errno_text(999)) == "Unknown error");
    CHECK(std::string(herrno_text(1)) == "Unknown host");
    CHECK(std::string(herrno_text(99)) == "Unknown resolver error");
    CHECK(std::strncmp(gai_text(-2), "hostname nor", 12) == 0);
    CHECK(std::string(gai_text(99)) == "Unknown error");
}

void table_texts_stay_short() {
    for (u32 i = 0; i < kServiceCount; ++i) {
        CHECK(std::strlen(kServices[i].name) < 32);
        CHECK(std::strlen(kServices[i].proto) < 32);
        for (const char* alias : kServices[i].aliases) {
            if (alias != nullptr) {
                CHECK(std::strlen(alias) < 32);
            }
        }
    }
    for (u32 i = 0; i < kProtocolCount; ++i) {
        CHECK(std::strlen(kProtocols[i].name) < 32);
        for (const char* alias : kProtocols[i].aliases) {
            if (alias != nullptr) {
                CHECK(std::strlen(alias) < 32);
            }
        }
    }
    for (u32 i = 0; i < kNetworkCount; ++i) {
        CHECK(std::strlen(kNetworks[i].name) < 32);
        for (const char* alias : kNetworks[i].aliases) {
            if (alias != nullptr) {
                CHECK(std::strlen(alias) < 32);
            }
        }
    }
    for (i32 code = 0; code <= 78; ++code) {
        CHECK(std::strlen(errno_text(code)) < 64);
    }
    for (i32 code = -1; code <= 4; ++code) {
        CHECK(std::strlen(herrno_text(code)) < 64);
    }
    for (i32 code = 0; code >= -13; --code) {
        CHECK(std::strlen(gai_text(code)) < 64);
    }
}

}

int main() {
    services_match_names_aliases_and_protocols();
    services_by_port_return_the_first_match();
    protocols_match_names_aliases_and_numbers();
    networks_match_names_and_numbers();
    error_texts_cover_known_and_unknown_codes();
    table_texts_stay_short();
    return check::finish("test_netdb_table");
}
