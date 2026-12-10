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

#include "wifi_device.hpp"

#include "wifi_station.hpp"

namespace hombre::net::wifi {

void WifiDevice::bind(Station& station, const Radio& radio) {
    station_ = &station;
    radio_ = &radio;
}

NetDevice WifiDevice::device() {
    NetDevice out;
    out.ctx = this;
    out.kind = LinkKind::Wireless;
    out.name = radio_ != nullptr ? radio_->name : "";
    if (radio_ != nullptr) {
        for (u32 i = 0; i < kMacBytes; ++i) out.mac[i] = radio_->mac[i];
    }
    out.transmit = &transmit_entry;
    out.receive = &receive_entry;
    out.service = &service_entry;
    return out;
}

bool WifiDevice::transmit_entry(void* ctx, const u8* frame, u32 bytes) {
    auto& self = *static_cast<WifiDevice*>(ctx);
    return self.station_ != nullptr && self.station_->send_ethernet(frame, bytes);
}

u32 WifiDevice::receive_entry(void* ctx, u8* out, u32 capacity) {
    auto& self = *static_cast<WifiDevice*>(ctx);
    return self.station_ != nullptr ? self.station_->receive_ethernet(out, capacity) : 0;
}

LinkStatus WifiDevice::service_entry(void* ctx) {
    auto& self = *static_cast<WifiDevice*>(ctx);
    if (self.station_ == nullptr) return LinkStatus{};
    self.station_->poll();
    return self.station_->link();
}

}
