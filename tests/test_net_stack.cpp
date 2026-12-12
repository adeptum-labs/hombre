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
#include "net/net_stack.hpp"
#include "net/port.hpp"
#include "net/wifi_device.hpp"
#include "net/wifi_sim.hpp"
#include "net/wifi_station.hpp"

#include <lwip/def.h>
#include <lwip/dns.h>
#include <lwip/ip_addr.h>
#include <lwip/pbuf.h>
#include <lwip/stats.h>
#include <lwip/udp.h>

#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

using hombre::u16;
using hombre::u32;
using hombre::u64;
using hombre::u8;
using hombre::net::AddressMode;
using hombre::net::Iface;
using hombre::net::IfaceSettings;
using hombre::net::IfaceState;
using hombre::net::IfaceStatus;
using hombre::net::kIfaceCount;
using hombre::net::kLwipHeapBytes;
using hombre::net::kMacBytes;
using hombre::net::kMaxFrameBytes;
using hombre::net::LinkKind;
using hombre::net::LinkStatus;
using hombre::net::NetDevice;
using hombre::net::PortHooks;
using namespace hombre::net::wifi;

namespace {

alignas(8) u8 lwip_heap[kLwipHeapBytes];

struct FakeCard {
    std::deque<std::vector<u8>> in;
    std::vector<std::vector<u8>> out;
    bool link = false;
    u32 mbps = 0;
    bool full_duplex = true;
    bool refuse = false;
};

FakeCard card;
u64 fake_us = 0;
std::vector<std::string> log_lines;

u64 now_us() {
    return fake_us;
}

u32 random_value() {
    return 0x47524F50u;
}

void random_bytes(void* out, hombre::usize bytes) {
    auto* to = static_cast<u8*>(out);
    for (hombre::usize i = 0; i < bytes; ++i) {
        to[i] = static_cast<u8>(0x47 + i);
    }
}

[[noreturn]] void fail(const char*, const char*, int) {
    std::abort();
}

bool core_locked() {
    return true;
}

void log_line(const char* line) {
    log_lines.emplace_back(line);
}

PortHooks hooks() {
    return PortHooks{now_us, random_value, fail, core_locked, log_line};
}

bool card_transmit(void* ctx, const u8* frame, u32 bytes) {
    auto& fake = *static_cast<FakeCard*>(ctx);
    if (fake.refuse) return false;
    fake.out.emplace_back(frame, frame + bytes);
    return true;
}

u32 card_receive(void* ctx, u8* out, u32 capacity) {
    auto& fake = *static_cast<FakeCard*>(ctx);
    if (fake.in.empty()) return 0;
    const std::vector<u8> frame = fake.in.front();
    fake.in.pop_front();
    if (frame.size() > capacity) return 0;
    std::memcpy(out, frame.data(), frame.size());
    return static_cast<u32>(frame.size());
}

LinkStatus card_service(void* ctx) {
    auto& fake = *static_cast<FakeCard*>(ctx);
    return LinkStatus{fake.link, fake.mbps, fake.full_duplex};
}

NetDevice fake_device() {
    return NetDevice{&card, LinkKind::Wired, "fake", {0x02, 0x00, 0x00, 0x00, 0x00, 0x02},
                     card_transmit, card_receive, card_service};
}

constexpr u8 kCardMac[kMacBytes]{0x02, 0x00, 0x00, 0x00, 0x00, 0x02};
constexpr u8 kPeerMac[kMacBytes]{0x02, 0x00, 0x00, 0x00, 0x00, 0x01};
constexpr u8 kBroadcastMac[kMacBytes]{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
constexpr u8 kZeroMac[kMacBytes]{};
constexpr u32 kOurIp = 0x0A000002u;
constexpr u32 kGatewayIp = 0x0A000001u;
constexpr u32 kNetmask = 0xFFFFFF00u;
constexpr u8 kPingData[32]{
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
    0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F};
constexpr u8 kWifiMac[kMacBytes]{0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
constexpr u8 kWifiApMac[kMacBytes]{0x02, 0x00, 0x00, 0x00, 0x00, 0x33};
constexpr u32 kWifiIp = 0xC0A80702u;
constexpr u32 kWifiNetmask = 0xFFFFFF00u;
constexpr u32 kWifiGateway = 0xC0A80701u;
constexpr u32 kWifiDns = 0xC0A80735u;
constexpr u32 kWifiPeerIp = 0xC0A80709u;
constexpr u32 kWiredDns = 0x0A000035u;
constexpr u16 kWifiPort = 4242;

bool has_log(const char* wanted) {
    for (const auto& line : log_lines) {
        if (line == wanted) return true;
    }
    return false;
}

void advance_ms(u64 milliseconds) {
    fake_us += milliseconds * 1000;
}

void poll_for(u64 milliseconds) {
    for (u64 elapsed = 0; elapsed < milliseconds; elapsed += 10) {
        advance_ms(10);
        hombre::net::stack_poll();
    }
}

IfaceStatus wired_status() {
    IfaceStatus status[kIfaceCount];
    hombre::net::stack_status(status);
    return status[static_cast<u32>(Iface::Wired)];
}

ApSim wifi_ap;
SimRadio wifi_sim;
Radio wifi_radio;
Station wifi_station;
WifiDevice wifi_device;
bool wifi_started = false;

IfaceStatus wifi_status() {
    IfaceStatus status[kIfaceCount];
    hombre::net::stack_status(status);
    return status[static_cast<u32>(Iface::Wireless)];
}

u32 count_log(const char* wanted) {
    u32 count = 0;
    for (const auto& line : log_lines) {
        if (line == wanted) ++count;
    }
    return count;
}

u32 dns_in_force() {
    const ip_addr_t* server = dns_getserver(0);
    return server != nullptr ? lwip_ntohl(server->addr) : 0;
}

Ssid ssid_of(const char* text) {
    Ssid ssid;
    u32 length = 0;
    while (length < kSsidBytes && text[length] != '\0') {
        ssid.bytes[length] = static_cast<u8>(text[length]);
        ++length;
    }
    ssid.length = static_cast<u8>(length);
    return ssid;
}

void start_wifi() {
    if (wifi_started) return;
    ApSimConfig config;
    config.ssid = ssid_of("stack-wifi");
    for (u32 i = 0; i < kMacBytes; ++i) config.bssid[i] = kWifiApMac[i];
    config.channel = 6;
    config.kind = ApKind::Open;
    config.seed = 7;
    wifi_ap.configure(config);
    wifi_sim.set_clock(now_us);
    wifi_sim.set_mac(kWifiMac);
    wifi_sim.add(wifi_ap);
    wifi_radio = wifi_sim.radio();
    wifi_station.attach(wifi_radio, StationHooks{now_us, random_bytes, log_line});
    wifi_station.choose(config.ssid, "");
    wifi_device.bind(wifi_station, wifi_radio);
    wifi_started = true;
}

void put_u16(std::vector<u8>& bytes, u16 value) {
    bytes.push_back(static_cast<u8>(value >> 8));
    bytes.push_back(static_cast<u8>(value & 0xFF));
}

void put_u32(std::vector<u8>& bytes, u32 value) {
    for (u32 shift = 24;; shift -= 8) {
        bytes.push_back(static_cast<u8>((value >> shift) & 0xFF));
        if (shift == 0) break;
    }
}

u16 read_u16(const std::vector<u8>& bytes, u32 at) {
    return static_cast<u16>((bytes[at] << 8) | bytes[at + 1]);
}

u32 read_u32(const std::vector<u8>& bytes, u32 at) {
    return (static_cast<u32>(bytes[at]) << 24) | (static_cast<u32>(bytes[at + 1]) << 16) |
           (static_cast<u32>(bytes[at + 2]) << 8) | bytes[at + 3];
}

void put_bytes(std::vector<u8>& bytes, const u8* data, u32 count) {
    for (u32 i = 0; i < count; ++i) bytes.push_back(data[i]);
}

u16 checksum(const u8* data, u32 length) {
    u32 sum = 0;
    for (u32 at = 0; at + 1 < length; at += 2)
        sum += (static_cast<u32>(data[at]) << 8) | data[at + 1];
    if ((length & 1) != 0) sum += static_cast<u32>(data[length - 1]) << 8;
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return static_cast<u16>(~sum & 0xFFFF);
}

std::vector<u8> ethernet(const u8 (&dst)[kMacBytes], const u8 (&src)[kMacBytes], u16 type) {
    std::vector<u8> frame;
    put_bytes(frame, dst, kMacBytes);
    put_bytes(frame, src, kMacBytes);
    put_u16(frame, type);
    return frame;
}

std::vector<u8> arp_frame(const u8 (&dst)[kMacBytes], const u8 (&src)[kMacBytes], u16 op,
                          const u8 (&sender_mac)[kMacBytes], u32 sender_ip,
                          const u8 (&target_mac)[kMacBytes], u32 target_ip) {
    std::vector<u8> frame = ethernet(dst, src, 0x0806);
    put_u16(frame, 1);
    put_u16(frame, 0x0800);
    frame.push_back(6);
    frame.push_back(4);
    put_u16(frame, op);
    put_bytes(frame, sender_mac, kMacBytes);
    put_u32(frame, sender_ip);
    put_bytes(frame, target_mac, kMacBytes);
    put_u32(frame, target_ip);
    return frame;
}

std::vector<u8> ipv4_frame(const u8 (&dst)[kMacBytes], const u8 (&src)[kMacBytes], u32 src_ip,
                           u32 dst_ip, u8 protocol, const std::vector<u8>& payload) {
    std::vector<u8> frame = ethernet(dst, src, 0x0800);
    std::vector<u8> header;
    header.push_back(0x45);
    header.push_back(0);
    put_u16(header, static_cast<u16>(20 + payload.size()));
    put_u16(header, 0x1234);
    put_u16(header, 0);
    header.push_back(64);
    header.push_back(protocol);
    put_u16(header, 0);
    put_u32(header, src_ip);
    put_u32(header, dst_ip);
    const u16 sum = checksum(header.data(), static_cast<u32>(header.size()));
    header[10] = static_cast<u8>(sum >> 8);
    header[11] = static_cast<u8>(sum & 0xFF);
    put_bytes(frame, header.data(), static_cast<u32>(header.size()));
    put_bytes(frame, payload.data(), static_cast<u32>(payload.size()));
    return frame;
}

std::vector<u8> icmp_echo_frame(u16 sequence) {
    std::vector<u8> icmp;
    icmp.push_back(8);
    icmp.push_back(0);
    put_u16(icmp, 0);
    put_u16(icmp, 0x1234);
    put_u16(icmp, sequence);
    put_bytes(icmp, kPingData, sizeof(kPingData));
    const u16 sum = checksum(icmp.data(), static_cast<u32>(icmp.size()));
    icmp[2] = static_cast<u8>(sum >> 8);
    icmp[3] = static_cast<u8>(sum & 0xFF);
    return ipv4_frame(kCardMac, kPeerMac, kGatewayIp, kOurIp, 1, icmp);
}

std::vector<u8> unknown_frame() {
    std::vector<u8> frame = ethernet(kCardMac, kPeerMac, 0x88B5);
    frame.resize(60, 0);
    return frame;
}

u32 ip_header_bytes(const std::vector<u8>& frame) {
    return (frame[14] & 0x0F) * 4;
}

u32 first_up_poll_frames = 0;

bool gateway_requested_within_one_poll() {
    const auto limit = first_up_poll_frames < card.out.size() ? first_up_poll_frames
                                                               : card.out.size();
    for (u32 at = 0; at < limit; ++at) {
        const auto& frame = card.out[at];
        if (frame.size() < 42 || read_u16(frame, 12) != 0x0806) continue;
        if (read_u16(frame, 20) != 1) continue;
        if (read_u32(frame, 38) == kGatewayIp) return true;
    }
    return false;
}

bool is_dhcp_discover(const std::vector<u8>& frame) {
    if (frame.size() < 42 || read_u16(frame, 12) != 0x0800) return false;
    if (std::memcmp(frame.data(), kBroadcastMac, kMacBytes) != 0) return false;
    const u32 ihl = ip_header_bytes(frame);
    if (frame[14 + 9] != 17) return false;
    const u32 udp = 14 + ihl;
    if (udp + 8 > frame.size()) return false;
    if (read_u16(frame, udp) != 68 || read_u16(frame, udp + 2) != 67) return false;
    const u32 bootp = udp + 8;
    const u32 length = static_cast<u32>(frame.size()) - bootp;
    if (length < 240) return false;
    const u8* message = frame.data() + bootp;
    if (message[0] != 1 || std::memcmp(message + 28, kCardMac, kMacBytes) != 0) return false;
    static constexpr u8 cookie[4]{0x63, 0x82, 0x53, 0x63};
    if (std::memcmp(message + 236, cookie, sizeof(cookie)) != 0) return false;
    for (u32 at = 240; at + 1 < length;) {
        const u8 option = message[at];
        if (option == 0) {
            ++at;
            continue;
        }
        if (option == 255) return false;
        const u8 option_length = message[at + 1];
        if (at + 2 + option_length > length) return false;
        if (option == 53)
            return option_length == 1 && message[at + 2] == 1;
        at += 2 + option_length;
    }
    return false;
}

void attach_logs_the_card() {
    const IfaceSettings settings{true, AddressMode::Manual, kOurIp, kNetmask, kGatewayIp, 0};
    CHECK(hombre::net::stack_attach(Iface::Wired, fake_device(), settings));
    CHECK(!hombre::net::stack_attach(Iface::Wired, fake_device(), settings));
    CHECK(has_log("net: wired card fake 02:00:00:00:00:02"));
}

void manual_address_answers_arp() {
    card.link = true;
    card.mbps = 100;
    card.full_duplex = true;
    hombre::net::stack_poll();
    first_up_poll_frames = static_cast<u32>(card.out.size());
    CHECK(has_log("net: wired link up 100 Mbit/s full duplex"));

    const auto before = card.out.size();
    card.in.push_back(arp_frame(kBroadcastMac, kPeerMac, 1, kPeerMac, kGatewayIp, kZeroMac, kOurIp));
    hombre::net::stack_poll();

    bool replied = false;
    for (auto at = before; at < card.out.size(); ++at) {
        const auto& frame = card.out[at];
        if (frame.size() < 42 || read_u16(frame, 12) != 0x0806) continue;
        if (read_u16(frame, 20) != 2) continue;
        if (std::memcmp(frame.data(), kPeerMac, kMacBytes) != 0) continue;
        if (std::memcmp(frame.data() + 22, kCardMac, kMacBytes) != 0) continue;
        if (read_u32(frame, 28) != kOurIp) continue;
        if (read_u32(frame, 38) != kGatewayIp) continue;
        replied = true;
    }
    CHECK(replied);
}

void manual_address_answers_ping() {
    const auto before = card.out.size();
    card.in.push_back(icmp_echo_frame(1));
    hombre::net::stack_poll();

    bool replied = false;
    for (auto at = before; at < card.out.size(); ++at) {
        const auto& frame = card.out[at];
        if (frame.size() < 42 || read_u16(frame, 12) != 0x0800) continue;
        const u32 ihl = ip_header_bytes(frame);
        if (frame[14 + 9] != 1) continue;
        if (read_u32(frame, 14 + 16) != kGatewayIp) continue;
        if (checksum(frame.data() + 14, ihl) != 0) continue;
        const u8* icmp = frame.data() + 14 + ihl;
        const u32 icmp_bytes = static_cast<u32>(frame.size()) - 14 - ihl;
        if (icmp_bytes != 40 || icmp[0] != 0 || read_u16(frame, 14 + ihl + 4) != 0x1234) continue;
        if (read_u16(frame, 14 + ihl + 6) != 1) continue;
        if (std::memcmp(icmp + 8, kPingData, sizeof(kPingData)) != 0) continue;
        if (checksum(icmp, icmp_bytes) != 0) continue;
        replied = true;
    }
    CHECK(replied);
}

void gateway_is_asked_and_logged() {
    CHECK(gateway_requested_within_one_poll());
    card.in.push_back(arp_frame(kCardMac, kPeerMac, 2, kPeerMac, kGatewayIp, kCardMac, kOurIp));
    hombre::net::stack_poll();
    CHECK(wired_status().gateway_answers);
    CHECK(has_log("net: wired gateway 10.0.0.1 answers from 02:00:00:00:00:01"));
}

void status_reports_the_address() {
    const auto status = wired_status();
    CHECK(status.state == IfaceState::Up);
    CHECK_EQ(status.address, kOurIp);
    CHECK_EQ(status.netmask, kNetmask);
    CHECK(status.mode == AddressMode::Manual);
    CHECK(has_log("net: wired address 10.0.0.2/24 gateway 10.0.0.1 manual"));
}

void frames_per_poll_are_bounded() {
    for (u32 frame = 0; frame < 40; ++frame) card.in.push_back(unknown_frame());
    hombre::net::stack_poll();
    CHECK_EQ(card.in.size(), 8u);
    card.in.clear();
}

void runt_frames_are_dropped() {
    const auto before = wired_status();
    card.out.clear();
    card.in.push_back(std::vector<u8>(10, 0x55));
    hombre::net::stack_poll();
    CHECK_EQ(wired_status().rx_dropped, before.rx_dropped + 1);
    CHECK(card.out.empty());
}

void transmit_failure_counts_a_drop() {
    const auto before = wired_status().tx_dropped;
    card.refuse = true;
    card.in.push_back(icmp_echo_frame(2));
    hombre::net::stack_poll();
    card.refuse = false;
    CHECK(wired_status().tx_dropped > before);
}

void link_down_sends_nothing() {
    card.link = false;
    hombre::net::stack_poll();
    CHECK(has_log("net: wired link down"));
    CHECK(wired_status().state == IfaceState::NoLink);
    card.out.clear();
    card.in.push_back(arp_frame(kBroadcastMac, kPeerMac, 1, kPeerMac, kGatewayIp, kZeroMac, kOurIp));
    hombre::net::stack_poll();
    CHECK(card.out.empty());
}

void off_sends_nothing() {
    const IfaceSettings settings{false, AddressMode::Manual, kOurIp, kNetmask, kGatewayIp, 0};
    hombre::net::stack_configure(Iface::Wired, settings);
    hombre::net::stack_poll();
    CHECK(has_log("net: wired off"));
    CHECK(wired_status().state == IfaceState::Off);
    card.out.clear();
    card.in.push_back(arp_frame(kBroadcastMac, kPeerMac, 1, kPeerMac, kGatewayIp, kZeroMac, kOurIp));
    hombre::net::stack_poll();
    CHECK(card.out.empty());
}

void automatic_sends_dhcp_discover() {
    card.link = true;
    hombre::net::stack_poll();
    card.out.clear();
    const IfaceSettings settings{true, AddressMode::Automatic, 0, 0, 0, 0};
    hombre::net::stack_configure(Iface::Wired, settings);
    CHECK(has_log("net: wired asking for an address"));
    CHECK(wired_status().state == IfaceState::Configuring);
    poll_for(2000);

    bool discover = false;
    for (const auto& frame : card.out) {
        if (is_dhcp_discover(frame)) discover = true;
    }
    CHECK(discover);
    CHECK(wired_status().state == IfaceState::Configuring);
}

void no_dhcp_answer_keeps_asking_without_blocking() {
    card.out.clear();
    poll_for(60000);
    u32 discovers = 0;
    for (const auto& frame : card.out) {
        if (is_dhcp_discover(frame)) ++discovers;
    }
    CHECK(discovers >= 3);
    CHECK(wired_status().state == IfaceState::Configuring);
}

void wifi_only_uses_wifi_as_default() {
    const IfaceSettings off{false, AddressMode::Manual, 0, 0, 0, 0};
    hombre::net::stack_configure(Iface::Wired, off);
    hombre::net::stack_poll();
    CHECK(wired_status().state == IfaceState::Off);

    start_wifi();
    const IfaceSettings settings{true, AddressMode::Manual, kWifiIp, kWifiNetmask,
                                 kWifiGateway, kWifiDns};
    const u32 switches = count_log("net: default route via wifi");
    CHECK(hombre::net::stack_attach(Iface::Wireless, wifi_device.device(), settings));
    CHECK(has_log("net: wifi card sim-radio 52:54:00:12:34:56"));

    bool up = false;
    for (u32 poll = 0; poll < 500 && !up; ++poll) {
        advance_ms(10);
        hombre::net::stack_poll();
        up = wifi_status().state == IfaceState::Up;
    }
    CHECK(up);
    CHECK_EQ(wifi_status().address, kWifiIp);
    CHECK_EQ(count_log("net: default route via wifi"), switches + 1);
    CHECK_EQ(dns_in_force(), kWifiDns);
}

void wifi_device_carries_a_datagram() {
    const std::vector<u8> answer =
        arp_frame(kWifiMac, kPeerMac, 2, kPeerMac, kWifiPeerIp, kWifiMac, kWifiIp);
    CHECK(wifi_ap.from_ds(answer.data(), static_cast<u32>(answer.size())));
    for (u32 poll = 0; poll < 10; ++poll) {
        advance_ms(10);
        hombre::net::stack_poll();
    }

    udp_pcb* sender = udp_new();
    CHECK(sender != nullptr);
    pbuf* p = pbuf_alloc(PBUF_TRANSPORT, 4, PBUF_RAM);
    CHECK(p != nullptr);
    std::memcpy(p->payload, "wifi", 4);
    ip4_addr_t dest{};
    IP4_ADDR(&dest, 192, 168, 7, 9);
    CHECK_EQ(udp_sendto(sender, p, &dest, kWifiPort), ERR_OK);
    pbuf_free(p);
    udp_remove(sender);

    std::vector<u8> relayed;
    for (u32 poll = 0; poll < 100 && relayed.empty(); ++poll) {
        advance_ms(10);
        hombre::net::stack_poll();
        u8 frame[kMaxFrameBytes];
        for (u32 tries = 0; tries < 8; ++tries) {
            const u32 bytes = wifi_ap.to_ds(frame, sizeof frame);
            if (bytes == 0) break;
            const std::vector<u8> candidate(frame, frame + bytes);
            if (candidate.size() < 42 || read_u16(candidate, 12) != 0x0800) continue;
            if (read_u32(candidate, 14 + 16) != kWifiPeerIp) continue;
            relayed = candidate;
            break;
        }
    }
    CHECK(!relayed.empty());
    CHECK(std::memcmp(relayed.data(), kPeerMac, kMacBytes) == 0);
    CHECK_EQ(read_u32(relayed, 14 + 12), kWifiIp);
    CHECK_EQ(read_u32(relayed, 14 + 16), kWifiPeerIp);
    const u32 udp_at = 14 + ip_header_bytes(relayed);
    CHECK_EQ(static_cast<u32>(relayed[14 + 9]), 17u);
    CHECK_EQ(read_u16(relayed, udp_at + 2), kWifiPort);
    CHECK_EQ(relayed.size(), static_cast<size_t>(udp_at) + 8 + 4);
    CHECK(std::memcmp(relayed.data() + udp_at + 8, "wifi", 4) == 0);
}

void both_up_prefer_wired() {
    const IfaceSettings settings{true, AddressMode::Manual, kOurIp, kNetmask, kGatewayIp,
                                 kWiredDns};
    const u32 before_wired = count_log("net: default route via wired");
    const u32 before_wifi = count_log("net: default route via wifi");
    CHECK(wifi_status().state == IfaceState::Up);

    hombre::net::stack_configure(Iface::Wired, settings);
    advance_ms(10);
    hombre::net::stack_poll();
    CHECK(wired_status().state == IfaceState::Up);
    CHECK_EQ(count_log("net: default route via wired"), before_wired + 1);
    CHECK_EQ(dns_in_force(), kWiredDns);

    card.link = false;
    advance_ms(10);
    hombre::net::stack_poll();
    CHECK_EQ(count_log("net: default route via wifi"), before_wifi + 1);
    CHECK_EQ(dns_in_force(), kWifiDns);

    card.link = true;
    advance_ms(10);
    hombre::net::stack_poll();
    CHECK_EQ(count_log("net: default route via wired"), before_wired + 2);
    CHECK_EQ(dns_in_force(), kWiredDns);
    CHECK_EQ(count_log("net: default route via wifi"), before_wifi + 1);
}

u8 received_payload[16];
u32 received_bytes = 0;
u32 received_from = 0;

void receive_datagram(void*, udp_pcb*, pbuf* p, const ip_addr_t* from, u16) {
    const u32 bytes = p->tot_len;
    received_bytes =
        bytes < sizeof(received_payload) ? bytes : static_cast<u32>(sizeof(received_payload));
    pbuf_copy_partial(p, received_payload, static_cast<u16>(received_bytes), 0);
    if (from != nullptr) received_from = from->addr;
    pbuf_free(p);
}

void loopback_carries_a_datagram() {
    udp_pcb* receiver = udp_new();
    CHECK(receiver != nullptr);
    CHECK_EQ(udp_bind(receiver, IP4_ADDR_ANY, 5000), ERR_OK);
    udp_recv(receiver, receive_datagram, nullptr);

    udp_pcb* sender = udp_new();
    CHECK(sender != nullptr);
    pbuf* p = pbuf_alloc(PBUF_TRANSPORT, 4, PBUF_RAM);
    CHECK(p != nullptr);
    std::memcpy(p->payload, "ping", 4);
    ip4_addr_t dest{};
    IP4_ADDR(&dest, 127, 0, 0, 1);

    received_bytes = 0;
    received_from = 0;
    CHECK_EQ(udp_sendto(sender, p, &dest, 5000), ERR_OK);
    pbuf_free(p);
    hombre::net::stack_poll();

    CHECK_EQ(received_bytes, 4u);
    CHECK(std::memcmp(received_payload, "ping", 4) == 0);
    CHECK_EQ(received_from, dest.addr);

    udp_remove(sender);
    udp_remove(receiver);
}

void the_heap_counts_what_it_lends() {
    const u32 before = lwip_stats.mem.used;
    pbuf* p = pbuf_alloc(PBUF_TRANSPORT, 1000, PBUF_RAM);
    CHECK(p != nullptr);
    CHECK(static_cast<u32>(lwip_stats.mem.used) > before);
    pbuf_free(p);
    CHECK_EQ(static_cast<u32>(lwip_stats.mem.used), before);
    CHECK(lwip_stats.mem.avail >= 2048u * 1024);
}

}

int main() {
    hombre::net::set_port_hooks(hooks());
    CHECK(!hombre::net::stack_init(nullptr, kLwipHeapBytes));
    CHECK(!hombre::net::stack_init(lwip_heap, kLwipHeapBytes - 1));
    CHECK(hombre::net::stack_init(lwip_heap, sizeof(lwip_heap)));
    CHECK(!hombre::net::stack_init(lwip_heap, sizeof(lwip_heap)));
    attach_logs_the_card();
    manual_address_answers_arp();
    manual_address_answers_ping();
    gateway_is_asked_and_logged();
    status_reports_the_address();
    frames_per_poll_are_bounded();
    runt_frames_are_dropped();
    transmit_failure_counts_a_drop();
    link_down_sends_nothing();
    off_sends_nothing();
    automatic_sends_dhcp_discover();
    no_dhcp_answer_keeps_asking_without_blocking();
    wifi_only_uses_wifi_as_default();
    wifi_device_carries_a_datagram();
    both_up_prefer_wired();
    loopback_carries_a_datagram();
    the_heap_counts_what_it_lends();
    return check::finish("test_net_stack");
}
