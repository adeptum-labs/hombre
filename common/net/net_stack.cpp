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

#include "net_stack.hpp"

#include "../format.hpp"
#include "../random.hpp"
#include "port.hpp"

#include <lwip/opt.h>
#include <lwip/def.h>
#include <lwip/dhcp.h>
#include <lwip/dns.h>
#include <lwip/etharp.h>
#include <lwip/init.h>
#include <lwip/netif.h>
#include <lwip/pbuf.h>
#include <lwip/timeouts.h>
#include <lwip_port.h>

namespace hombre::net {
namespace {

constexpr u32 kCardNameBytes = 16;
constexpr u32 kLineBytes = 96;
constexpr u32 kFrameBufferBytes = 1536;
constexpr u16 kEthernetHeaderBytes = 14;

struct Slot {
    struct netif netif{};
    NetDevice device{};
    IfaceSettings settings{};
    LinkStatus link{};
    bool attached = false;
    char card[kCardNameBytes]{};
    bool address_logged = false;
    u32 logged_address = 0;
    u32 logged_netmask = 0;
    u32 logged_gateway = 0;
    AddressMode logged_mode = AddressMode::Automatic;
    u32 seen_address = 0;
    u32 seen_gateway = 0;
    bool gateway_answers = false;
    bool gateway_asked = false;
    u64 gateway_ask_ms = 0;
    u64 rx_frames = 0, tx_frames = 0, rx_dropped = 0, tx_dropped = 0;
};

Slot slots[kIfaceCount];
bool ready = false;
alignas(8) u8 transmit_buffer[kFrameBufferBytes];

struct Line {
    char text[kLineBytes]{};
    u32 length = 0;

    Line& add(const char* part) {
        while (*part != '\0' && length + 1 < sizeof(text)) text[length++] = *part++;
        text[length] = '\0';
        return *this;
    }

    Line& number(u64 value) {
        char digits[24]{};
        format_u64(digits, sizeof(digits), value, 10);
        return add(digits);
    }

    Line& ip4(u32 address) {
        char dotted[16]{};
        format_ip4(address, dotted, sizeof(dotted));
        return add(dotted);
    }

    Line& mac(const u8 (&address)[kMacBytes]) {
        char text_mac[18]{};
        format_mac(address, text_mac);
        return add(text_mac);
    }

    void send() const {
        const auto log = port_hooks().log;
        if (log != nullptr) log(text);
    }
};

bool iface_known(Iface iface) {
    return static_cast<u32>(iface) < kIfaceCount;
}

Slot& slot_for(Iface iface) {
    return slots[static_cast<u32>(iface)];
}

void copy_card_name(char (&dest)[kCardNameBytes], const char* source) {
    u32 at = 0;
    while (source != nullptr && source[at] != '\0' && at + 1 < sizeof(dest)) {
        dest[at] = source[at];
        ++at;
    }
    dest[at] = '\0';
}

u64 now_ms() {
    const auto now = port_hooks().now_us;
    return now != nullptr ? now() / 1000 : 0;
}

// Addresses are in host order everywhere outside lwIP, which holds them in
// network order.
ip4_addr_t to_lwip(u32 address) {
    ip4_addr_t out{};
    out.addr = lwip_htonl(address);
    return out;
}

u32 from_lwip(const ip4_addr_t* address) {
    return lwip_ntohl(address->addr);
}

void clear_gateway_answer(Slot& slot) {
    slot.gateway_answers = false;
    slot.gateway_asked = false;
    slot.gateway_ask_ms = 0;
    etharp_cleanup_netif(&slot.netif);
}

void log_link_up(Iface iface, const LinkStatus& link) {
    Line line;
    line.add("net: ").add(iface_name(iface)).add(" link up");
    if (link.mbps != 0) {
        line.add(" ").number(link.mbps).add(" Mbit/s ").add(link.full_duplex ? "full" : "half");
        line.add(" duplex");
    }
    line.send();
}

void log_link_down(Iface iface) {
    Line line;
    line.add("net: ").add(iface_name(iface)).add(" link down").send();
}

void log_off(Iface iface) {
    Line line;
    line.add("net: ").add(iface_name(iface)).add(" off").send();
}

void log_asking(Iface iface) {
    Line line;
    line.add("net: ").add(iface_name(iface)).add(" asking for an address").send();
}

void log_address(Iface iface, u32 address, u32 netmask, u32 gateway, AddressMode mode) {
    u32 prefix = 0;
    netmask_prefix(netmask, prefix);
    Line line;
    line.add("net: ").add(iface_name(iface)).add(" address ").ip4(address);
    line.add("/").number(prefix);
    if (gateway != 0) line.add(" gateway ").ip4(gateway);
    line.add(mode == AddressMode::Automatic ? " by DHCP" : " manual");
    line.send();
}

void log_gateway_answer(Iface iface, u32 gateway, const u8 (&mac)[kMacBytes]) {
    Line line;
    line.add("net: ").add(iface_name(iface)).add(" gateway ").ip4(gateway);
    line.add(" answers from ").mac(mac).send();
}

void log_default(Iface iface) {
    Line line;
    line.add("net: default route via ").add(iface_name(iface)).send();
}

err_t transmit_frame(struct netif* netif, struct pbuf* p) {
    auto& slot = *static_cast<Slot*>(netif->state);
    const u32 bytes = p->tot_len;
    if (bytes > sizeof(transmit_buffer)) return ERR_BUF;
    const u16 copied = pbuf_copy_partial(p, transmit_buffer, static_cast<u16>(bytes), 0);
    if (copied != bytes) return ERR_BUF;
    if (!slot.device.transmit(slot.device.ctx, transmit_buffer, bytes)) {
        ++slot.tx_dropped;
        return ERR_IF;
    }
    ++slot.tx_frames;
    return ERR_OK;
}

err_t prepare_netif(struct netif* netif) {
    auto& slot = *static_cast<Slot*>(netif->state);
    netif->hwaddr_len = kMacBytes;
    for (u32 i = 0; i < kMacBytes; ++i) netif->hwaddr[i] = slot.device.mac[i];
    netif->mtu = 1500;
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    netif->output = &etharp_output;
    netif->linkoutput = &transmit_frame;
    netif_set_hostname(netif, "hombre");
    return ERR_OK;
}

// DHCP names the server itself when a lease arrives.
void use_slot_dns(const Slot& slot) {
    if (slot.settings.mode != AddressMode::Manual) return;
    const ip_addr_t dns = to_lwip(slot.settings.dns);
    dns_setserver(0, &dns);
}

void apply_settings(Slot& slot, Iface iface) {
    clear_gateway_answer(slot);
    const auto& settings = slot.settings;
    if (!settings.enabled) {
        dhcp_release_and_stop(&slot.netif);
        ip4_addr_t zero{};
        netif_set_addr(&slot.netif, &zero, &zero, &zero);
        netif_set_down(&slot.netif);
        slot.address_logged = false;
        log_off(iface);
        return;
    }
    if (settings.mode == AddressMode::Automatic) {
        dhcp_release_and_stop(&slot.netif);
        ip4_addr_t zero{};
        netif_set_addr(&slot.netif, &zero, &zero, &zero);
        netif_set_up(&slot.netif);
        dhcp_start(&slot.netif);
        slot.address_logged = false;
        log_asking(iface);
        return;
    }
    dhcp_release_and_stop(&slot.netif);
    const ip4_addr_t address = to_lwip(settings.address);
    const ip4_addr_t netmask = to_lwip(settings.netmask);
    const ip4_addr_t gateway = to_lwip(settings.gateway);
    netif_set_addr(&slot.netif, &address, &netmask, &gateway);
    netif_set_up(&slot.netif);
    if (netif_default == &slot.netif) use_slot_dns(slot);
}

IfaceState state_of(Slot& slot) {
    if (!slot.attached) return IfaceState::NoCard;
    if (!slot.settings.enabled) return IfaceState::Off;
    if (!slot.link.up) return IfaceState::NoLink;
    if (netif_ip4_addr(&slot.netif)->addr == 0) return IfaceState::Configuring;
    return IfaceState::Up;
}

// Wired has the first claim on the default route, then WiFi. When neither
// can carry traffic the default stays where it is.
void update_default() {
    for (u32 i = 0; i < kIfaceCount; ++i) {
        auto& slot = slots[i];
        if (state_of(slot) != IfaceState::Up) continue;
        if (netif_default == &slot.netif) return;
        netif_set_default(&slot.netif);
        use_slot_dns(slot);
        log_default(static_cast<Iface>(i));
        return;
    }
}

void service_slot(Slot& slot, Iface iface) {
    const LinkStatus link = slot.device.service(slot.device.ctx);
    const bool was_up = slot.link.up;
    slot.link = link;
    if (link.up == was_up) return;
    if (!link.up) {
        netif_set_link_down(&slot.netif);
        clear_gateway_answer(slot);
        log_link_down(iface);
        return;
    }
    netif_set_link_up(&slot.netif);
    log_link_up(iface, link);
}

void receive_frames(Slot& slot) {
    const bool accept = slot.settings.enabled && slot.link.up;
    for (u32 frame = 0; frame < kFramesPerPoll; ++frame) {
        struct pbuf* p = pbuf_alloc(PBUF_RAW, PBUF_POOL_BUFSIZE, PBUF_POOL);
        if (p == nullptr) return;
        const u32 bytes =
            slot.device.receive(slot.device.ctx, static_cast<u8*>(p->payload), p->len);
        if (bytes == 0) {
            pbuf_free(p);
            return;
        }
        if (bytes < kEthernetHeaderBytes || bytes > kMaxFrameBytes || bytes > p->len || !accept) {
            ++slot.rx_dropped;
            pbuf_free(p);
            continue;
        }
        pbuf_realloc(p, static_cast<u16>(bytes));
        ++slot.rx_frames;
        // Mixed into the generator, credited nothing: the sender picks the
        // time.
        u64 value = bytes;
        const auto* head = static_cast<const u8*>(p->payload);
        for (u32 i = 0; i < 8; ++i) {
            value = value << 8 ^ head[kEthernetHeaderBytes - 8 + i];
        }
        random::add_event(random::Source::Network, value);
        // A frame the stack refuses stays the caller's to free.
        if (slot.netif.input(p, &slot.netif) != ERR_OK) pbuf_free(p);
    }
}

void check_gateway(Slot& slot, Iface iface, u32 gateway, u64 now) {
    const bool up = slot.settings.enabled && slot.link.up &&
                    netif_ip4_addr(&slot.netif)->addr != 0;
    if (!up || gateway == 0) {
        slot.gateway_answers = false;
        slot.gateway_asked = false;
        return;
    }
    if (slot.gateway_answers) return;
    const ip4_addr_t gateway_address = to_lwip(gateway);
    struct eth_addr* mac = nullptr;
    const ip4_addr_t* found = nullptr;
    if (etharp_find_addr(&slot.netif, &gateway_address, &mac, &found) >= 0 && mac != nullptr) {
        slot.gateway_answers = true;
        log_gateway_answer(iface, gateway, mac->addr);
        return;
    }
    if (!slot.gateway_asked || now - slot.gateway_ask_ms >= kGatewayRetryMs) {
        etharp_query(&slot.netif, &gateway_address, nullptr);
        slot.gateway_ask_ms = now;
        slot.gateway_asked = true;
    }
}

void update_slot(Slot& slot, Iface iface, u64 now) {
    const u32 address = from_lwip(netif_ip4_addr(&slot.netif));
    const u32 netmask = from_lwip(netif_ip4_netmask(&slot.netif));
    const u32 gateway = from_lwip(netif_ip4_gw(&slot.netif));
    if (address != slot.seen_address || gateway != slot.seen_gateway) {
        clear_gateway_answer(slot);
        slot.seen_address = address;
        slot.seen_gateway = gateway;
    }
    const bool reported = slot.address_logged && address == slot.logged_address &&
                          netmask == slot.logged_netmask && gateway == slot.logged_gateway &&
                          slot.settings.mode == slot.logged_mode;
    if (address == 0) {
        slot.address_logged = false;
    } else if (!reported) {
        log_address(iface, address, netmask, gateway, slot.settings.mode);
        slot.address_logged = true;
        slot.logged_address = address;
        slot.logged_netmask = netmask;
        slot.logged_gateway = gateway;
        slot.logged_mode = slot.settings.mode;
    }
    check_gateway(slot, iface, gateway, now);
}

}

bool stack_init(u8* heap, u64 heap_bytes) {
    LWIP_ASSERT_CORE_LOCKED();
    if (ready || heap == nullptr || heap_bytes < kLwipHeapBytes) return false;
    hombre_lwip_heap = heap;
    lwip_init();
    ready = true;
    return true;
}

bool stack_attach(Iface iface, const NetDevice& device, const IfaceSettings& settings) {
    LWIP_ASSERT_CORE_LOCKED();
    if (!ready || !iface_known(iface)) return false;
    auto& slot = slot_for(iface);
    if (slot.attached) return false;
    slot.device = device;
    slot.settings = settings;
    copy_card_name(slot.card, device.name);
    slot.netif.name[0] = iface == Iface::Wired ? 'e' : 'w';
    slot.netif.name[1] = iface == Iface::Wired ? 'n' : 'l';
    ip4_addr_t any{};
    if (netif_add(&slot.netif, &any, &any, &any, &slot, &prepare_netif, &netif_input) == nullptr)
        return false;
    slot.attached = true;
    update_default();
    Line line;
    line.add("net: ").add(iface_name(iface)).add(" card ").add(slot.card).add(" ");
    line.mac(device.mac).send();
    apply_settings(slot, iface);
    return true;
}

void stack_configure(Iface iface, const IfaceSettings& settings) {
    LWIP_ASSERT_CORE_LOCKED();
    if (!iface_known(iface)) return;
    auto& slot = slot_for(iface);
    slot.settings = settings;
    if (slot.attached) apply_settings(slot, iface);
}

void stack_poll() {
    LWIP_ASSERT_CORE_LOCKED();
    if (!ready) return;
    for (u32 i = 0; i < kIfaceCount; ++i) {
        if (slots[i].attached) service_slot(slots[i], static_cast<Iface>(i));
    }
    for (u32 i = 0; i < kIfaceCount; ++i) {
        if (slots[i].attached) receive_frames(slots[i]);
    }
    sys_check_timeouts();
    // Delivers what the loopback interface queued.
    netif_poll_all();
    const u64 now = now_ms();
    for (u32 i = 0; i < kIfaceCount; ++i) {
        if (!slots[i].attached) continue;
        update_slot(slots[i], static_cast<Iface>(i), now);
        update_default();
    }
}

void stack_status(IfaceStatus (&out)[kIfaceCount]) {
    LWIP_ASSERT_CORE_LOCKED();
    for (u32 i = 0; i < kIfaceCount; ++i) {
        auto& slot = slots[i];
        auto& status = out[i];
        status = IfaceStatus{};
        status.mode = slot.settings.mode;
        status.state = state_of(slot);
        if (!slot.attached) continue;
        status.link = slot.link;
        copy_card_name(status.card, slot.card);
        for (u32 byte = 0; byte < kMacBytes; ++byte) status.mac[byte] = slot.device.mac[byte];
        status.address = from_lwip(netif_ip4_addr(&slot.netif));
        status.netmask = from_lwip(netif_ip4_netmask(&slot.netif));
        status.gateway = from_lwip(netif_ip4_gw(&slot.netif));
        // The server in force: the one typed in, or the one DHCP named.
        if (status.state == IfaceState::Up) status.dns = from_lwip(dns_getserver(0));
        status.gateway_answers = slot.gateway_answers;
        status.rx_frames = slot.rx_frames;
        status.tx_frames = slot.tx_frames;
        status.rx_dropped = slot.rx_dropped;
        status.tx_dropped = slot.tx_dropped;
    }
}

IfaceSettings stack_settings(Iface iface) {
    LWIP_ASSERT_CORE_LOCKED();
    return iface_known(iface) ? slot_for(iface).settings : IfaceSettings{};
}

}
