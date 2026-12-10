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

inline constexpr u32 kMaxRsnBytes = 64;

struct RsnInfo {
    bool present = false;
    u8 group = 0;               // suite type under 00-0F-AC; 0xFF for another OUI
    bool pairwise_ccmp = false, akm_psk = false, mfpr = false, mfpc = false;
};

struct Bss {
    u8 bssid[kMacBytes]{};
    Ssid ssid{};                // length 0 when hidden
    u8 channel = 0;             // from the DS element, else the RX channel
    u16 beacon_interval = 100;
    u16 capability = 0;
    u8 rates[16]{}; u8 rate_count = 0;   // supported + extended, as on the air
    bool erp_protection = false;
    Security security = Security::Open;
    u8 rsn[kMaxRsnBytes]{}; u8 rsn_bytes = 0;   // the whole RSN element, id and length included
    i8 signal_dbm = 0;
    u64 seen_us = 0;
};

// The header is 24 bytes, plus 6 with both DS bits, 2 for QoS control and 4
// for HT control; 0 when bytes is too short for what the frame control says.
u32 header_length(const u8* frame, u32 bytes);
RsnInfo parse_rsn(const u8* element, u32 bytes);           // element starts at its id byte
Security classify(u16 capability, const RsnInfo& rsn, bool has_wpa1);
// Beacon or probe response (header included). False when malformed.
bool parse_bss(const u8* frame, u32 bytes, u8 rx_channel, i8 signal_dbm, u64 now_us, Bss& out);
// Builders write the whole frame (header included) into out and return its
// length, 0 when capacity is short. seq is the 12-bit sequence number.
u32 build_probe_request(const u8 (&own)[kMacBytes], const Ssid* ssid, u16 seq, u8* out, u32 capacity);
u32 build_auth(const u8 (&own)[kMacBytes], const u8 (&bssid)[kMacBytes], u16 seq, u8* out, u32 capacity);
u32 build_assoc_request(const u8 (&own)[kMacBytes], const Bss& bss, bool wpa2, u16 seq,
                        u8* out, u32 capacity);
u32 build_deauth(const u8 (&own)[kMacBytes], const u8 (&bssid)[kMacBytes], u16 reason, u16 seq,
                 u8* out, u32 capacity);
// Ethernet frame (dst, src, type, payload) to a ToDS data frame with LLC/SNAP,
// Protected clear (CCMP sets it).
u32 from_ethernet(const u8* eth, u32 bytes, const u8 (&bssid)[kMacBytes], u16 seq, u8* out,
                  u32 capacity);
// A FromDS data frame (header_bytes known, payload already decrypted) to
// Ethernet. 0 for a bad LLC/SNAP header or a null-data frame.
u32 to_ethernet(const u8* frame, u32 header_bytes, u32 bytes, u8* out, u32 capacity);
// Parsed responses.
struct AuthReply { u16 algorithm, sequence, status; };
bool parse_auth(const u8* frame, u32 bytes, AuthReply& out);
struct AssocReply { u16 capability, status, aid; };
bool parse_assoc_response(const u8* frame, u32 bytes, AssocReply& out);
bool parse_reason(const u8* frame, u32 bytes, u16& reason);   // deauth and disassoc
inline constexpr u8 kStationRsn[22] = {0x30, 0x14, 0x01, 0x00, 0x00, 0x0F, 0xAC, 0x04, 0x01, 0x00,
                                       0x00, 0x0F, 0xAC, 0x04, 0x01, 0x00, 0x00, 0x0F, 0xAC, 0x02,
                                       0x00, 0x00};

}
