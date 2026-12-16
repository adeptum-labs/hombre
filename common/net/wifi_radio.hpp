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

#pragma once

#include "wifi_types.hpp"

namespace hombre::net::wifi {

inline constexpr u32 kMaxChannels = 40;

struct RadioChannel {
    u8 number = 0;
    bool five_ghz = false;
    bool active = false;     // probe requests allowed
    bool radar = false;      // never transmit until the AP is heard
    i8 max_dbm = 0;
};

enum class RadioState : u8 { NoCard, NoFirmware, SwitchedOff, Starting, Ready, Failed };

struct RxInfo {
    i8 signal_dbm = 0;
    u8 channel = 0;
};

struct JoinParams {
    u8 bssid[kMacBytes]{};
    u8 channel = 0;
    bool five_ghz = false;
    u8 rates[16]{};
    u8 rate_count = 0;   // the BSS's rates as on the air
    bool short_preamble = false, short_slot = false, protection = false;
    u16 beacon_interval = 100;
    u16 aid = 0;                          // 0 until associated
};

// What a radio offers the station. Every entry point returns at once; work
// that takes time shows through busy() and service().
struct Radio {
    void* ctx = nullptr;
    const char* name = "";
    u8 mac[kMacBytes]{};
    RadioChannel channels[kMaxChannels]{};
    u32 channel_count = 0;
    RadioState (*service)(void* ctx) = nullptr;           // moves the radio on; called each poll
    bool (*busy)(void* ctx) = nullptr;                    // a scan, join, associate or leave is under way
    bool (*scan)(void* ctx, const Ssid* ssid) = nullptr;  // every allowed channel once; ssid for directed probes
    bool (*join)(void* ctx, const JoinParams& p) = nullptr;       // tune to the BSS, unassociated
    bool (*associate)(void* ctx, const JoinParams& p) = nullptr;  // the association in force
    bool (*leave)(void* ctx) = nullptr;
    bool (*send)(void* ctx, const u8* frame, u32 bytes) = nullptr;   // false when full
    u32 (*receive)(void* ctx, u8* out, u32 capacity, RxInfo& info) = nullptr;  // 0 when none
    u32 (*missed_beacons)(void* ctx) = nullptr;           // consecutive, as the radio counts them
    // For a card that learns its address and channels only as it starts:
    // copies them in once it is Ready. Null when they are known from the first.
    void (*refresh)(void* ctx, Radio& radio) = nullptr;
};

}
