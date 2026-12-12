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

namespace hombre::devlink {

inline constexpr usize kKeyBytes = 32;
inline constexpr usize kHashBytes = 64;
inline constexpr usize kTagBytes = 16;

struct KeyPair {
    u8 secret[kKeyBytes]{};
    u8 public_key[kKeyBytes]{};
};

// Sets public_key from secret.
void key_pair_from_secret(KeyPair& pair);

// HMAC (RFC 2104) over BLAKE2b with its 128-byte block, of a followed by b.
// The key is at most 128 bytes.
void hmac_blake2b(const u8* key, usize key_bytes, const u8* a, usize a_bytes, const u8* b,
                  usize b_bytes, u8 (&out)[kHashBytes]);

// Noise's HKDF with two outputs. out1 may be chaining_key itself.
void hkdf2(const u8 (&chaining_key)[kHashBytes], const u8* ikm, usize ikm_bytes,
           u8 (&out1)[kHashBytes], u8 (&out2)[kHashBytes]);

// One direction's ChaCha20-Poly1305 key and nonce counter (Noise CipherState).
class CipherState {
public:
    void init(const u8 (&key)[kKeyBytes]);
    bool has_key() const { return has_key_; }
    // `bytes` of plain into out, which takes bytes + kTagBytes. False when the
    // nonces are used up.
    bool encrypt(const u8* ad, usize ad_bytes, const u8* plain, usize bytes, u8* out);
    // `bytes` (the tag included) of cipher into out, which takes bytes - kTagBytes.
    // False when it is too short, the tag is wrong or the nonces are used up; the
    // counter then stays.
    bool decrypt(const u8* ad, usize ad_bytes, const u8* cipher, usize bytes, u8* out);
    void wipe();

private:
    u8 key_[kKeyBytes]{};
    u64 n_ = 0;
    bool has_key_ = false;
};

// Noise XX, either role. The ephemeral key pair is given, so tests can use fixed
// ones. Messages and payloads must not overlap, and a payload pointer is never
// null, even for an empty payload.
class Handshake {
public:
    enum class Role : u8 { Initiator, Responder };

    void start(Role role, const KeyPair& s, const KeyPair& e, const u8* prologue,
               usize prologue_bytes);
    bool write_message(const u8* payload, usize payload_bytes, u8* out, usize capacity,
                       usize& out_bytes);
    bool read_message(const u8* message, usize bytes, u8* payload, usize capacity,
                      usize& payload_bytes);
    // After the third message: the two transport ciphers for this role.
    bool split(CipherState& send, CipherState& receive);
    bool done() const { return step_ == 3 && !failed_; }
    const u8 (&hash() const)[kHashBytes] { return h_; }
    const u8 (&remote_static() const)[kKeyBytes] { return rs_; }
    // Wipes the secrets; the hash and the remote keys are public and stay.
    void wipe();

private:
    bool fail();
    void mix_hash(const u8* data, usize bytes);
    void mix_key(const u8 (&ikm)[kKeyBytes]);
    bool dh(const u8 (&secret)[kKeyBytes], const u8 (&pub)[kKeyBytes], u8 (&out)[kKeyBytes]);
    bool encrypt_and_hash(const u8* plain, usize bytes, u8* out, usize& out_bytes);
    bool decrypt_and_hash(const u8* cipher, usize bytes, u8* out, usize& out_bytes);

    Role role_ = Role::Initiator;
    KeyPair s_{};
    KeyPair e_{};
    u8 h_[kHashBytes]{};
    u8 ck_[kHashBytes]{};
    u8 re_[kKeyBytes]{};
    u8 rs_[kKeyBytes]{};
    CipherState c_{};
    u32 step_ = 0;
    bool failed_ = false;
};

}
