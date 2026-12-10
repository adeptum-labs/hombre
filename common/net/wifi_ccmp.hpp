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

#include "../crypto/aes128.hpp"
#include "../types.hpp"

namespace hombre::net::wifi {

inline constexpr u32 kCcmpHeaderBytes = 8;
inline constexpr u32 kCcmpMicBytes = 8;
inline constexpr u32 kReplaySlots = 17;   // TID 0..15, then non-QoS

struct CcmpKey {
    crypto::Aes128 aes;
    u64 tx_pn = 0;                 // last PN sent
    u64 rx_pn[kReplaySlots]{};     // last PN accepted per slot
    u8 key_id = 0;
    bool installed = false;
};

// Sets the key; rsc is the receive start (from the EAPOL RSC field, 0 for
// pairwise) put into every rx_pn slot. tx_pn starts at 0.
void ccmp_install(CcmpKey& key, const u8 (&tk)[16], u8 key_id, u64 rsc);
void ccmp_wipe(CcmpKey& key);
// Encrypts in place: moves the body up by 8 bytes, writes the CCMP header with
// ++tx_pn, sets Protected, appends the MIC. Returns the new length, 0 when
// capacity is short or the key is not installed.
u32 ccmp_encrypt(CcmpKey& key, u8* frame, u32 header_bytes, u32 bytes, u32 capacity);
enum class CcmpResult : u8 { Ok, TooShort, NoExtIv, WrongKeyId, Replay, BadMic, NoKey };
// Decrypts in place. On Ok removes the CCMP header and MIC, clears Protected,
// updates rx_pn for the frame's slot and sets out_bytes.
CcmpResult ccmp_decrypt(CcmpKey& key, u8* frame, u32 header_bytes, u32 bytes, u32& out_bytes);
// For tests.
void ccmp_nonce(const u8* header, u32 header_bytes, u64 pn, u8 (&nonce)[13]);
u32 ccmp_aad(const u8* header, u32 header_bytes, u8 (&aad)[30]);

}
