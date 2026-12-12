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

#include "wifi_eapol.hpp"

#include "../crypto/aes_wrap.hpp"
#include "../crypto/hmac_sha1.hpp"
#include "../crypto/wipe.hpp"

namespace {

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::wifi;

constexpr u32 kEapolHeaderBytes = 4;
constexpr u32 kBodyLengthOffset = 2;
constexpr u32 kDescriptorTypeOffset = 4;
constexpr u32 kKeyInfoOffset = 5;
constexpr u32 kKeyLengthOffset = 7;
constexpr u32 kReplayOffset = 9;
constexpr u32 kNonceOffset = 17;
constexpr u32 kIvOffset = 49;
constexpr u32 kRscOffset = 65;
constexpr u32 kReservedOffset = 73;
constexpr u32 kMicOffset = 81;
constexpr u32 kKeyDataLengthOffset = 97;
constexpr u32 kKeyDescriptorBytes = 95;
constexpr u32 kKeyDataOffset = 99;
constexpr u32 kNonceBytes = 32;
constexpr u32 kIvBytes = 16;
constexpr u32 kRscBytes = 8;
constexpr u64 kPnMask = 0x0000FFFFFFFFFFFFull;
constexpr u32 kReservedBytes = 8;
constexpr u32 kMicBytes = 16;
constexpr u32 kTkOffset = 32;
constexpr u32 kKckBytes = 16;
constexpr u32 kKeyBlockBytes = 8;
constexpr u32 kMinWrappedBytes = 24;

constexpr u8 kProtocolVersion = 1;
constexpr u8 kPacketTypeKey = 3;
constexpr u8 kDescriptorRsn = 2;
constexpr u16 kDescriptorVersionMask = 0x0007;
constexpr u16 kDescriptorVersion = 2;

constexpr u16 kKeyInfoPairwise = 0x0008;
constexpr u16 kKeyInfoInstall = 0x0040;
constexpr u16 kKeyInfoAck = 0x0080;
constexpr u16 kKeyInfoMic = 0x0100;
constexpr u16 kKeyInfoSecure = 0x0200;
constexpr u16 kKeyInfoEncrypted = 0x1000;

constexpr u16 kM2KeyInfo = 0x010A;
constexpr u16 kM4KeyInfo = 0x030A;
constexpr u16 kG2KeyInfo = 0x0302;

constexpr u8 kElementRsn = 48;
constexpr u8 kElementVendor = 221;
constexpr u8 kGtkKdeType = 1;
constexpr u32 kGtkKdeBytes = 22;

struct ParsedKeyData {
    bool has_rsn = false;
    bool has_gtk = false;
    u32 rsn_offset = 0;
    u32 rsn_bytes = 0;
    u8 gtk[16]{};
    u8 key_id = 0;

    ~ParsedKeyData() { crypto::secure_zero(this, sizeof *this); }
};

// Holds decrypted key data, which may carry the GTK.
class WipedBuffer {
public:
    u8* bytes() { return bytes_; }
    ~WipedBuffer() { crypto::secure_zero(bytes_, sizeof bytes_); }

private:
    u8 bytes_[kEapolMaxBytes]{};
};

void copy_bytes(u8* dst, const u8* src, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        dst[i] = src[i];
    }
}

void zero_bytes(u8* dst, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        dst[i] = 0;
    }
}

bool same_bytes(const u8* a, const u8* b, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

int compare_bytes(const u8* a, const u8* b, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        if (a[i] != b[i]) {
            return a[i] < b[i] ? -1 : 1;
        }
    }
    return 0;
}

u16 read_be16(const u8* at) {
    return static_cast<u16>((at[0] << 8) | at[1]);
}

u64 read_be64(const u8* at) {
    u64 value = 0;
    for (u32 i = 0; i < 8; ++i) {
        value = (value << 8) | at[i];
    }
    return value;
}

u64 read_le64(const u8* at) {
    u64 value = 0;
    for (u32 i = 0; i < 8; ++i) {
        value |= static_cast<u64>(at[i]) << (8 * i);
    }
    return value;
}

void write_be16(u8* at, u16 value) {
    at[0] = static_cast<u8>(value >> 8);
    at[1] = static_cast<u8>(value);
}

void write_be64(u8* at, u64 value) {
    for (u32 i = 0; i < 8; ++i) {
        at[i] = static_cast<u8>(value >> (56 - 8 * i));
    }
}

bool parse_key_data(const u8* data, u32 bytes, ParsedKeyData& out) {
    u32 at = 0;
    while (at < bytes) {
        if (bytes - at < 2) {
            return data[at] == kElementVendor;
        }
        const u8 id = data[at];
        const u32 length = data[at + 1];
        if (id == kElementVendor && length == 0) {
            return true;
        }
        if (length > bytes - at - 2) {
            return false;
        }
        const u8* const body = data + at + 2;
        if (id == kElementRsn && !out.has_rsn) {
            out.has_rsn = true;
            out.rsn_offset = at;
            out.rsn_bytes = 2 + length;
        } else if (id == kElementVendor && length >= kGtkKdeBytes && !out.has_gtk &&
                   body[0] == 0x00 && body[1] == 0x0F && body[2] == 0xAC &&
                   body[3] == kGtkKdeType) {
            out.has_gtk = true;
            out.key_id = static_cast<u8>(body[4] & 0x03);
            copy_bytes(out.gtk, body + 6, sizeof out.gtk);
        }
        at += 2 + length;
    }
    return true;
}

}

namespace hombre::net::wifi {

void Supplicant::begin(const u8 (&pmk)[32], const u8 (&own)[kMacBytes],
                       const u8 (&ap)[kMacBytes], const u8* ap_rsn, u32 ap_rsn_bytes,
                       const u8* ap_rsn2, u32 ap_rsn2_bytes, const u8 (&snonce)[32]) {
    wipe();
    begun_ = true;
    copy_bytes(pmk_, pmk, sizeof pmk_);
    copy_bytes(own_, own, kMacBytes);
    copy_bytes(ap_, ap, kMacBytes);
    copy_bytes(snonce_, snonce, sizeof snonce_);
    if (ap_rsn != nullptr && ap_rsn_bytes != 0 && ap_rsn_bytes <= kMaxRsnBytes) {
        copy_bytes(ap_rsn_, ap_rsn, ap_rsn_bytes);
        ap_rsn_bytes_ = static_cast<u8>(ap_rsn_bytes);
    }
    if (ap_rsn2 != nullptr && ap_rsn2_bytes != 0 && ap_rsn2_bytes <= kMaxRsnBytes) {
        copy_bytes(ap_rsn2_, ap_rsn2, ap_rsn2_bytes);
        ap_rsn2_bytes_ = static_cast<u8>(ap_rsn2_bytes);
    }
}

Supplicant::Result Supplicant::receive(const u8* eapol, u32 bytes, u8* reply,
                                       u32 reply_capacity, u32& reply_bytes) {
    reply_bytes = 0;
    failure_ = EapolFailure::None;

    if (eapol == nullptr || bytes < kEapolHeaderBytes || eapol[1] != kPacketTypeKey) {
        failure_ = EapolFailure::NotKey;
        return Result::Ignored;
    }
    if (eapol[0] < 1 || eapol[0] > 3) {
        failure_ = EapolFailure::Unsupported;
        return Result::Failed;
    }

    const u32 body_bytes = read_be16(eapol + kBodyLengthOffset);
    if (body_bytes < kKeyDescriptorBytes || body_bytes > kEapolMaxBytes - kEapolHeaderBytes) {
        failure_ = EapolFailure::BadLength;
        return Result::Failed;
    }
    const u32 frame_bytes = kEapolHeaderBytes + body_bytes;
    if (frame_bytes > bytes) {
        failure_ = EapolFailure::BadLength;
        return Result::Failed;
    }
    if (eapol[kDescriptorTypeOffset] != kDescriptorRsn) {
        failure_ = EapolFailure::NotKey;
        return Result::Ignored;
    }

    const u16 key_info = read_be16(eapol + kKeyInfoOffset);
    if ((key_info & kDescriptorVersionMask) != kDescriptorVersion) {
        failure_ = EapolFailure::Unsupported;
        return Result::Failed;
    }
    const u32 key_data_bytes = read_be16(eapol + kKeyDataLengthOffset);
    if (key_data_bytes > frame_bytes - kKeyDataOffset) {
        failure_ = EapolFailure::BadLength;
        return Result::Failed;
    }

    const u64 replay = read_be64(eapol + kReplayOffset);
    const bool ack = (key_info & kKeyInfoAck) != 0;
    const bool pairwise = (key_info & kKeyInfoPairwise) != 0;
    const bool mic = (key_info & kKeyInfoMic) != 0;
    const bool install = (key_info & kKeyInfoInstall) != 0;
    const bool secure = (key_info & kKeyInfoSecure) != 0;
    const bool encrypted = (key_info & kKeyInfoEncrypted) != 0;

    if (ack && pairwise && !mic && !encrypted) {
        return handle_m1(replay, eapol, reply, reply_capacity, reply_bytes);
    }
    if (ack && pairwise && mic && install && encrypted) {
        return handle_m3(replay, eapol, frame_bytes, reply, reply_capacity, reply_bytes);
    }
    if (ack && !pairwise && mic && secure && encrypted) {
        return handle_g1(replay, eapol, frame_bytes, reply, reply_capacity, reply_bytes);
    }
    failure_ = EapolFailure::NotKey;
    return Result::Ignored;
}

Supplicant::Result Supplicant::handle_m1(u64 replay, const u8* frame, u8* reply,
                                         u32 reply_capacity, u32& reply_bytes) {
    if (!begun_) {
        failure_ = EapolFailure::NotKey;
        return Result::Ignored;
    }
    if (replay < last_replay_) {
        failure_ = EapolFailure::Replay;
        return Result::Ignored;
    }

    const u8* const nonce = frame + kNonceOffset;
    if (!have_anonce_ || !same_bytes(anonce_, nonce, sizeof anonce_)) {
        copy_bytes(anonce_, nonce, sizeof anonce_);
        have_anonce_ = true;
        // Kept aside until the third message shows that the sender holds
        // the password: the key in use stays as it is.
        derive_ptk();
    }

    if (!build_frame(tptk_, kM2KeyInfo, replay, snonce_, kStationRsn, sizeof kStationRsn, reply,
                     reply_capacity, reply_bytes)) {
        failure_ = EapolFailure::BadLength;
        return Result::Failed;
    }
    // The first message carries no MIC, so its counter is not remembered:
    // a forged one would otherwise shut out the access point's third.
    sent_m2_ = true;
    return Result::Reply;
}

Supplicant::Result Supplicant::handle_m3(u64 replay, const u8* frame, u32 frame_bytes,
                                         u8* reply, u32 reply_capacity, u32& reply_bytes) {
    if (!begun_ || !have_anonce_) {
        failure_ = EapolFailure::NotKey;
        return Result::Ignored;
    }
    // A copied frame costs no HMAC.
    if (replay <= last_replay_) {
        failure_ = EapolFailure::Replay;
        return Result::Ignored;
    }
    const u32 key_data_bytes = read_be16(frame + kKeyDataLengthOffset);
    if (key_data_bytes < kMinWrappedBytes || key_data_bytes % kKeyBlockBytes != 0) {
        failure_ = EapolFailure::BadKeyData;
        return Result::Failed;
    }
    if (!mic_matches(tptk_, frame, frame_bytes)) {
        failure_ = EapolFailure::MicMismatch;
        return Result::Failed;
    }
    if (!same_bytes(frame + kNonceOffset, anonce_, sizeof anonce_)) {
        failure_ = EapolFailure::AnonceChanged;
        return Result::Failed;
    }

    WipedBuffer plain;
    const u32 plain_bytes = unwrap_key_data(tptk_, frame + kKeyDataOffset, key_data_bytes,
                                            plain.bytes());
    if (plain_bytes == 0) {
        failure_ = EapolFailure::BadKeyData;
        return Result::Failed;
    }

    ParsedKeyData key_data;
    if (!parse_key_data(plain.bytes(), plain_bytes, key_data)) {
        failure_ = EapolFailure::BadKeyData;
        return Result::Failed;
    }
    if (!key_data.has_rsn ||
        !matches_ap_rsn(plain.bytes() + key_data.rsn_offset, key_data.rsn_bytes)) {
        failure_ = EapolFailure::RsnMismatch;
        return Result::Failed;
    }
    if (!key_data.has_gtk) {
        failure_ = EapolFailure::NoGtk;
        return Result::Failed;
    }
    if (!build_frame(tptk_, kM4KeyInfo, replay, nullptr, nullptr, 0, reply, reply_capacity,
                     reply_bytes)) {
        failure_ = EapolFailure::BadLength;
        return Result::Failed;
    }

    if (!same_bytes(ptk_, tptk_, sizeof ptk_)) {
        copy_bytes(ptk_, tptk_, sizeof ptk_);
        pairwise_offered_ = false;
        pairwise_pending_ = false;
        tk_delivered_ = false;
        group_pending_ = false;
        crypto::secure_zero(group_gtk_, sizeof group_gtk_);
    }
    // A key that is already in use is never handed out again, however the
    // nonces have changed in between: installing it anew would restart the
    // packet numbers under the same key.
    if (have_tk_ && same_bytes(tk_, ptk_ + kTkOffset, sizeof tk_)) {
        tk_delivered_ = true;
        pairwise_pending_ = false;
    } else if (!pairwise_offered_) {
        pairwise_offered_ = true;
        pairwise_pending_ = true;
    }
    offer_group(key_data.gtk, key_data.key_id, read_le64(frame + kRscOffset));
    last_replay_ = replay;
    return Result::Reply;
}

Supplicant::Result Supplicant::handle_g1(u64 replay, const u8* frame, u32 frame_bytes,
                                         u8* reply, u32 reply_capacity, u32& reply_bytes) {
    if (!begun_ || !tk_delivered_) {
        failure_ = EapolFailure::NotKey;
        return Result::Ignored;
    }
    if (replay <= last_replay_) {
        failure_ = EapolFailure::Replay;
        return Result::Ignored;
    }
    const u32 key_data_bytes = read_be16(frame + kKeyDataLengthOffset);
    if (key_data_bytes < kMinWrappedBytes || key_data_bytes % kKeyBlockBytes != 0) {
        failure_ = EapolFailure::BadKeyData;
        return Result::Failed;
    }
    if (!mic_matches(ptk_, frame, frame_bytes)) {
        failure_ = EapolFailure::MicMismatch;
        return Result::Failed;
    }

    WipedBuffer plain;
    const u32 plain_bytes = unwrap_key_data(ptk_, frame + kKeyDataOffset, key_data_bytes,
                                            plain.bytes());
    if (plain_bytes == 0) {
        failure_ = EapolFailure::BadKeyData;
        return Result::Failed;
    }

    ParsedKeyData key_data;
    if (!parse_key_data(plain.bytes(), plain_bytes, key_data)) {
        failure_ = EapolFailure::BadKeyData;
        return Result::Failed;
    }
    if (!key_data.has_gtk) {
        failure_ = EapolFailure::NoGtk;
        return Result::Failed;
    }
    if (!build_frame(ptk_, kG2KeyInfo, replay, nullptr, nullptr, 0, reply, reply_capacity,
                     reply_bytes)) {
        failure_ = EapolFailure::BadLength;
        return Result::Failed;
    }

    offer_group(key_data.gtk, key_data.key_id, read_le64(frame + kRscOffset));
    last_replay_ = replay;
    return Result::Reply;
}

void Supplicant::derive_ptk() {
    u8 data[2 * kMacBytes + 2 * kNonceBytes];
    const bool ap_first = compare_bytes(ap_, own_, kMacBytes) <= 0;
    copy_bytes(data, ap_first ? ap_ : own_, kMacBytes);
    copy_bytes(data + kMacBytes, ap_first ? own_ : ap_, kMacBytes);

    const bool anonce_first = compare_bytes(anonce_, snonce_, kNonceBytes) <= 0;
    copy_bytes(data + 2 * kMacBytes, anonce_first ? anonce_ : snonce_, kNonceBytes);
    copy_bytes(data + 2 * kMacBytes + kNonceBytes, anonce_first ? snonce_ : anonce_,
               kNonceBytes);

    crypto::prf_sha1(pmk_, sizeof pmk_, "Pairwise key expansion", data, sizeof data, tptk_,
                     sizeof tptk_);
    crypto::secure_zero(data, sizeof data);
}

void Supplicant::offer_group(const u8* gtk, u8 key_id, u64 rsc) {
    if (have_gtk_ && same_bytes(gtk_, gtk, sizeof gtk_)) {
        return;
    }
    copy_bytes(group_gtk_, gtk, sizeof group_gtk_);
    group_key_id_ = static_cast<u8>(key_id & 0x03);
    // The field has eight bytes, the CCMP packet number six: whatever an
    // access point leaves in the other two would refuse every group frame.
    group_rsc_ = rsc & kPnMask;
    group_pending_ = true;
}

bool Supplicant::build_frame(const u8* key, u16 key_info, u64 replay, const u8* nonce, const u8* key_data,
                             u32 key_data_bytes, u8* out, u32 capacity,
                             u32& out_bytes) const {
    const u32 frame_bytes = kKeyDataOffset + key_data_bytes;
    if (out == nullptr || capacity < frame_bytes) {
        return false;
    }

    out[0] = kProtocolVersion;
    out[1] = kPacketTypeKey;
    write_be16(out + kBodyLengthOffset,
               static_cast<u16>(kKeyDescriptorBytes + key_data_bytes));
    out[kDescriptorTypeOffset] = kDescriptorRsn;
    write_be16(out + kKeyInfoOffset, key_info);
    write_be16(out + kKeyLengthOffset, 0);
    write_be64(out + kReplayOffset, replay);
    if (nonce != nullptr) {
        copy_bytes(out + kNonceOffset, nonce, kNonceBytes);
    } else {
        zero_bytes(out + kNonceOffset, kNonceBytes);
    }
    zero_bytes(out + kIvOffset, kIvBytes);
    zero_bytes(out + kRscOffset, kRscBytes);
    zero_bytes(out + kReservedOffset, kReservedBytes);
    zero_bytes(out + kMicOffset, kMicBytes);
    write_be16(out + kKeyDataLengthOffset, static_cast<u16>(key_data_bytes));
    if (key_data_bytes != 0) {
        copy_bytes(out + kKeyDataOffset, key_data, key_data_bytes);
    }

    u8 digest[crypto::kSha1Bytes];
    crypto::hmac_sha1(key, kKckBytes, out, frame_bytes, digest);
    copy_bytes(out + kMicOffset, digest, kMicBytes);
    crypto::secure_zero(digest, sizeof digest);
    out_bytes = frame_bytes;
    return true;
}

bool Supplicant::mic_matches(const u8* key, const u8* frame, u32 bytes) const {
    if (bytes < kKeyDataOffset || bytes > kEapolMaxBytes) {
        return false;
    }
    WipedBuffer copy;
    copy_bytes(copy.bytes(), frame, bytes);
    zero_bytes(copy.bytes() + kMicOffset, kMicBytes);

    u8 digest[crypto::kSha1Bytes];
    crypto::hmac_sha1(key, kKckBytes, copy.bytes(), bytes, digest);
    u8 difference = 0;
    for (u32 i = 0; i < kMicBytes; ++i) {
        difference = static_cast<u8>(difference | (digest[i] ^ frame[kMicOffset + i]));
    }
    crypto::secure_zero(digest, sizeof digest);
    return difference == 0;
}

u32 Supplicant::unwrap_key_data(const u8* key, const u8* wrapped, u32 bytes, u8* plain) const {
    if (bytes < kMinWrappedBytes || bytes % kKeyBlockBytes != 0) {
        return 0;
    }
    u8 kek[16];
    copy_bytes(kek, key + kKckBytes, sizeof kek);
    const u32 blocks = bytes / kKeyBlockBytes;
    const bool intact = crypto::aes_key_unwrap(kek, wrapped, blocks - 1, plain);
    crypto::secure_zero(kek, sizeof kek);
    return intact ? (blocks - 1) * kKeyBlockBytes : 0;
}

bool Supplicant::matches_ap_rsn(const u8* element, u32 bytes) const {
    if (ap_rsn_bytes_ != 0 && static_cast<u32>(ap_rsn_bytes_) == bytes &&
        same_bytes(element, ap_rsn_, bytes)) {
        return true;
    }
    return ap_rsn2_bytes_ != 0 && static_cast<u32>(ap_rsn2_bytes_) == bytes &&
           same_bytes(element, ap_rsn2_, bytes);
}

bool Supplicant::take_pairwise(u8 (&tk)[16]) {
    if (!pairwise_pending_) {
        return false;
    }
    copy_bytes(tk, ptk_ + kTkOffset, sizeof tk);
    copy_bytes(tk_, tk, sizeof tk_);
    have_tk_ = true;
    pairwise_pending_ = false;
    tk_delivered_ = true;
    return true;
}

bool Supplicant::take_group(u8 (&gtk)[16], u8& key_id, u64& rsc) {
    if (!group_pending_) {
        return false;
    }
    copy_bytes(gtk, group_gtk_, sizeof gtk);
    key_id = group_key_id_;
    rsc = group_rsc_;
    copy_bytes(gtk_, group_gtk_, sizeof gtk_);
    have_gtk_ = true;
    gtk_delivered_ = true;
    group_pending_ = false;
    crypto::secure_zero(group_gtk_, sizeof group_gtk_);
    return true;
}

bool Supplicant::sent_m2() const {
    return sent_m2_;
}

bool Supplicant::keys_in_place() const {
    return tk_delivered_ && gtk_delivered_;
}

EapolFailure Supplicant::failure() const {
    return failure_;
}

void Supplicant::wipe() {
    crypto::secure_zero(this, sizeof *this);
}

}
