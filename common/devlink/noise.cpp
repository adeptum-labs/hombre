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

#include "noise.hpp"

#include "../../third_party/monocypher/monocypher.h"
#include "../crypto/wipe.hpp"

namespace hombre::devlink {
namespace {

constexpr char kProtocolName[] = "Noise_XX_25519_ChaChaPoly_BLAKE2b";
constexpr usize kBlockBytes = 128;
constexpr usize kAeadNonceBytes = 12;

// Noise's ChaChaPoly nonce: 4 zero bytes, then the counter in little-endian.
void nonce_bytes(u64 n, u8 (&out)[kAeadNonceBytes]) {
    for (u32 i = 0; i < 4; ++i) {
        out[i] = 0;
    }
    for (u32 i = 0; i < 8; ++i) {
        out[4 + i] = static_cast<u8>(n >> (8 * i));
    }
}

}

void key_pair_from_secret(KeyPair& pair) {
    crypto_x25519_public_key(pair.public_key, pair.secret);
}

void hmac_blake2b(const u8* key, usize key_bytes, const u8* a, usize a_bytes, const u8* b,
                  usize b_bytes, u8 (&out)[kHashBytes]) {
    u8 pad[kBlockBytes];
    for (usize i = 0; i < kBlockBytes; ++i) {
        pad[i] = static_cast<u8>((i < key_bytes ? key[i] : 0) ^ 0x36);
    }
    u8 inner[kHashBytes];
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, kHashBytes);
    crypto_blake2b_update(&ctx, pad, sizeof pad);
    crypto_blake2b_update(&ctx, a, a_bytes);
    crypto_blake2b_update(&ctx, b, b_bytes);
    crypto_blake2b_final(&ctx, inner);
    for (usize i = 0; i < kBlockBytes; ++i) {
        pad[i] ^= 0x36 ^ 0x5c;
    }
    crypto_blake2b_init(&ctx, kHashBytes);
    crypto_blake2b_update(&ctx, pad, sizeof pad);
    crypto_blake2b_update(&ctx, inner, sizeof inner);
    crypto_blake2b_final(&ctx, out);
    crypto::secure_zero(pad, sizeof pad);
    crypto::secure_zero(inner, sizeof inner);
    crypto::secure_zero(&ctx, sizeof ctx);
}

void hkdf2(const u8 (&chaining_key)[kHashBytes], const u8* ikm, usize ikm_bytes,
           u8 (&out1)[kHashBytes], u8 (&out2)[kHashBytes]) {
    u8 temp[kHashBytes];
    hmac_blake2b(chaining_key, kHashBytes, ikm, ikm_bytes, nullptr, 0, temp);
    // chaining_key is not read again, so out1 may alias it.
    const u8 one = 1;
    const u8 two = 2;
    hmac_blake2b(temp, kHashBytes, &one, 1, nullptr, 0, out1);
    hmac_blake2b(temp, kHashBytes, out1, kHashBytes, &two, 1, out2);
    crypto::secure_zero(temp, sizeof temp);
}

void CipherState::init(const u8 (&key)[kKeyBytes]) {
    __builtin_memcpy(key_, key, kKeyBytes);
    n_ = 0;
    has_key_ = true;
}

bool CipherState::encrypt(const u8* ad, usize ad_bytes, const u8* plain, usize bytes, u8* out) {
    if (!has_key_ || n_ == ~u64{0}) {
        return false;
    }
    u8 nonce[kAeadNonceBytes];
    nonce_bytes(n_, nonce);
    // crypto_aead_write moves its context to a new key after each message, so
    // every message gets a fresh context: the Noise nonce, not Monocypher's
    // ratchet, decides the key stream.
    crypto_aead_ctx ctx;
    crypto_aead_init_ietf(&ctx, key_, nonce);
    crypto_aead_write(&ctx, out, out + bytes, ad, ad_bytes, plain, bytes);
    crypto::secure_zero(&ctx, sizeof ctx);
    ++n_;
    return true;
}

bool CipherState::decrypt(const u8* ad, usize ad_bytes, const u8* cipher, usize bytes, u8* out) {
    if (!has_key_ || bytes < kTagBytes || n_ == ~u64{0}) {
        return false;
    }
    u8 nonce[kAeadNonceBytes];
    nonce_bytes(n_, nonce);
    crypto_aead_ctx ctx;
    crypto_aead_init_ietf(&ctx, key_, nonce);
    const int bad = crypto_aead_read(&ctx, out, cipher + bytes - kTagBytes, ad, ad_bytes, cipher,
                                     bytes - kTagBytes);
    crypto::secure_zero(&ctx, sizeof ctx);
    if (bad != 0) {
        return false;
    }
    ++n_;
    return true;
}

void CipherState::wipe() {
    crypto::secure_zero(key_, sizeof key_);
    n_ = 0;
    has_key_ = false;
}

void Handshake::start(Role role, const KeyPair& s, const KeyPair& e, const u8* prologue,
                      usize prologue_bytes) {
    wipe();
    role_ = role;
    s_ = s;
    e_ = e;
    // The name is shorter than the hash, so it is padded with zeros.
    for (usize i = 0; i < kHashBytes; ++i) {
        h_[i] = i < sizeof kProtocolName - 1 ? static_cast<u8>(kProtocolName[i]) : 0;
    }
    __builtin_memcpy(ck_, h_, kHashBytes);
    crypto::secure_zero(re_, sizeof re_);
    crypto::secure_zero(rs_, sizeof rs_);
    mix_hash(prologue, prologue_bytes);
}

bool Handshake::fail() {
    failed_ = true;
    return false;
}

void Handshake::mix_hash(const u8* data, usize bytes) {
    crypto_blake2b_ctx ctx;
    crypto_blake2b_init(&ctx, kHashBytes);
    crypto_blake2b_update(&ctx, h_, kHashBytes);
    crypto_blake2b_update(&ctx, data, bytes);
    crypto_blake2b_final(&ctx, h_);
}

void Handshake::mix_key(const u8 (&ikm)[kKeyBytes]) {
    u8 temp[kHashBytes];
    hkdf2(ck_, ikm, kKeyBytes, ck_, temp);
    u8 key[kKeyBytes];
    __builtin_memcpy(key, temp, kKeyBytes);
    c_.init(key);
    crypto::secure_zero(temp, sizeof temp);
    crypto::secure_zero(key, sizeof key);
}

bool Handshake::dh(const u8 (&secret)[kKeyBytes], const u8 (&pub)[kKeyBytes],
                   u8 (&out)[kKeyBytes]) {
    crypto_x25519(out, secret, pub);
    // A low-order point gives all zeros, which would leave the key to the peer.
    u8 any = 0;
    for (u8 byte : out) {
        any |= byte;
    }
    return any != 0;
}

bool Handshake::encrypt_and_hash(const u8* plain, usize bytes, u8* out, usize& out_bytes) {
    if (c_.has_key()) {
        if (!c_.encrypt(h_, kHashBytes, plain, bytes, out)) {
            return false;
        }
        out_bytes = bytes + kTagBytes;
    } else {
        if (bytes != 0) {
            __builtin_memcpy(out, plain, bytes);
        }
        out_bytes = bytes;
    }
    mix_hash(out, out_bytes);
    return true;
}

bool Handshake::decrypt_and_hash(const u8* cipher, usize bytes, u8* out, usize& out_bytes) {
    if (c_.has_key()) {
        if (!c_.decrypt(h_, kHashBytes, cipher, bytes, out)) {
            return false;
        }
        out_bytes = bytes - kTagBytes;
    } else {
        if (bytes != 0) {
            __builtin_memcpy(out, cipher, bytes);
        }
        out_bytes = bytes;
    }
    mix_hash(cipher, bytes);
    return true;
}

// Steps: 0 "-> e", 1 "<- e, ee, s, es", 2 "-> s, se". The initiator writes 0 and 2.
bool Handshake::write_message(const u8* payload, usize payload_bytes, u8* out, usize capacity,
                              usize& out_bytes) {
    out_bytes = 0;
    const bool mine = (role_ == Role::Initiator) == (step_ != 1);
    if (failed_ || step_ >= 3 || !mine) {
        return fail();
    }
    const usize tokens = step_ == 0   ? kKeyBytes
                         : step_ == 1 ? kKeyBytes + kKeyBytes + 2 * kTagBytes
                                      : kKeyBytes + 2 * kTagBytes;
    if (payload_bytes > capacity || tokens > capacity - payload_bytes) {
        return fail();
    }
    usize at = 0;
    usize n = 0;
    u8 shared[kKeyBytes];
    bool ok = true;
    if (step_ == 0) {
        __builtin_memcpy(out, e_.public_key, kKeyBytes);
        mix_hash(out, kKeyBytes);
        at = kKeyBytes;
    } else if (step_ == 1) {
        __builtin_memcpy(out, e_.public_key, kKeyBytes);
        mix_hash(out, kKeyBytes);
        at = kKeyBytes;
        ok = dh(e_.secret, re_, shared);  // ee
        if (ok) {
            mix_key(shared);
        }
        ok = ok && encrypt_and_hash(s_.public_key, kKeyBytes, out + at, n);
        at += n;
        ok = ok && dh(s_.secret, re_, shared);  // es, the responder's side
        if (ok) {
            mix_key(shared);
        }
    } else {
        ok = encrypt_and_hash(s_.public_key, kKeyBytes, out, n);
        at = n;
        ok = ok && dh(s_.secret, re_, shared);  // se, the initiator's side
        if (ok) {
            mix_key(shared);
        }
    }
    ok = ok && encrypt_and_hash(payload, payload_bytes, out + at, n);
    crypto::secure_zero(shared, sizeof shared);
    if (!ok) {
        return fail();
    }
    out_bytes = at + n;
    ++step_;
    return true;
}

bool Handshake::read_message(const u8* message, usize bytes, u8* payload, usize capacity,
                             usize& payload_bytes) {
    payload_bytes = 0;
    const bool theirs = (role_ == Role::Responder) == (step_ != 1);
    if (failed_ || step_ >= 3 || !theirs) {
        return fail();
    }
    usize at = 0;
    usize n = 0;
    u8 shared[kKeyBytes];
    bool ok = true;
    if (step_ == 0) {
        if (bytes < kKeyBytes) {
            return fail();
        }
        __builtin_memcpy(re_, message, kKeyBytes);
        mix_hash(re_, kKeyBytes);
        at = kKeyBytes;
    } else if (step_ == 1) {
        if (bytes < 2 * kKeyBytes + 2 * kTagBytes) {
            return fail();
        }
        __builtin_memcpy(re_, message, kKeyBytes);
        mix_hash(re_, kKeyBytes);
        at = kKeyBytes;
        ok = dh(e_.secret, re_, shared);  // ee
        if (ok) {
            mix_key(shared);
        }
        ok = ok && decrypt_and_hash(message + at, kKeyBytes + kTagBytes, rs_, n);
        at += kKeyBytes + kTagBytes;
        ok = ok && dh(e_.secret, rs_, shared);  // es, the initiator's side
        if (ok) {
            mix_key(shared);
        }
    } else {
        if (bytes < kKeyBytes + 2 * kTagBytes) {
            return fail();
        }
        ok = decrypt_and_hash(message, kKeyBytes + kTagBytes, rs_, n);
        at = kKeyBytes + kTagBytes;
        ok = ok && dh(e_.secret, rs_, shared);  // se, the responder's side
        if (ok) {
            mix_key(shared);
        }
    }
    const usize rest = bytes - at;
    const usize tag = c_.has_key() ? kTagBytes : 0;
    ok = ok && rest >= tag && rest - tag <= capacity &&
         decrypt_and_hash(message + at, rest, payload, payload_bytes);
    crypto::secure_zero(shared, sizeof shared);
    if (!ok) {
        return fail();
    }
    ++step_;
    return true;
}

bool Handshake::split(CipherState& send, CipherState& receive) {
    if (!done()) {
        return false;
    }
    u8 k1[kHashBytes];
    u8 k2[kHashBytes];
    hkdf2(ck_, nullptr, 0, k1, k2);
    u8 a[kKeyBytes];
    u8 b[kKeyBytes];
    __builtin_memcpy(a, k1, kKeyBytes);
    __builtin_memcpy(b, k2, kKeyBytes);
    if (role_ == Role::Initiator) {
        send.init(a);
        receive.init(b);
    } else {
        send.init(b);
        receive.init(a);
    }
    crypto::secure_zero(k1, sizeof k1);
    crypto::secure_zero(k2, sizeof k2);
    crypto::secure_zero(a, sizeof a);
    crypto::secure_zero(b, sizeof b);
    return true;
}

void Handshake::wipe() {
    crypto::secure_zero(&s_, sizeof s_);
    crypto::secure_zero(&e_, sizeof e_);
    crypto::secure_zero(ck_, sizeof ck_);
    c_.wipe();
    step_ = 0;
    failed_ = false;
}

}
