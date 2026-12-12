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

#include "../crypto/pbkdf2.hpp"
#include "../crypto/sha1.hpp"
#include "../types.hpp"
#include "net_types.hpp"
#include "wifi_ccmp.hpp"
#include "wifi_eapol.hpp"
#include "wifi_frames.hpp"
#include "wifi_radio.hpp"
#include "wifi_types.hpp"

namespace hombre::net::wifi {

inline constexpr u32 kBssTableEntries = 32;
inline constexpr u32 kStationRxFrames = 16;        // Ethernet frames waiting for the stack
inline constexpr u32 kRadioFramesPerPoll = 32;     // frames taken from the radio per poll
inline constexpr u32 kStationAirBytes = 2400;      // the largest 802.11 frame taken in

struct StationHooks {
    u64 (*now_us)() = nullptr;
    // Unpredictable bytes for the SNonce; null for the kernel's generator.
    void (*random)(void* out, usize bytes) = nullptr;
    void (*log)(const char* line) = nullptr;
};

// A network to keep: what kernel/net.cpp writes to HOMBRE.CFG.
struct SavedNetwork {
    Ssid ssid{};
    Security security = Security::Open;
    bool has_psk = false;
    u8 psk[32]{};
};

struct StationTest;

// The station side of 802.11: it finds the chosen network, joins it, runs
// the key handshake and carries Ethernet frames over it. Everything happens
// in poll, which only looks at what the radio has done and never waits.
class Station {
public:
    Station() = default;
    ~Station();
    Station(const Station&) = delete;
    Station& operator=(const Station&) = delete;

    void attach(const Radio& radio, const StationHooks& hooks);
    void set_enabled(bool on);
    // From the Network tab. passphrase: 8..63 printable characters, 64 hex
    // digits, or empty for an open network. The passphrase goes straight into
    // the key derivation, which poll runs a slice at a time; nothing keeps
    // the text itself.
    bool choose(const Ssid& ssid, const char* passphrase);
    // From settings at boot.
    void restore(const SavedNetwork& network);
    void forget();
    void request_scan();
    void poll();
    bool send_ethernet(const u8* frame, u32 bytes);
    u32 receive_ethernet(u8* out, u32 capacity);
    LinkStatus link() const;                        // up only with the port open
    void status(WifiStatus& out) const;
    u32 scan_results(ScanEntry* out, u32 capacity) const;   // strongest first
    bool take_saved_network(SavedNetwork& out);     // a network to save, once per change
    // Zeroes the key, the derivation under way, the handshake's and CCMP's
    // keys and the frames in the buffers, for a station that is not used
    // again: nothing is sent.
    void wipe();

private:
    enum class Phase : u8 {
        Idle, Deriving, Searching, Joining, Handshaking, Connected, WrongPassword
    };
    enum class JoinStep : u8 { Tune, Tuning, Auth, Assoc };

    struct Entry {
        Bss bss{};
        u8 probe_rsn[kMaxRsnBytes]{};   // the RSN element of the probe response
        u8 probe_rsn_bytes = 0;
        bool used = false;
        u64 avoid_until_us = 0;         // its handshake failed: others go first
    };

    struct RxSlot {
        u32 bytes = 0;
        u8 data[kMaxFrameBytes]{};
    };

    u64 clock() const;
    void log(const char* line) const;
    void change_network();
    void enter_searching(u64 delay_us, bool scan_first);
    u64 backoff_us();
    void derive_step();
    void track_radio(RadioState state);

    void receive_frames();
    void stir(const u8* frame, u32 bytes, i8 signal_dbm);
    void handle_frame(u32 bytes, const RxInfo& info);
    void handle_management(u32 bytes, const RxInfo& info);
    void handle_data(u32 bytes);
    void handle_eapol(const u8* eapol, u32 bytes);
    void handle_auth_reply(u32 bytes);
    void handle_assoc_reply(u32 bytes);
    void handle_deauth(u32 bytes);

    void update_table(const Bss& bss, bool probe_response);
    void age_table();
    void forget_bss(const u8 (&bssid)[kMacBytes]);
    const Entry* best_match(bool& unsupported) const;
    bool avoided(const Entry& entry) const;
    bool avoid_target();
    const RadioChannel* find_channel(u8 number) const;

    bool start_scan(bool directed);
    void finish_scan();
    void search();
    void start_join(const Entry& entry);
    void join_step();
    void fail_join(bool forget_entry);
    void send_auth();
    void send_assoc();
    void associated(u16 aid);
    void handshake_step();
    void connected_step();
    void lose_network();
    bool count_failed_handshake();

    bool joined() const;
    bool port_open() const;
    void leave_network(u16 reason);
    void drop_keys();
    void make_join_params(JoinParams& out) const;
    void make_snonce(u8 (&snonce)[32]);
    bool send_frame(u32 bytes);
    bool send_eapol(const u8* eapol, u32 bytes);
    void queue_rx(const u8* eth, u32 bytes);
    u16 next_sequence();
    void wipe_secrets();

    Radio radio_{};
    StationHooks hooks_{};
    bool attached_ = false;
    bool disabled_ = false;
    RadioState radio_state_ = RadioState::NoCard;
    Phase phase_ = Phase::Idle;
    u64 now_us_ = 0;

    // The chosen network and its key.
    Ssid wanted_{};
    Security wanted_security_ = Security::Open;
    bool has_psk_ = false;
    u8 psk_[32]{};
    crypto::Pbkdf2Sha1 derive_{};
    bool save_pending_ = false;

    // The scan table.
    Entry table_[kBssTableEntries]{};
    bool scanning_ = false;
    bool scan_requested_ = false;
    bool scan_directed_ = false;
    bool scan_found_logged_ = false;
    u32 scan_found_ = 0;
    bool force_scan_ = false;
    u32 scan_generation_ = 0;
    u64 next_scan_us_ = 0;
    u64 search_after_us_ = 0;
    u32 retry_index_ = 0;
    bool not_found_logged_ = false;
    // Only networks of that name with security Hombre lacks are in sight;
    // the search goes on, as the one wanted may come back.
    bool unsupported_ = false;
    bool unsupported_logged_ = false;

    // The network being joined or in use.
    Entry target_{};
    JoinStep join_step_ = JoinStep::Tune;
    u32 tries_ = 0;
    u64 deadline_us_ = 0;
    u16 aid_ = 0;
    u64 last_ap_frame_us_ = 0;
    bool probe_pending_ = false;
    u64 probe_sent_us_ = 0;

    // The handshake and the keys.
    Supplicant supplicant_{};
    CcmpKey pairwise_{};
    CcmpKey group_{};
    bool m3_seen_ = false;
    bool mic_failed_ = false;
    u32 bad_handshakes_ = 0;
    u64 password_retry_us_ = 0;

    bool warned_unseeded_ = false;

    u16 sequence_ = 0;
    RxSlot rx_[kStationRxFrames]{};
    u32 rx_head_ = 0;
    u32 rx_count_ = 0;
    u64 rx_dropped_ = 0;
    u64 rx_rejected_ = 0;
    u8 air_[kStationAirBytes]{};
    u8 tx_[kStationAirBytes]{};
    u8 eth_[kMaxFrameBytes]{};
    u8 reply_[kEapolMaxBytes]{};

    friend struct StationTest;
};

}
