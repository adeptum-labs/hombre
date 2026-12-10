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

#include "../types.hpp"
#include "net_types.hpp"
#include "wifi_frames.hpp"

namespace hombre::net::wifi {

inline constexpr u32 kEapolMaxBytes = 512;

enum class EapolFailure : u8 { None, NotKey, Unsupported, BadLength, Replay, MicMismatch,
                               AnonceChanged, RsnMismatch, BadKeyData, NoGtk };

struct SupplicantTest;

class Supplicant {
public:
    // Starts a handshake after association. ap_rsn and ap_rsn2 are the AP's RSN
    // elements from its beacon and probe response; either may be empty and M3
    // must match one of them.
    void begin(const u8 (&pmk)[32], const u8 (&own)[kMacBytes], const u8 (&ap)[kMacBytes],
               const u8* ap_rsn, u32 ap_rsn_bytes, const u8* ap_rsn2, u32 ap_rsn2_bytes,
               const u8 (&snonce)[32]);

    enum class Result : u8 { Ignored, Reply, Failed };

    // eapol starts at the version byte. When Result is Reply, reply holds a
    // frame to send of reply_bytes.
    Result receive(const u8* eapol, u32 bytes, u8* reply, u32 reply_capacity,
                   u32& reply_bytes);

    // After a reply to M3: the new pairwise key, once. False when there is none,
    // or on a retransmitted M3.
    bool take_pairwise(u8 (&tk)[16]);

    // After a reply to M3 or G1: a group key that differs from the one in force.
    bool take_group(u8 (&gtk)[16], u8& key_id, u64& rsc);

    bool sent_m2() const;
    bool keys_in_place() const;
    EapolFailure failure() const;
    void wipe();
    ~Supplicant() { wipe(); }

private:
    Result handle_m1(u64 replay, const u8* frame, u8* reply, u32 reply_capacity,
                     u32& reply_bytes);
    Result handle_m3(u64 replay, const u8* frame, u32 frame_bytes, u8* reply,
                     u32 reply_capacity, u32& reply_bytes);
    Result handle_g1(u64 replay, const u8* frame, u32 frame_bytes, u8* reply,
                     u32 reply_capacity, u32& reply_bytes);
    void derive_ptk();
    void offer_group(const u8* gtk, u8 key_id, u64 rsc);
    bool build_frame(const u8* key, u16 key_info, u64 replay, const u8* nonce, const u8* key_data,
                     u32 key_data_bytes, u8* out, u32 capacity, u32& out_bytes) const;
    bool mic_matches(const u8* key, const u8* frame, u32 bytes) const;
    u32 unwrap_key_data(const u8* key, const u8* wrapped, u32 bytes, u8* plain) const;
    bool matches_ap_rsn(const u8* element, u32 bytes) const;

    u8 pmk_[32]{};
    u8 own_[kMacBytes]{};
    u8 ap_[kMacBytes]{};
    u8 snonce_[32]{};
    u8 anonce_[32]{};
    u8 ptk_[48]{};
    u8 tptk_[48]{};
    u8 ap_rsn_[kMaxRsnBytes]{};
    u8 ap_rsn2_[kMaxRsnBytes]{};
    u8 ap_rsn_bytes_ = 0;
    u8 ap_rsn2_bytes_ = 0;
    u8 group_gtk_[16]{};
    u8 gtk_[16]{};
    u8 tk_[16]{};
    u64 group_rsc_ = 0;
    u8 group_key_id_ = 0;
    u64 last_replay_ = 0;
    bool begun_ = false;
    bool have_anonce_ = false;
    bool sent_m2_ = false;
    bool pairwise_pending_ = false;
    bool pairwise_offered_ = false;
    bool tk_delivered_ = false;
    bool group_pending_ = false;
    bool have_gtk_ = false;
    bool have_tk_ = false;
    bool gtk_delivered_ = false;
    EapolFailure failure_ = EapolFailure::None;

    friend struct SupplicantTest;
};

}
