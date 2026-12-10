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

// Host name lookups through lwIP's resolver, and what is known locally.
//
// A lookup that has to ask a server holds a slot until the answer comes. lwIP
// cannot be told to forget a question, so an abandoned slot stays taken until
// its callback runs, and the generation keeps a late answer from reaching
// whoever has the slot next.

#include "sockets_internal.hpp"

#include <lwip/dns.h>
#include <lwip/ip4_addr.h>
#include <lwip/netif.h>

namespace hombre::net::sock {

namespace {

constexpr u32 kMaxNameLength = 255;

struct Slot {
    u16 generation = 1;
    bool used = false;
    bool done = false;
    bool abandoned = false;
    u32 ip = 0;
};

Slot g_slots[kMaxLookups];

void free_lookup(Slot& slot) {
    const u16 next = static_cast<u16>(slot.generation + 1);
    slot = Slot{};
    slot.generation = next != 0 ? next : 1;
}

Slot* find_lookup(Lookup l) {
    if (l.slot >= kMaxLookups) {
        return nullptr;
    }
    Slot& slot = g_slots[l.slot];
    return slot.used && !slot.abandoned && slot.generation == l.generation ? &slot : nullptr;
}

u32 address_of(const ip_addr_t& a) {
    return lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(&a)));
}

void on_found(const char*, const ip_addr_t* address, void* arg) {
    const auto key = reinterpret_cast<u64>(arg);
    const u32 index = static_cast<u32>(key & 0xFF);
    if (index >= kMaxLookups) {
        return;
    }
    Slot& slot = g_slots[index];
    if (!slot.used || slot.generation != static_cast<u16>(key >> 8)) {
        return;
    }
    if (slot.abandoned) {
        free_lookup(slot);
        return;
    }
    slot.done = true;
    slot.ip = address != nullptr ? address_of(*address) : 0;
    detail::mark_lookup_changed(index);
}

bool resolver_set() {
    return !ip_addr_isany(dns_getserver(0));
}

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

// Without case, and with or without the final dot.
bool same_name(const char* name, const char* wanted) {
    while (*wanted != '\0') {
        if (lower(*name++) != *wanted++) {
            return false;
        }
    }
    return name[0] == '\0' || (name[0] == '.' && name[1] == '\0');
}

}

LookupState lookup_start(const char* name, Lookup& out, u32& ip) {
    ip = 0;
    u32 length = 0;
    while (name != nullptr && length <= kMaxNameLength && name[length] != '\0') {
        ++length;
    }
    if (length == 0 || length > kMaxNameLength) {
        return LookupState::Failed;
    }
    detail::Locked locked;
    if (!locked.ok()) {
        return LookupState::Failed;
    }
    if (!resolver_set()) {
        return LookupState::TryAgain;
    }
    u32 index = 0;
    while (index < kMaxLookups && g_slots[index].used) {
        ++index;
    }
    if (index == kMaxLookups) {
        return LookupState::TryAgain;
    }
    Slot& slot = g_slots[index];
    slot.used = true;
    const u64 key = index | (u64{slot.generation} << 8);
    ip_addr_t address;
    const err_t e = dns_gethostbyname(name, &address, on_found, reinterpret_cast<void*>(key));
    if (e == ERR_INPROGRESS) {
        out = Lookup{static_cast<u8>(index), slot.generation};
        return LookupState::Pending;
    }
    free_lookup(slot);
    if (e == ERR_OK) {
        ip = address_of(address);
        return LookupState::Found;
    }
    return e == ERR_MEM ? LookupState::TryAgain : LookupState::NotFound;
}

LookupState lookup_poll(Lookup l, u32& ip) {
    ip = 0;
    detail::Locked locked;
    Slot* slot = locked.ok() ? find_lookup(l) : nullptr;
    if (slot == nullptr) {
        return LookupState::Failed;
    }
    if (!slot->done) {
        return LookupState::Pending;
    }
    ip = slot->ip;
    free_lookup(*slot);
    return ip != 0 ? LookupState::Found : LookupState::NotFound;
}

void lookup_abandon(Lookup l) {
    detail::Locked locked;
    Slot* slot = locked.ok() ? find_lookup(l) : nullptr;
    if (slot == nullptr) {
        return;
    }
    if (slot->done) {
        free_lookup(*slot);
    } else {
        slot->abandoned = true;
    }
}

const char* host_name() {
    return "hombre";
}

bool local_name_address(const char* name, u32& ip) {
    if (name == nullptr) {
        return false;
    }
    if (same_name(name, "localhost")) {
        ip = 0x7F000001;
        return true;
    }
    if (!same_name(name, host_name())) {
        return false;
    }
    const u32 wired = primary_address();
    ip = wired != 0 ? wired : 0x7F000001;
    return true;
}

bool on_local_network(u32 ip) {
    if ((ip >> 24) == 127) {
        return true;
    }
    detail::Locked locked;
    if (!locked.ok()) {
        return false;
    }
    for (netif* n = netif_list; n != nullptr; n = n->next) {
        const u32 address = lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(n)));
        const u32 mask = lwip_ntohl(ip4_addr_get_u32(netif_ip4_netmask(n)));
        if (address != 0 && mask != 0 && (ip & mask) == (address & mask)) {
            return true;
        }
    }
    return false;
}

Summary summary() {
    Summary s;
    detail::Locked locked;
    if (!locked.ok()) {
        return s;
    }
    if (netif_default != nullptr) {
        const bool addressed = !ip4_addr_isany_val(*netif_ip4_addr(netif_default));
        s.interface_up = netif_is_up(netif_default) && addressed;
        s.broadcast = (netif_default->flags & NETIF_FLAG_BROADCAST) != 0;
        s.default_route = !ip4_addr_isany_val(*netif_ip4_gw(netif_default));
    }
    s.resolver = resolver_set();
    s.bytes_in = detail::g_bytes_in;
    s.bytes_out = detail::g_bytes_out;
    return s;
}

}
