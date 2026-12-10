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

#include "netdb_table.hpp"

#include <cstring>

namespace hombre::net::netdb {

const Service kServices[] = {
    {"echo", 7, "tcp", {nullptr, nullptr, nullptr}},
    {"echo", 7, "udp", {nullptr, nullptr, nullptr}},
    {"discard", 9, "tcp", {"sink", "null", nullptr}},
    {"discard", 9, "udp", {"sink", "null", nullptr}},
    {"daytime", 13, "tcp", {nullptr, nullptr, nullptr}},
    {"daytime", 13, "udp", {nullptr, nullptr, nullptr}},
    {"ftp-data", 20, "tcp", {nullptr, nullptr, nullptr}},
    {"ftp", 21, "tcp", {nullptr, nullptr, nullptr}},
    {"ssh", 22, "tcp", {nullptr, nullptr, nullptr}},
    {"telnet", 23, "tcp", {nullptr, nullptr, nullptr}},
    {"smtp", 25, "tcp", {"mail", nullptr, nullptr}},
    {"time", 37, "tcp", {"timserver", nullptr, nullptr}},
    {"time", 37, "udp", {"timserver", nullptr, nullptr}},
    {"domain", 53, "tcp", {nullptr, nullptr, nullptr}},
    {"domain", 53, "udp", {nullptr, nullptr, nullptr}},
    {"bootps", 67, "udp", {nullptr, nullptr, nullptr}},
    {"bootpc", 68, "udp", {nullptr, nullptr, nullptr}},
    {"tftp", 69, "udp", {nullptr, nullptr, nullptr}},
    {"gopher", 70, "tcp", {nullptr, nullptr, nullptr}},
    {"finger", 79, "tcp", {nullptr, nullptr, nullptr}},
    {"http", 80, "tcp", {"www", nullptr, nullptr}},
    {"pop3", 110, "tcp", {"pop-3", nullptr, nullptr}},
    {"auth", 113, "tcp", {"ident", "tap", nullptr}},
    {"nntp", 119, "tcp", {"readnews", "untp", nullptr}},
    {"ntp", 123, "udp", {nullptr, nullptr, nullptr}},
    {"imap", 143, "tcp", {"imap2", nullptr, nullptr}},
    {"snmp", 161, "udp", {nullptr, nullptr, nullptr}},
    {"irc", 194, "tcp", {nullptr, nullptr, nullptr}},
    {"ldap", 389, "tcp", {nullptr, nullptr, nullptr}},
    {"https", 443, "tcp", {nullptr, nullptr, nullptr}},
    {"submission", 587, "tcp", {nullptr, nullptr, nullptr}},
    {"ldaps", 636, "tcp", {nullptr, nullptr, nullptr}},
    {"imaps", 993, "tcp", {nullptr, nullptr, nullptr}},
    {"pop3s", 995, "tcp", {nullptr, nullptr, nullptr}},
    {"socks", 1080, "tcp", {nullptr, nullptr, nullptr}},
    {"ircd", 6667, "tcp", {nullptr, nullptr, nullptr}},
    {"http-alt", 8080, "tcp", {"webcache", nullptr, nullptr}},
};
const u32 kServiceCount = sizeof(kServices) / sizeof(kServices[0]);

const Protocol kProtocols[] = {
    {"ip", 0, {"IP", nullptr}},
    {"icmp", 1, {"ICMP", nullptr}},
    {"igmp", 2, {"IGMP", nullptr}},
    {"tcp", 6, {"TCP", nullptr}},
    {"udp", 17, {"UDP", nullptr}},
    {"raw", 255, {"RAW", nullptr}},
};
const u32 kProtocolCount = sizeof(kProtocols) / sizeof(kProtocols[0]);

const Network kNetworks[] = {
    {"loopback", 127, {"loopback-net", nullptr}},
};
const u32 kNetworkCount = sizeof(kNetworks) / sizeof(kNetworks[0]);

namespace {

struct CodeText {
    i32 code;
    const char* text;
};

constexpr CodeText kErrnoTexts[] = {
    {0, "No error"},
    {1, "Operation not permitted"},
    {4, "Interrupted system call"},
    {9, "Bad file descriptor"},
    {12, "Cannot allocate memory"},
    {13, "Permission denied"},
    {14, "Bad address"},
    {22, "Invalid argument"},
    {23, "Too many open files in system"},
    {24, "Too many open files"},
    {28, "No space left on device"},
    {32, "Broken pipe"},
    {34, "Result too large"},
    {35, "Resource temporarily unavailable"},
    {36, "Operation now in progress"},
    {37, "Operation already in progress"},
    {38, "Socket operation on non-socket"},
    {39, "Destination address required"},
    {40, "Message too long"},
    {41, "Protocol wrong type for socket"},
    {42, "Protocol not available"},
    {43, "Protocol not supported"},
    {44, "Socket type not supported"},
    {45, "Operation not supported"},
    {46, "Protocol family not supported"},
    {47, "Address family not supported by protocol family"},
    {48, "Address already in use"},
    {49, "Can't assign requested address"},
    {50, "Network is down"},
    {51, "Network is unreachable"},
    {52, "Network dropped connection on reset"},
    {53, "Software caused connection abort"},
    {54, "Connection reset by peer"},
    {55, "No buffer space available"},
    {56, "Socket is already connected"},
    {57, "Socket is not connected"},
    {58, "Can't send after socket shutdown"},
    {60, "Operation timed out"},
    {61, "Connection refused"},
    {63, "File name too long"},
    {64, "Host is down"},
    {65, "No route to host"},
    {78, "Function not implemented"},
};

constexpr CodeText kHerrnoTexts[] = {
    {-1, "Resolver internal error"},
    {0, "Resolver Error 0 (no error)"},
    {1, "Unknown host"},
    {2, "Host name lookup failure"},
    {3, "Unknown server error"},
    {4, "No address associated with name"},
};

constexpr CodeText kGaiTexts[] = {
    {0, "Success"},
    {-1, "Invalid value for ai_flags"},
    {-2, "hostname nor servname provided, or not known"},
    {-3, "Temporary failure in name resolution"},
    {-4, "Non-recoverable failure in name resolution"},
    {-5, "No address associated with hostname"},
    {-6, "ai_family not supported"},
    {-7, "ai_socktype not supported"},
    {-8, "servname not supported for ai_socktype"},
    {-9, "Address family for hostname not supported"},
    {-10, "Memory allocation failure"},
    {-11, "System error returned in errno"},
    {-12, "Invalid value for hints"},
    {-13, "Resolved protocol is unknown"},
};

constexpr i32 kAfInet = 2;

bool same(const char* a, const char* b) {
    return a != nullptr && b != nullptr && std::strcmp(a, b) == 0;
}

template <u32 N>
bool names(const char* name, const char* const (&aliases)[N]) {
    for (u32 i = 0; i < N; ++i) {
        if (same(name, aliases[i])) {
            return true;
        }
    }
    return false;
}

template <u32 N>
const char* text_of(const CodeText (&texts)[N], i32 code, const char* fallback) {
    for (u32 i = 0; i < N; ++i) {
        if (texts[i].code == code) {
            return texts[i].text;
        }
    }
    return fallback;
}

}

const Service* find_service(const char* name, const char* proto) {
    for (u32 i = 0; i < kServiceCount; ++i) {
        const Service& service = kServices[i];
        if ((same(name, service.name) || names(name, service.aliases)) &&
            (proto == nullptr || same(proto, service.proto))) {
            return &service;
        }
    }
    return nullptr;
}

const Service* find_service_port(u16 port, const char* proto) {
    for (u32 i = 0; i < kServiceCount; ++i) {
        const Service& service = kServices[i];
        if (service.port == port && (proto == nullptr || same(proto, service.proto))) {
            return &service;
        }
    }
    return nullptr;
}

const Protocol* find_protocol(const char* name) {
    for (u32 i = 0; i < kProtocolCount; ++i) {
        const Protocol& protocol = kProtocols[i];
        if (same(name, protocol.name) || names(name, protocol.aliases)) {
            return &protocol;
        }
    }
    return nullptr;
}

const Protocol* find_protocol_number(i32 number) {
    for (u32 i = 0; i < kProtocolCount; ++i) {
        if (kProtocols[i].number == number) {
            return &kProtocols[i];
        }
    }
    return nullptr;
}

const Network* find_network(const char* name) {
    for (u32 i = 0; i < kNetworkCount; ++i) {
        const Network& network = kNetworks[i];
        if (same(name, network.name) || names(name, network.aliases)) {
            return &network;
        }
    }
    return nullptr;
}

const Network* find_network_number(u32 net, i32 type) {
    if (type != kAfInet) {
        return nullptr;
    }
    for (u32 i = 0; i < kNetworkCount; ++i) {
        if (kNetworks[i].number == net) {
            return &kNetworks[i];
        }
    }
    return nullptr;
}

const char* errno_text(i32 code) {
    return text_of(kErrnoTexts, code, "Unknown error");
}

const char* herrno_text(i32 code) {
    return text_of(kHerrnoTexts, code, "Unknown resolver error");
}

const char* gai_text(i32 code) {
    return text_of(kGaiTexts, code, "Unknown error");
}

}
