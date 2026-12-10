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

// The WiFi radio of the wifisim kernel: three simulated access points on a
// simulated radio, the one the station is with bridged to QEMU's network
// through the virtio-net card, which the wired side then goes without.

#ifdef HOMBRE_WIFI_SIM

#include "../common/net/net_stack.hpp"
#include "../common/net/wifi_sim.hpp"
#include "../common/serial.hpp"
#include "clock.hpp"
#include "net.hpp"
#include "virtio_net.hpp"

namespace hombre {

namespace {

using net::wifi::ApKind;
using net::wifi::ApSim;
using net::wifi::ApSimConfig;

constexpr u32 kAccessPoints = 3;

constinit VirtioNet sim_card;
constinit net::NetDevice card{};
constinit ApSim access_points[kAccessPoints]{};
constinit net::wifi::SimRadio sim_radio{};
using RadioService = net::wifi::RadioState (*)(void*);
constinit RadioService radio_service = nullptr;
// One frame on its way between the card and an access point.
constinit u8 frame[net::kMaxFrameBytes]{};

ApSimConfig make_config(const char* ssid, u8 last_octet, u8 channel, ApKind kind,
                        const char* passphrase, i8 signal_dbm) {
    ApSimConfig config{};
    u32 length = 0;
    for (; ssid[length] != '\0' && length < net::wifi::kSsidBytes; ++length) {
        config.ssid.bytes[length] = static_cast<u8>(ssid[length]);
    }
    config.ssid.length = static_cast<u8>(length);
    config.bssid[0] = 0x02;
    config.bssid[5] = last_octet;
    config.channel = channel;
    config.kind = kind;
    config.passphrase = passphrase;
    config.signal_dbm = signal_dbm;
    config.seed = last_octet;
    return config;
}

// Moves the frames between the card and the access points, then the radio
// on. Frames from the card go to the access point that takes them, which is
// the one the station is with.
net::wifi::RadioState bridged_service(void* ctx) {
    card.service(card.ctx);
    for (u32 n = 0; n < net::kFramesPerPoll; ++n) {
        const u32 bytes = card.receive(card.ctx, frame, sizeof frame);
        if (bytes == 0) {
            break;
        }
        for (ApSim& ap : access_points) {
            if (ap.from_ds(frame, bytes)) {
                break;
            }
        }
    }
    for (ApSim& ap : access_points) {
        for (u32 n = 0; n < net::kFramesPerPoll; ++n) {
            const u32 bytes = ap.to_ds(frame, sizeof frame);
            if (bytes == 0) {
                break;
            }
            card.transmit(card.ctx, frame, bytes);
        }
    }
    return radio_service(ctx);
}

}

bool wifi_radio_start(PhysAllocator& pages, MmioMapper& mmio, net::wifi::Radio& out) {
    PciAddress address{};
    if (!virtio_net_find(address) || !sim_card.init(address, mmio, pages)) {
        serial::write("wifi-sim: no virtio-net card to carry the traffic\n");
        return false;
    }
    card = sim_card.device();
    access_points[0].configure(
        make_config("HombreSim", 1, 6, ApKind::Wpa2, "hombre sim 2026", -40));
    access_points[1].configure(make_config("HombreOpen", 2, 1, ApKind::Open, nullptr, -60));
    access_points[2].configure(make_config("HombreOld", 3, 11, ApKind::TkipGroup, nullptr, -70));
    sim_radio.set_clock(&clock_us);
    sim_radio.set_mac(card.mac);
    for (ApSim& ap : access_points) {
        sim_radio.add(ap);
    }
    out = sim_radio.radio();
    radio_service = out.service;
    out.service = &bridged_service;
    serial::write("wifi-sim: 3 access points over virtio-net\n");
    return true;
}

bool wifi_radio_quiesce() {
    return sim_card.quiesce();
}

}

#endif
