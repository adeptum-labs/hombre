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

// Datagram sockets over lwIP's UDP pcbs. The queue shares the socket's pool
// block with the streams' ring, so a datagram that does not fit is dropped
// and counted, as a full network would. A local destination is answered only
// by bsdsocket's own sockets, never by another user of the stack.

#include "sockets_internal.hpp"

#include "bsd_abi.hpp"

#include <lwip/def.h>
#include <lwip/ip4_addr.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/udp.h>

#include <cstring>

namespace hombre::net::sock::detail {

// Totals for the network summary, beside the stream sockets' own.
u64 g_bytes_in = 0;
u64 g_bytes_out = 0;

namespace {

constexpr u32 kMaxDatagramBytes = 65507;
constexpr u32 kDatagramOverhead = 64;

u32 host_ip(const ip_addr_t& address) {
    return lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(&address)));
}

ip4_addr_t lwip_ip(u32 ip) {
    ip4_addr_t address;
    ip4_addr_set_u32(&address, lwip_htonl(ip));
    return address;
}

u32 index_of(const Record& r) {
    return static_cast<u32>(&r - g_records);
}

bool reserved_port(u16 port) {
    for (u16 candidate : kReservedUdpPorts) {
        if (candidate == port) {
            return true;
        }
    }
    return false;
}

bool broadcast_destination(u32 ip) {
    if (ip == 0xFFFFFFFF) {
        return true;
    }
    if (netif_default == nullptr) {
        return false;
    }
    const u32 address = lwip_ntohl(ip4_addr_get_u32(netif_ip4_addr(netif_default)));
    const u32 netmask = lwip_ntohl(ip4_addr_get_u32(netif_ip4_netmask(netif_default)));
    return ip != address && ip == (address | ~netmask);
}

void on_datagram(void* arg, udp_pcb*, pbuf* p, const ip_addr_t* address, u16_t port) {
    Record* const r = static_cast<Record*>(arg);
    if (r != nullptr && p != nullptr && !r->shut_read) {
        DatagramInfo info{};
        info.length = p->tot_len;
        info.from_ip = host_ip(*address);
        info.from_port = port;
        u8* const data = r->queue.reserve(info);
        if (data == nullptr) {
            r->queue.count_drop();
        } else {
            pbuf_copy_partial(p, data, p->tot_len, 0);
            r->queue.commit();
        }
        mark_changed(index_of(*r));
    }
    if (p != nullptr) {
        pbuf_free(p);
    }
}

}

int udp_open(Record& r) {
    // The record's queue already lies over its share of the socket pool.
    udp_pcb* const pcb = udp_new();
    if (pcb == nullptr) {
        return bsd::kENOBUFS;
    }
    pcb->tos = r.type_of_service;
    pcb->ttl = r.time_to_live;
    r.udp = pcb;
    udp_recv(pcb, on_datagram, &r);
    return 0;
}

void udp_close(Record& r) {
    udp_pcb* const pcb = r.udp;
    r.udp = nullptr;
    if (pcb == nullptr) {
        return;
    }
    udp_recv(pcb, nullptr, nullptr);
    udp_remove(pcb);
}

int udp_bind(Record& r, Endpoint at) {
    if (reserved_port(at.port)) {
        return bsd::kEACCES;
    }
    if (at.ip != 0 && !local_destination(at.ip)) {
        return bsd::kEADDRNOTAVAIL;
    }
    if (r.udp == nullptr || r.local.port != 0) {
        return bsd::kEINVAL;
    }
    if (r.reuse) {
        ip_set_option(r.udp, SOF_REUSEADDR);
    }
    const ip4_addr_t ip = lwip_ip(at.ip);
    const err_t e = udp_bind(r.udp, &ip, at.port);
    if (e != ERR_OK) {
        return errno_of(e);
    }
    r.local = Endpoint{at.ip, r.udp->local_port};
    return 0;
}

int udp_connect(Record& r, Endpoint to) {
    if (r.udp == nullptr) {
        return bsd::kEINVAL;
    }
    if (to.ip == 0 && to.port == 0) {
        udp_disconnect(r.udp);
        r.connected = false;
        r.peer = Endpoint{};
        return 0;
    }
    const ip4_addr_t ip = lwip_ip(to.ip);
    const err_t e = udp_connect(r.udp, &ip, to.port);
    if (e != ERR_OK) {
        return errno_of(e);
    }
    r.connected = true;
    r.peer = to;
    r.local = Endpoint{host_ip(r.udp->local_ip), r.udp->local_port};
    return 0;
}

int udp_send_to(Record& r, const u8* data, u32 len, const Endpoint* to, u32& sent) {
    sent = 0;
    if (r.udp == nullptr) {
        return bsd::kEINVAL;
    }
    if (to == nullptr && !r.connected) {
        return bsd::kEDESTADDRREQ;
    }
    if (len > kMaxDatagramBytes) {
        return bsd::kEMSGSIZE;
    }
    const Endpoint destination = to != nullptr ? *to : r.peer;
    if (broadcast_destination(destination.ip) && !r.broadcast) {
        return bsd::kEACCES;
    }
    // A local port is reachable only where one of these sockets answers it.
    if (local_destination(destination.ip) && !bsd_bound(Kind::Datagram, destination)) {
        sent = len;
        return 0;
    }
    if (!heap_has_room(len + kDatagramOverhead)) {
        return bsd::kENOBUFS;
    }
    pbuf* const p = pbuf_alloc(PBUF_TRANSPORT, static_cast<u16>(len), PBUF_RAM);
    if (p == nullptr) {
        return bsd::kENOBUFS;
    }
    if (len != 0 && pbuf_take(p, data, static_cast<u16>(len)) != ERR_OK) {
        pbuf_free(p);
        return bsd::kENOBUFS;
    }
    err_t e;
    if (to != nullptr) {
        const ip4_addr_t ip = lwip_ip(destination.ip);
        e = udp_sendto(r.udp, p, &ip, destination.port);
    } else {
        e = udp_send(r.udp, p);
    }
    pbuf_free(p);
    // A first send makes lwIP pick the port, and replies must find it.
    r.local.port = r.udp->local_port;
    if (e != ERR_OK) {
        return errno_of(e);
    }
    sent = len;
    g_bytes_out += len;
    return 0;
}

int udp_receive_from(Record& r, u8* out, u32 len, bool peek, u32& got, u32& whole,
                     Endpoint& from) {
    got = 0;
    whole = 0;
    DatagramInfo info{};
    const u8* data = nullptr;
    if (!r.queue.front(info, data)) {
        return bsd::kEWOULDBLOCK;
    }
    whole = info.length;
    got = len < info.length ? len : info.length;
    if (got != 0) {
        std::memcpy(out, data, got);
    }
    from = Endpoint{info.from_ip, info.from_port};
    if (!peek) {
        r.queue.pop();
        g_bytes_in += info.length;
    }
    return 0;
}

u32 udp_readiness(const Record& r) {
    return kCanWrite | (r.queue.empty() ? 0 : kCanRead);
}

u32 udp_readable(const Record& r) {
    DatagramInfo info{};
    const u8* data = nullptr;
    return r.queue.front(info, data) ? info.length : 0;
}

int udp_shutdown(Record& r, u32 how) {
    if (how != 1) {
        r.shut_read = true;
        r.queue.clear();
    }
    if (how != 0) {
        r.shut_write = true;
    }
    mark_changed(index_of(r));
    return 0;
}

}
