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

#include "wifi_ccmp.hpp"
#include "wifi_frames.hpp"
#include "wifi_radio.hpp"

namespace hombre::net::wifi {

enum class ApKind : u8 { Open, Wpa2, TkipGroup, Wpa3Only, PmfRequired, Wep };

struct ApSimConfig {
    Ssid ssid{};
    u8 bssid[kMacBytes]{};
    u8 channel = 6;
    ApKind kind = ApKind::Wpa2;
    const char* passphrase = nullptr;
    i8 signal_dbm = -50;
    bool hidden = false;
    u16 beacon_interval = 100;
    u32 seed = 1;
};

inline constexpr u32 kAirFrameBytes = 1600;
inline constexpr u32 kAirQueueFrames = 8;
inline constexpr u32 kEtherQueueFrames = 4;
inline constexpr u32 kMaxSimAps = 4;

// An access point that answers the frames a station sends and produces the
// frames the air would carry. It writes its own authenticator side, so it
// shares only the frame, CCMP and EAPOL building blocks with the station.
class ApSim {
public:
    ApSim() = default;
    ~ApSim();
    ApSim(const ApSim&) = delete;
    ApSim& operator=(const ApSim&) = delete;

    void configure(const ApSimConfig& config);
    void receive_air(const u8* frame, u32 bytes, u64 now_us);   // what the station sent
    u32 send_air(u8* out, u32 capacity, u64 now_us);            // next frame for the air, 0 when none
    bool from_ds(const u8* eth, u32 bytes);                     // Ethernet for the station
    u32 to_ds(u8* out, u32 capacity);                           // Ethernet the station sent

    // Test controls.
    void deauthenticate(u16 reason);
    void set_beaconing(bool on);
    void rekey_group();                    // sends G1 with a new GTK
    void resend_m3();                      // M3 again with a higher replay counter
    void replay_last_data();               // the last protected data frame again, unchanged
    void send_plain_data(const u8* eth, u32 bytes);   // unprotected, for the filter test
    u32 handshakes() const;
    u32 associations() const;
    bool station_has_keys() const;
    const ApSimConfig& config() const;

private:
    struct QueuedFrame {
        u64 due_us = 0;
        u32 bytes = 0;
        u8 data[kAirFrameBytes]{};
    };
    struct EthernetFrame {
        u32 bytes = 0;
        u8 data[kMaxFrameBytes]{};
    };

    void wipe_keys();
    void end_association();
    void build_rsn();
    bool access_point_is_open() const;
    bool access_point_has_rsn() const;
    u16 capability() const;
    u64 beacon_interval_us() const;
    u16 next_sequence();
    void start_handshake(u64 now_us);
    void schedule_m1(u64 due_us);
    void handle_probe(const u8* frame, u32 bytes, u64 now_us);
    void handle_auth(const u8* frame, u32 bytes, u64 now_us);
    void handle_assoc(const u8* frame, u32 bytes, u64 now_us);
    void handle_data(const u8* frame, u32 bytes, u64 now_us);
    void handle_eapol(const u8* eapol, u32 bytes, u64 now_us);
    void handle_m2(const u8* eapol, u32 total, u64 now_us);
    void handle_m4(const u8* eapol, u32 total);
    void bad_m2(u64 now_us);
    void derive_ptk();
    bool mic_matches(const u8* eapol, u32 bytes) const;
    u32 build_key_frame(u16 key_info, u64 replay, const u8* nonce, u64 rsc,
                        const u8* key_data, u32 key_data_bytes, u8* out,
                        u32 capacity) const;
    u32 build_m1(u8* out, u32 capacity, u64 replay) const;
    u32 build_m3(u8* out, u32 capacity, u64 replay) const;
    u32 build_g1(u8* out, u32 capacity, u64 replay) const;
    u32 build_beacon(bool probe, const u8* da, u64 now_us, u8* out, u32 capacity);
    u32 build_data_frame(const u8* eth, u32 bytes, u8* out, u32 capacity);
    u32 build_deauth_frame(u16 reason, u8* out, u32 capacity);
    void queue_frame(const u8* frame, u32 bytes, u64 due_us);
    void queue_eapol(const u8* eapol, u32 bytes, u64 due_us);
    void remove_queued(u32 index);
    void queue_ethernet(const u8* eth, u32 bytes);

    ApSimConfig config_{};
    u8 rsn_[kMaxRsnBytes]{};
    u8 rsn_bytes_ = 0;
    u8 pmk_[32]{};
    bool pmk_valid_ = false;
    u8 ptk_[48]{};
    bool ptk_valid_ = false;
    u8 anonce_[32]{};
    u8 snonce_[32]{};
    u8 gtk_[16]{};
    bool gtk_valid_ = false;
    u8 gtk_key_id_ = 1;
    u32 gtk_generation_ = 0;
    CcmpKey pairwise_tx_{};
    CcmpKey pairwise_rx_{};
    CcmpKey group_tx_{};
    u8 station_[kMacBytes]{};
    bool associated_ = false;
    bool station_has_keys_ = false;
    u16 sequence_ = 0;
    u64 replay_ = 0;
    u32 m1_retries_ = 0;
    u64 next_beacon_us_ = 0;
    bool beacon_started_ = false;
    bool beaconing_ = true;
    u64 last_now_us_ = 0;
    QueuedFrame queue_[kAirQueueFrames]{};
    u32 queue_head_ = 0;
    u32 queue_count_ = 0;
    EthernetFrame to_ds_[kEtherQueueFrames]{};
    u32 to_ds_head_ = 0;
    u32 to_ds_count_ = 0;
    u8 last_data_[kAirFrameBytes]{};
    u32 last_data_bytes_ = 0;
    u32 handshakes_ = 0;
    u32 associations_ = 0;
};

// A radio that carries the frames of up to four access points on the
// 2.4 GHz channels 1 to 13. The clock is the caller's simulated time.
class SimRadio {
public:
    void add(ApSim& ap);
    void set_clock(u64 (*now_us)());
    void set_mac(const u8 (&mac)[kMacBytes]);
    Radio radio();

private:
    static RadioState service(void* ctx);
    static bool busy(void* ctx);
    static bool scan(void* ctx, const Ssid* ssid);
    static bool join(void* ctx, const JoinParams& p);
    static bool associate(void* ctx, const JoinParams& p);
    static bool leave(void* ctx);
    static bool send(void* ctx, const u8* frame, u32 bytes);
    static u32 receive(void* ctx, u8* out, u32 capacity, RxInfo& info);
    static u32 missed_beacons(void* ctx);

    u64 now_us() const;
    void advance(u64 now);
    void probe_channel(u64 now);
    ApSim* find(const u8 (&bssid)[kMacBytes]) const;

    ApSim* aps_[kMaxSimAps]{};
    u32 count_ = 0;
    u64 (*clock_)() = nullptr;
    u8 mac_[kMacBytes]{};
    u8 channel_ = 1;
    bool scanning_ = false;
    u64 scan_start_us_ = 0;
    u8 scan_return_channel_ = 1;
    u32 scan_probed_ = 0;
    bool scan_directed_ = false;
    Ssid scan_ssid_{};
    ApSim* joined_ = nullptr;
    bool associated_ = false;
    u64 last_beacon_us_ = 0;
    u16 sequence_ = 0;
};

}
