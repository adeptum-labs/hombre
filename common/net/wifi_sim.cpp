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

#include "wifi_sim.hpp"

#include "../crypto/aes_wrap.hpp"
#include "../crypto/hmac_sha1.hpp"
#include "../crypto/pbkdf2.hpp"
#include "../crypto/wipe.hpp"

namespace {

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::wifi;

constexpr u32 kHeaderBytes = 24;
constexpr u32 kSnapBytes = 8;
constexpr u32 kEthernetHeaderBytes = 14;
constexpr u32 kBeaconBodyBytes = 12;
constexpr u32 kAssocBodyBytes = 4;
constexpr u32 kResponseBodyBytes = 6;
constexpr u32 kAuthBodyBytes = 6;
constexpr u32 kSsidMax = kSsidBytes;

constexpr u8 kFcAssocRequest = 0x00;
constexpr u8 kFcAssocResponse = 0x10;
constexpr u8 kFcProbeRequest = 0x40;
constexpr u8 kFcProbeResponse = 0x50;
constexpr u8 kFcBeacon = 0x80;
constexpr u8 kFcAuth = 0xB0;
constexpr u8 kFcDeauth = 0xC0;
constexpr u8 kFcData = 0x08;
constexpr u8 kFcDisassoc = 0xA0;

constexpr u32 kFrameTypeManagement = 0;
constexpr u32 kFrameTypeData = 2;

constexpr u8 kFromDs = 0x02;
constexpr u8 kProtected = 0x40;

constexpr u16 kCapabilityEss = 0x0001;
constexpr u16 kCapabilityPrivacy = 0x0010;
constexpr u16 kCapabilityShortPreamble = 0x0020;
constexpr u16 kCapabilityShortSlot = 0x0400;

constexpr u16 kStatusSuccess = 0;
constexpr u16 kStatusAuthUnsupported = 13;
constexpr u16 kStatusAssocUnsupported = 43;
constexpr u16 kReasonHandshakeTimeout = 15;
constexpr u16 kAid = 1;
constexpr u16 kAidOnAir = 0xC000;
constexpr u16 kAuthSequenceRequest = 1;
constexpr u16 kAuthSequenceResponse = 2;

constexpr u8 kElementSsid = 0;
constexpr u8 kElementSupportedRates = 1;
constexpr u8 kElementDs = 3;
constexpr u8 kElementRsn = 48;
constexpr u8 kElementExtendedRates = 50;
constexpr u8 kElementVendor = 221;

constexpr u8 kRates[] = {0x02, 0x04, 0x0B, 0x16, 0x0C, 0x12, 0x18, 0x24};
constexpr u8 kExtendedRates[] = {0x30, 0x48, 0x60, 0x6C};
constexpr u32 kRateBytes = sizeof(kRates);
constexpr u32 kExtendedRateBytes = sizeof(kExtendedRates);

constexpr u8 kSuiteCcmp = 4;
constexpr u8 kSuiteTkip = 2;
constexpr u8 kSuitePsk = 2;
constexpr u8 kSuiteSae = 8;
constexpr u16 kRsnMfpr = 0x0040;

constexpr u8 kBroadcast[kMacBytes] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

constexpr u32 kMaxEapolBytes = 512;
constexpr u32 kEapolHeaderBytes = 4;
constexpr u32 kEapolBodyLengthOffset = 2;
constexpr u32 kEapolDescriptorOffset = 4;
constexpr u32 kEapolKeyInfoOffset = 5;
constexpr u32 kEapolKeyLengthOffset = 7;
constexpr u32 kEapolReplayOffset = 9;
constexpr u32 kEapolNonceOffset = 17;
constexpr u32 kEapolRscOffset = 65;
constexpr u32 kEapolMicOffset = 81;
constexpr u32 kEapolKeyDataLengthOffset = 97;
constexpr u32 kEapolKeyDataOffset = 99;
constexpr u32 kEapolKeyDescriptorBytes = 95;
constexpr u32 kNonceBytes = 32;
constexpr u32 kMicBytes = 16;
constexpr u32 kKckBytes = 16;
constexpr u32 kTkOffset = 32;
constexpr u32 kKeyBlockBytes = 8;
constexpr u32 kGtkKdeBytes = 22;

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
constexpr u16 kKeyInfoFlags =
    kKeyInfoPairwise | kKeyInfoInstall | kKeyInfoAck | kKeyInfoMic | kKeyInfoSecure |
    kKeyInfoEncrypted;
constexpr u16 kM1KeyInfo = 0x008A;
constexpr u16 kM2Flags = kKeyInfoPairwise | kKeyInfoMic;
constexpr u16 kM3KeyInfo = 0x13CA;
constexpr u16 kM4Flags = kKeyInfoPairwise | kKeyInfoMic | kKeyInfoSecure;
constexpr u16 kG1KeyInfo = 0x1382;

constexpr u8 kGtkKdeType = 1;
constexpr u8 kKdeOuiThird = 0xAC;
constexpr u8 kKdeOuiSecond = 0x0F;
constexpr u8 kKdeOuiFirst = 0x00;

constexpr u64 kTuUs = 1024;
constexpr u64 kFirstM1Us = 50000;
constexpr u64 kM1RetryUs = 1000000;
constexpr u32 kM1Retries = 3;

constexpr u32 kScanChannels = 13;
constexpr u64 kScanSlotUs = 20000;
constexpr u64 kScanWindowUs = kScanSlotUs * kScanChannels;
constexpr u32 kScanProbeBytes = 128;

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

u16 read_le16(const u8* at) {
    return static_cast<u16>(at[0] | (at[1] << 8));
}

void write_le16(u8* at, u16 value) {
    at[0] = static_cast<u8>(value);
    at[1] = static_cast<u8>(value >> 8);
}

u16 read_be16(const u8* at) {
    return static_cast<u16>((at[0] << 8) | at[1]);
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

void write_header(u8* out, u8 fc0, u8 fc1, const u8* a1, const u8* a2, const u8* a3,
                  u16 seq) {
    out[0] = fc0;
    out[1] = fc1;
    out[2] = 0;
    out[3] = 0;
    copy_bytes(out + 4, a1, kMacBytes);
    copy_bytes(out + 10, a2, kMacBytes);
    copy_bytes(out + 16, a3, kMacBytes);
    write_le16(out + 22, static_cast<u16>((seq & 0x0FFF) << 4));
}

void write_suite(u8* at, u8 type) {
    at[0] = kKdeOuiFirst;
    at[1] = kKdeOuiSecond;
    at[2] = kKdeOuiThird;
    at[3] = type;
}

void write_snap(u8* out, u16 ethertype) {
    out[0] = 0xAA;
    out[1] = 0xAA;
    out[2] = 0x03;
    out[3] = 0x00;
    out[4] = 0x00;
    out[5] = ethertype == 0x80F3 || ethertype == 0x8137 ? 0xF8 : 0x00;
    out[6] = static_cast<u8>(ethertype >> 8);
    out[7] = static_cast<u8>(ethertype);
}

u64 mix64(u64& state) {
    state += 0x9E3779B97F4A7C15ull;
    u64 value = state;
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
}

void fill_from_seed(u64 state, u8* out, u32 bytes) {
    for (u32 at = 0; at < bytes; at += 8) {
        const u64 value = mix64(state);
        for (u32 i = 0; i < 8 && at + i < bytes; ++i) {
            out[at + i] = static_cast<u8>(value >> (8 * i));
        }
    }
}

usize text_length(const char* text) {
    usize length = 0;
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}

bool uses_psk(ApKind kind) {
    return kind == ApKind::Wpa2 || kind == ApKind::TkipGroup || kind == ApKind::PmfRequired;
}

bool accepts_association(ApKind kind) {
    return kind == ApKind::Open || kind == ApKind::Wpa2;
}

bool read_probe_ssid(const u8* frame, u32 bytes, Ssid& out) {
    out = Ssid{};
    u32 at = kHeaderBytes;
    bool found = false;
    while (at + 2 <= bytes) {
        const u8 id = frame[at];
        const u32 length = frame[at + 1];
        if (length > bytes - at - 2) {
            return false;
        }
        if (id == kElementSsid && !found) {
            found = true;
            const u32 count = length < kSsidMax ? length : kSsidMax;
            copy_bytes(out.bytes, frame + at + 2, count);
            bool blank = true;
            for (u32 i = 0; i < count; ++i) {
                blank = blank && out.bytes[i] == 0;
            }
            out.length = blank ? 0 : static_cast<u8>(count);
        }
        at += 2 + length;
    }
    return true;
}

}

namespace hombre::net::wifi {

ApSim::~ApSim() {
    wipe_keys();
}

void ApSim::configure(const ApSimConfig& config) {
    wipe_keys();
    config_ = config;
    const u32 declared_ssid = config_.ssid.length;
    if (declared_ssid > kSsidMax) {
        config_.ssid.length = static_cast<u8>(kSsidMax);
    }
    if (config_.beacon_interval == 0) {
        config_.beacon_interval = 100;
    }
    zero_bytes(station_, sizeof station_);
    sequence_ = 0;
    queue_head_ = 0;
    queue_count_ = 0;
    to_ds_head_ = 0;
    to_ds_count_ = 0;
    last_data_bytes_ = 0;
    handshakes_ = 0;
    associations_ = 0;
    beaconing_ = true;
    beacon_started_ = false;
    next_beacon_us_ = 0;
    build_rsn();
    if (config_.passphrase != nullptr && crypto::wpa_passphrase_valid(config_.passphrase) &&
        uses_psk(config_.kind)) {
        crypto::pbkdf2_sha1(reinterpret_cast<const u8*>(config_.passphrase),
                            text_length(config_.passphrase), config_.ssid.bytes,
                            config_.ssid.length, crypto::kWpaPskIterations, pmk_,
                            sizeof pmk_);
        pmk_valid_ = true;
    }
}

void ApSim::wipe_keys() {
    crypto::secure_zero(pmk_, sizeof pmk_);
    crypto::secure_zero(ptk_, sizeof ptk_);
    crypto::secure_zero(gtk_, sizeof gtk_);
    crypto::secure_zero(snonce_, sizeof snonce_);
    crypto::secure_zero(anonce_, sizeof anonce_);
    ccmp_wipe(pairwise_tx_);
    ccmp_wipe(pairwise_rx_);
    ccmp_wipe(group_tx_);
    pmk_valid_ = false;
    ptk_valid_ = false;
    gtk_valid_ = false;
    station_has_keys_ = false;
    associated_ = false;
    replay_ = 0;
    m1_retries_ = 0;
}

void ApSim::end_association() {
    crypto::secure_zero(ptk_, sizeof ptk_);
    crypto::secure_zero(gtk_, sizeof gtk_);
    crypto::secure_zero(snonce_, sizeof snonce_);
    ccmp_wipe(pairwise_tx_);
    ccmp_wipe(pairwise_rx_);
    ccmp_wipe(group_tx_);
    ptk_valid_ = false;
    gtk_valid_ = false;
    station_has_keys_ = false;
    associated_ = false;
    replay_ = 0;
    m1_retries_ = 0;
}

void ApSim::build_rsn() {
    rsn_bytes_ = 0;
    if (!access_point_has_rsn()) {
        return;
    }
    rsn_[0] = kElementRsn;
    rsn_[1] = 20;
    write_le16(rsn_ + 2, 1);
    write_suite(rsn_ + 4, config_.kind == ApKind::TkipGroup ? kSuiteTkip : kSuiteCcmp);
    write_le16(rsn_ + 8, 1);
    write_suite(rsn_ + 10, kSuiteCcmp);
    write_le16(rsn_ + 14, 1);
    write_suite(rsn_ + 16, config_.kind == ApKind::Wpa3Only ? kSuiteSae : kSuitePsk);
    write_le16(rsn_ + 20, config_.kind == ApKind::PmfRequired ? kRsnMfpr : 0);
    rsn_bytes_ = 22;
}

bool ApSim::access_point_is_open() const {
    return config_.kind == ApKind::Open;
}

bool ApSim::access_point_has_rsn() const {
    return config_.kind != ApKind::Open && config_.kind != ApKind::Wep;
}

u16 ApSim::capability() const {
    u16 value = kCapabilityEss | kCapabilityShortPreamble | kCapabilityShortSlot;
    if (rsn_bytes_ != 0 || config_.kind == ApKind::Wep) {
        value |= kCapabilityPrivacy;
    }
    return value;
}

u64 ApSim::beacon_interval_us() const {
    return static_cast<u64>(config_.beacon_interval) * kTuUs;
}

u16 ApSim::next_sequence() {
    const u16 value = static_cast<u16>(sequence_ & 0x0FFF);
    sequence_ = static_cast<u16>((sequence_ + 1) & 0x0FFF);
    return value;
}

void ApSim::receive_air(const u8* frame, u32 bytes, u64 now_us) {
    last_now_us_ = now_us;
    if (frame == nullptr || bytes < 2) {
        return;
    }
    const u32 type = (static_cast<u32>(frame[0]) >> 2) & 0x03;
    if (type == kFrameTypeManagement) {
        switch (frame[0]) {
        case kFcProbeRequest:
            handle_probe(frame, bytes, now_us);
            break;
        case kFcAuth:
            handle_auth(frame, bytes, now_us);
            break;
        case kFcAssocRequest:
            handle_assoc(frame, bytes, now_us);
            break;
        case kFcDeauth:
        case kFcDisassoc:
            end_association();
            break;
        default:
            break;
        }
    } else if (type == kFrameTypeData) {
        handle_data(frame, bytes, now_us);
    }
}

u32 ApSim::send_air(u8* out, u32 capacity, u64 now_us) {
    last_now_us_ = now_us;
    if (beaconing_) {
        const u64 interval = beacon_interval_us();
        if (!beacon_started_) {
            next_beacon_us_ = now_us;
            beacon_started_ = true;
        }
        if (now_us >= next_beacon_us_) {
            u8 beacon[kAirFrameBytes];
            const u32 bytes = build_beacon(false, nullptr, now_us, beacon, sizeof beacon);
            if (bytes != 0) {
                queue_frame(beacon, bytes, now_us);
            }
            next_beacon_us_ += interval;
            if (next_beacon_us_ <= now_us) {
                next_beacon_us_ = now_us + interval;
            }
        }
    }
    for (u32 i = 0; i < queue_count_; ++i) {
        const u32 index = (queue_head_ + i) % kAirQueueFrames;
        if (queue_[index].due_us > now_us) {
            continue;
        }
        const u32 bytes = queue_[index].bytes;
        const bool fits = out != nullptr && capacity >= bytes;
        if (fits) {
            copy_bytes(out, queue_[index].data, bytes);
        }
        remove_queued(index);
        return fits ? bytes : 0;
    }
    return 0;
}

bool ApSim::from_ds(const u8* eth, u32 bytes) {
    if (eth == nullptr || bytes < kEthernetHeaderBytes || !associated_) {
        return false;
    }
    if (!access_point_is_open() && !station_has_keys_) {
        return false;
    }
    u8 frame[kAirFrameBytes];
    const u32 length = build_data_frame(eth, bytes, frame, sizeof frame);
    if (length == 0) {
        return false;
    }
    if (access_point_is_open()) {
        queue_frame(frame, length, last_now_us_);
        return true;
    }
    CcmpKey* const key = (eth[0] & 0x01) != 0 ? &group_tx_ : &pairwise_tx_;
    if (!key->installed) {
        return false;
    }
    const u32 protected_bytes = ccmp_encrypt(*key, frame, kHeaderBytes, length, sizeof frame);
    if (protected_bytes == 0) {
        return false;
    }
    last_data_bytes_ = protected_bytes;
    copy_bytes(last_data_, frame, protected_bytes);
    queue_frame(frame, protected_bytes, last_now_us_);
    return true;
}

u32 ApSim::to_ds(u8* out, u32 capacity) {
    if (to_ds_count_ == 0) {
        return 0;
    }
    const EthernetFrame& frame = to_ds_[to_ds_head_];
    const u32 bytes = frame.bytes;
    const bool fits = out != nullptr && capacity >= bytes;
    if (fits) {
        copy_bytes(out, frame.data, bytes);
    }
    to_ds_head_ = (to_ds_head_ + 1) % kEtherQueueFrames;
    --to_ds_count_;
    return fits ? bytes : 0;
}

void ApSim::deauthenticate(u16 reason) {
    u8 frame[kAirFrameBytes];
    const u32 length = build_deauth_frame(reason, frame, sizeof frame);
    if (length != 0) {
        queue_frame(frame, length, last_now_us_);
    }
    end_association();
}

void ApSim::set_beaconing(bool on) {
    beaconing_ = on;
    if (on) {
        next_beacon_us_ = last_now_us_;
        beacon_started_ = true;
    }
}

void ApSim::rekey_group() {
    if (!ptk_valid_ || !gtk_valid_) {
        return;
    }
    ++gtk_generation_;
    fill_from_seed(static_cast<u64>(config_.seed) + gtk_generation_ + 1, gtk_, sizeof gtk_);
    gtk_key_id_ = static_cast<u8>(gtk_key_id_ % 3 + 1);
    ++replay_;
    u8 frame[kMaxEapolBytes];
    const u32 length = build_g1(frame, sizeof frame, replay_);
    if (length == 0) {
        return;
    }
    queue_eapol(frame, length, last_now_us_);
    u8 key[16];
    copy_bytes(key, gtk_, sizeof key);
    ccmp_install(group_tx_, key, gtk_key_id_, 0);
    crypto::secure_zero(key, sizeof key);
}

void ApSim::resend_m3() {
    if (!ptk_valid_) {
        return;
    }
    ++replay_;
    u8 frame[kMaxEapolBytes];
    const u32 length = build_m3(frame, sizeof frame, replay_);
    if (length != 0) {
        queue_eapol(frame, length, last_now_us_);
    }
}

void ApSim::replay_last_data() {
    if (last_data_bytes_ == 0) {
        return;
    }
    queue_frame(last_data_, last_data_bytes_, last_now_us_);
}

void ApSim::send_plain_data(const u8* eth, u32 bytes) {
    if (eth == nullptr || bytes < kEthernetHeaderBytes || bytes > kMaxFrameBytes) {
        return;
    }
    u8 frame[kAirFrameBytes];
    const u32 length = build_data_frame(eth, bytes, frame, sizeof frame);
    if (length != 0) {
        queue_frame(frame, length, last_now_us_);
    }
}

u32 ApSim::handshakes() const {
    return handshakes_;
}

u32 ApSim::associations() const {
    return associations_;
}

bool ApSim::station_has_keys() const {
    return station_has_keys_;
}

const ApSimConfig& ApSim::config() const {
    return config_;
}

void ApSim::start_handshake(u64 now_us) {
    station_has_keys_ = false;
    ptk_valid_ = false;
    m1_retries_ = 0;
    replay_ = 0;
    gtk_generation_ = 0;
    gtk_key_id_ = 1;
    ccmp_wipe(pairwise_tx_);
    ccmp_wipe(pairwise_rx_);
    ccmp_wipe(group_tx_);
    fill_from_seed(config_.seed, anonce_, sizeof anonce_);
    fill_from_seed(static_cast<u64>(config_.seed) + 1, gtk_, sizeof gtk_);
    gtk_valid_ = true;
    if (config_.kind != ApKind::Wpa2 || !pmk_valid_) {
        return;
    }
    replay_ = 1;
    schedule_m1(now_us + kFirstM1Us);
}

void ApSim::schedule_m1(u64 due_us) {
    u8 frame[kMaxEapolBytes];
    const u32 length = build_m1(frame, sizeof frame, replay_);
    if (length != 0) {
        queue_eapol(frame, length, due_us);
    }
}

void ApSim::handle_probe(const u8* frame, u32 bytes, u64 now_us) {
    if (bytes < kHeaderBytes) {
        return;
    }
    Ssid wanted{};
    if (!read_probe_ssid(frame, bytes, wanted)) {
        return;
    }
    if (config_.hidden && wanted.length == 0) {
        return;
    }
    if (wanted.length != 0 && !ssid_equal(wanted, config_.ssid)) {
        return;
    }
    u8 response[kAirFrameBytes];
    const u32 length = build_beacon(true, frame + 10, now_us, response, sizeof response);
    if (length != 0) {
        queue_frame(response, length, now_us);
    }
}

void ApSim::handle_auth(const u8* frame, u32 bytes, u64 now_us) {
    if (bytes < kHeaderBytes + kAuthBodyBytes) {
        return;
    }
    if (read_le16(frame + kHeaderBytes) != 0 ||
        read_le16(frame + kHeaderBytes + 2) != kAuthSequenceRequest) {
        return;
    }
    const bool unsupported = config_.kind == ApKind::Wep || config_.kind == ApKind::Wpa3Only;
    const u16 status = unsupported ? kStatusAuthUnsupported : kStatusSuccess;
    u8 response[kHeaderBytes + kAuthBodyBytes];
    write_header(response, kFcAuth, 0, frame + 10, config_.bssid, config_.bssid,
                 next_sequence());
    write_le16(response + kHeaderBytes, 0);
    write_le16(response + kHeaderBytes + 2, kAuthSequenceResponse);
    write_le16(response + kHeaderBytes + 4, status);
    queue_frame(response, sizeof response, now_us);
}

void ApSim::handle_assoc(const u8* frame, u32 bytes, u64 now_us) {
    if (bytes < kHeaderBytes + kAssocBodyBytes) {
        return;
    }
    const bool accepted = accepts_association(config_.kind);
    const u16 status = accepted ? kStatusSuccess : kStatusAssocUnsupported;
    u8 response[kHeaderBytes + kResponseBodyBytes];
    write_header(response, kFcAssocResponse, 0, frame + 10, config_.bssid, config_.bssid,
                 next_sequence());
    write_le16(response + kHeaderBytes, capability());
    write_le16(response + kHeaderBytes + 2, status);
    write_le16(response + kHeaderBytes + 4,
               accepted ? static_cast<u16>(kAid | kAidOnAir) : static_cast<u16>(0));
    queue_frame(response, sizeof response, now_us);
    if (!accepted) {
        end_association();
        return;
    }
    ++associations_;
    associated_ = true;
    zero_bytes(station_, sizeof station_);
    copy_bytes(station_, frame + 10, kMacBytes);
    start_handshake(now_us);
}

void ApSim::handle_data(const u8* frame, u32 bytes, u64 now_us) {
    const u32 header = header_length(frame, bytes);
    if (header == 0 || bytes > kAirFrameBytes) {
        return;
    }
    u8 copy[kAirFrameBytes];
    copy_bytes(copy, frame, bytes);
    u32 frame_bytes = bytes;
    const bool protected_frame = (copy[1] & kProtected) != 0;
    if (protected_frame) {
        u32 out_bytes = 0;
        if (ccmp_decrypt(pairwise_rx_, copy, header, frame_bytes, out_bytes) !=
            CcmpResult::Ok) {
            return;
        }
        frame_bytes = out_bytes;
    }
    if (frame_bytes < header + kSnapBytes) {
        return;
    }
    u8* const snap = copy + header;
    if (snap[0] != 0xAA || snap[1] != 0xAA || snap[2] != 0x03 || snap[3] != 0x00 ||
        snap[4] != 0x00 || (snap[5] != 0x00 && snap[5] != 0xF8)) {
        return;
    }
    const u16 ethertype = read_be16(snap + 6);
    if (!protected_frame && ethertype == 0x888E) {
        handle_eapol(snap + kSnapBytes, frame_bytes - header - kSnapBytes, now_us);
        return;
    }
    if (!protected_frame && !access_point_is_open()) {
        return;
    }
    if (protected_frame && !station_has_keys_) {
        return;
    }

    const u32 payload = frame_bytes - header - kSnapBytes;
    if (kEthernetHeaderBytes + payload > kMaxFrameBytes) {
        return;
    }
    u8 eth[kMaxFrameBytes];
    copy_bytes(eth, copy + 16, kMacBytes);       // A3 is the destination
    copy_bytes(eth + 6, copy + 10, kMacBytes);   // A2 is the source
    eth[12] = snap[6];
    eth[13] = snap[7];
    copy_bytes(eth + kEthernetHeaderBytes, snap + kSnapBytes, payload);
    queue_ethernet(eth, kEthernetHeaderBytes + payload);
}

void ApSim::handle_eapol(const u8* eapol, u32 bytes, u64 now_us) {
    if (eapol == nullptr || bytes < kEapolHeaderBytes || eapol[1] != kPacketTypeKey) {
        return;
    }
    if (eapol[0] < 1 || eapol[0] > 3) {
        return;
    }
    const u32 body = read_be16(eapol + kEapolBodyLengthOffset);
    if (body < kEapolKeyDescriptorBytes) {
        return;
    }
    const u32 total = kEapolHeaderBytes + body;
    if (total > bytes || total > kMaxEapolBytes) {
        return;
    }
    if (eapol[kEapolDescriptorOffset] != kDescriptorRsn) {
        return;
    }
    const u16 key_info = read_be16(eapol + kEapolKeyInfoOffset);
    if ((key_info & kDescriptorVersionMask) != kDescriptorVersion) {
        return;
    }
    if ((key_info & kKeyInfoFlags) == kM2Flags) {
        handle_m2(eapol, total, now_us);
    } else if ((key_info & kKeyInfoFlags) == kM4Flags) {
        handle_m4(eapol, total);
    }
}

void ApSim::handle_m2(const u8* eapol, u32 total, u64 now_us) {
    if (!associated_ || !pmk_valid_) {
        return;
    }
    copy_bytes(snonce_, eapol + kEapolNonceOffset, kNonceBytes);
    derive_ptk();
    if (!mic_matches(eapol, total)) {
        bad_m2(now_us);
        return;
    }
    u8 frame[kMaxEapolBytes];
    const u32 length = build_m3(frame, sizeof frame, replay_);
    if (length != 0) {
        queue_eapol(frame, length, now_us);
    }
}

void ApSim::handle_m4(const u8* eapol, u32 total) {
    if (!associated_ || !ptk_valid_ || !mic_matches(eapol, total)) {
        return;
    }
    station_has_keys_ = true;
    ++handshakes_;
    u8 tk[16];
    u8 group[16];
    copy_bytes(tk, ptk_ + kTkOffset, sizeof tk);
    ccmp_install(pairwise_tx_, tk, 0, 0);
    ccmp_install(pairwise_rx_, tk, 0, 0);
    if (gtk_valid_) {
        copy_bytes(group, gtk_, sizeof group);
        ccmp_install(group_tx_, group, gtk_key_id_, 0);
    }
    crypto::secure_zero(tk, sizeof tk);
    crypto::secure_zero(group, sizeof group);
}

void ApSim::bad_m2(u64 now_us) {
    if (m1_retries_ < kM1Retries) {
        ++m1_retries_;
        ++replay_;
        schedule_m1(now_us + kM1RetryUs);
        return;
    }
    u8 frame[kAirFrameBytes];
    const u32 length = build_deauth_frame(kReasonHandshakeTimeout, frame, sizeof frame);
    if (length != 0) {
        queue_frame(frame, length, now_us);
    }
    end_association();
}

void ApSim::derive_ptk() {
    u8 data[2 * kMacBytes + 2 * kNonceBytes];
    const bool ap_first = compare_bytes(config_.bssid, station_, kMacBytes) <= 0;
    copy_bytes(data, ap_first ? config_.bssid : station_, kMacBytes);
    copy_bytes(data + kMacBytes, ap_first ? station_ : config_.bssid, kMacBytes);
    const bool anonce_first = compare_bytes(anonce_, snonce_, kNonceBytes) <= 0;
    copy_bytes(data + 2 * kMacBytes, anonce_first ? anonce_ : snonce_, kNonceBytes);
    copy_bytes(data + 2 * kMacBytes + kNonceBytes, anonce_first ? snonce_ : anonce_,
               kNonceBytes);
    crypto::prf_sha1(pmk_, sizeof pmk_, "Pairwise key expansion", data, sizeof data, ptk_,
                     sizeof ptk_);
    crypto::secure_zero(data, sizeof data);
    ptk_valid_ = true;
}

bool ApSim::mic_matches(const u8* eapol, u32 bytes) const {
    if (!ptk_valid_ || bytes < kEapolKeyDataOffset || bytes > kMaxEapolBytes) {
        return false;
    }
    u8 copy[kMaxEapolBytes];
    copy_bytes(copy, eapol, bytes);
    zero_bytes(copy + kEapolMicOffset, kMicBytes);
    u8 digest[crypto::kSha1Bytes];
    crypto::hmac_sha1(ptk_, kKckBytes, copy, bytes, digest);
    u8 difference = 0;
    for (u32 i = 0; i < kMicBytes; ++i) {
        difference = static_cast<u8>(difference | (digest[i] ^ eapol[kEapolMicOffset + i]));
    }
    crypto::secure_zero(digest, sizeof digest);
    crypto::secure_zero(copy, sizeof copy);
    return difference == 0;
}

u32 ApSim::build_key_frame(u16 key_info, u64 replay, const u8* nonce, u64 rsc,
                           const u8* key_data, u32 key_data_bytes, u8* out,
                           u32 capacity) const {
    const u32 length = kEapolKeyDataOffset + key_data_bytes;
    if (out == nullptr || capacity < length) {
        return 0;
    }
    zero_bytes(out, length);
    out[0] = kProtocolVersion;
    out[1] = kPacketTypeKey;
    write_be16(out + kEapolBodyLengthOffset,
               static_cast<u16>(kEapolKeyDescriptorBytes + key_data_bytes));
    out[kEapolDescriptorOffset] = kDescriptorRsn;
    write_be16(out + kEapolKeyInfoOffset, key_info);
    write_be16(out + kEapolKeyLengthOffset, 0);
    write_be64(out + kEapolReplayOffset, replay);
    if (nonce != nullptr) {
        copy_bytes(out + kEapolNonceOffset, nonce, kNonceBytes);
    }
    for (u32 i = 0; i < 8; ++i) {
        out[kEapolRscOffset + i] = static_cast<u8>(rsc >> (8 * i));
    }
    write_be16(out + kEapolKeyDataLengthOffset, static_cast<u16>(key_data_bytes));
    if (key_data_bytes != 0) {
        copy_bytes(out + kEapolKeyDataOffset, key_data, key_data_bytes);
    }
    if (ptk_valid_ && (key_info & kKeyInfoMic) != 0) {
        u8 digest[crypto::kSha1Bytes];
        crypto::hmac_sha1(ptk_, kKckBytes, out, length, digest);
        copy_bytes(out + kEapolMicOffset, digest, kMicBytes);
        crypto::secure_zero(digest, sizeof digest);
    }
    return length;
}

u32 ApSim::build_m1(u8* out, u32 capacity, u64 replay) const {
    return build_key_frame(kM1KeyInfo, replay, anonce_, 0, nullptr, 0, out, capacity);
}

u32 ApSim::build_m3(u8* out, u32 capacity, u64 replay) const {
    if (!ptk_valid_ || rsn_bytes_ == 0 || !gtk_valid_) {
        return 0;
    }
    u8 plain[kMaxRsnBytes + 32]{};
    u32 at = 0;
    copy_bytes(plain, rsn_, rsn_bytes_);
    at += rsn_bytes_;
    plain[at++] = kElementVendor;
    plain[at++] = kGtkKdeBytes;
    plain[at++] = kKdeOuiFirst;
    plain[at++] = kKdeOuiSecond;
    plain[at++] = kKdeOuiThird;
    plain[at++] = kGtkKdeType;
    plain[at++] = gtk_key_id_;
    plain[at++] = 0;
    copy_bytes(plain + at, gtk_, sizeof gtk_);
    at += sizeof gtk_;
    while (at % kKeyBlockBytes != 0) {
        plain[at++] = kElementVendor;
        while (at % kKeyBlockBytes != 0) {
            plain[at++] = 0;
        }
    }
    u8 kek[16];
    copy_bytes(kek, ptk_ + kKckBytes, sizeof kek);
    u8 wrapped[kMaxRsnBytes + 40]{};
    crypto::aes_key_wrap(kek, plain, at / kKeyBlockBytes, wrapped);
    const u32 length = build_key_frame(kM3KeyInfo, replay, anonce_, 0, wrapped,
                                       at + kKeyBlockBytes, out, capacity);
    crypto::secure_zero(kek, sizeof kek);
    crypto::secure_zero(plain, sizeof plain);
    crypto::secure_zero(wrapped, sizeof wrapped);
    return length;
}

u32 ApSim::build_g1(u8* out, u32 capacity, u64 replay) const {
    if (!ptk_valid_ || !gtk_valid_) {
        return 0;
    }
    u8 plain[3 * kKeyBlockBytes]{};
    u32 at = 0;
    plain[at++] = kElementVendor;
    plain[at++] = kGtkKdeBytes;
    plain[at++] = kKdeOuiFirst;
    plain[at++] = kKdeOuiSecond;
    plain[at++] = kKdeOuiThird;
    plain[at++] = kGtkKdeType;
    plain[at++] = gtk_key_id_;
    plain[at++] = 0;
    copy_bytes(plain + at, gtk_, sizeof gtk_);
    at += sizeof gtk_;
    u8 kek[16];
    copy_bytes(kek, ptk_ + kKckBytes, sizeof kek);
    u8 wrapped[4 * kKeyBlockBytes]{};
    crypto::aes_key_wrap(kek, plain, at / kKeyBlockBytes, wrapped);
    const u32 length = build_key_frame(kG1KeyInfo, replay, nullptr, 0, wrapped,
                                       at + kKeyBlockBytes, out, capacity);
    crypto::secure_zero(kek, sizeof kek);
    crypto::secure_zero(plain, sizeof plain);
    crypto::secure_zero(wrapped, sizeof wrapped);
    return length;
}

u32 ApSim::build_beacon(bool probe, const u8* da, u64 now_us, u8* out, u32 capacity) {
    const u32 declared_ssid = config_.ssid.length;
    const u32 ssid_bytes = declared_ssid < kSsidMax ? declared_ssid : kSsidMax;
    const u32 announced_bytes = config_.hidden && !probe ? 0u : ssid_bytes;
    const u32 length = kHeaderBytes + kBeaconBodyBytes + 2 + announced_bytes +
                       (2 + kRateBytes) + 3 + (2 + kExtendedRateBytes) + rsn_bytes_;
    if (out == nullptr || capacity < length) {
        return 0;
    }
    const u8* const a1 = probe && da != nullptr ? da : kBroadcast;
    write_header(out, probe ? kFcProbeResponse : kFcBeacon, 0, a1, config_.bssid,
                 config_.bssid, next_sequence());
    u32 at = kHeaderBytes;
    for (u32 i = 0; i < 8; ++i) {
        out[at++] = static_cast<u8>(now_us >> (8 * i));
    }
    write_le16(out + at, config_.beacon_interval);
    at += 2;
    write_le16(out + at, capability());
    at += 2;
    out[at++] = kElementSsid;
    out[at++] = static_cast<u8>(announced_bytes);
    copy_bytes(out + at, config_.ssid.bytes, announced_bytes);
    at += announced_bytes;
    out[at++] = kElementSupportedRates;
    out[at++] = static_cast<u8>(kRateBytes);
    copy_bytes(out + at, kRates, kRateBytes);
    at += kRateBytes;
    out[at++] = kElementDs;
    out[at++] = 1;
    out[at++] = config_.channel;
    out[at++] = kElementExtendedRates;
    out[at++] = static_cast<u8>(kExtendedRateBytes);
    copy_bytes(out + at, kExtendedRates, kExtendedRateBytes);
    at += kExtendedRateBytes;
    if (rsn_bytes_ != 0) {
        copy_bytes(out + at, rsn_, rsn_bytes_);
        at += rsn_bytes_;
    }
    return at;
}

u32 ApSim::build_data_frame(const u8* eth, u32 bytes, u8* out, u32 capacity) {
    if (eth == nullptr || bytes < kEthernetHeaderBytes) {
        return 0;
    }
    const u32 payload = bytes - kEthernetHeaderBytes;
    const u32 length = kHeaderBytes + kSnapBytes + payload;
    if (out == nullptr || capacity < length) {
        return 0;
    }
    write_header(out, kFcData, kFromDs, eth, config_.bssid, eth + 6, next_sequence());
    write_snap(out + kHeaderBytes, read_be16(eth + 12));
    copy_bytes(out + kHeaderBytes + kSnapBytes, eth + kEthernetHeaderBytes, payload);
    return length;
}

u32 ApSim::build_deauth_frame(u16 reason, u8* out, u32 capacity) {
    const u32 length =
        build_deauth(config_.bssid, station_, reason, next_sequence(), out, capacity);
    if (length != 0) {
        copy_bytes(out + 16, config_.bssid, kMacBytes);   // A3 is the BSSID
    }
    return length;
}

void ApSim::queue_eapol(const u8* eapol, u32 bytes, u64 due_us) {
    const u32 length = kHeaderBytes + kSnapBytes + bytes;
    if (eapol == nullptr || bytes == 0 || length > kAirFrameBytes) {
        return;
    }
    u8 frame[kAirFrameBytes];
    write_header(frame, kFcData, kFromDs, station_, config_.bssid, config_.bssid,
                 next_sequence());
    write_snap(frame + kHeaderBytes, 0x888E);
    copy_bytes(frame + kHeaderBytes + kSnapBytes, eapol, bytes);
    queue_frame(frame, length, due_us);
}

void ApSim::queue_frame(const u8* frame, u32 bytes, u64 due_us) {
    if (frame == nullptr || bytes == 0 || bytes > kAirFrameBytes ||
        queue_count_ == kAirQueueFrames) {
        return;
    }
    QueuedFrame& entry = queue_[(queue_head_ + queue_count_) % kAirQueueFrames];
    entry.bytes = bytes;
    entry.due_us = due_us;
    copy_bytes(entry.data, frame, bytes);
    ++queue_count_;
}

void ApSim::remove_queued(u32 index) {
    while (index != (queue_head_ + queue_count_ - 1) % kAirQueueFrames) {
        const u32 next = (index + 1) % kAirQueueFrames;
        queue_[index] = queue_[next];
        index = next;
    }
    --queue_count_;
}

void ApSim::queue_ethernet(const u8* eth, u32 bytes) {
    if (eth == nullptr || bytes == 0 || bytes > kMaxFrameBytes ||
        to_ds_count_ == kEtherQueueFrames) {
        return;
    }
    EthernetFrame& entry = to_ds_[(to_ds_head_ + to_ds_count_) % kEtherQueueFrames];
    entry.bytes = bytes;
    copy_bytes(entry.data, eth, bytes);
    ++to_ds_count_;
}

void SimRadio::add(ApSim& ap) {
    if (count_ < kMaxSimAps) {
        aps_[count_++] = &ap;
    }
}

void SimRadio::set_clock(u64 (*now_us)()) {
    clock_ = now_us;
}

void SimRadio::set_mac(const u8 (&mac)[kMacBytes]) {
    copy_bytes(mac_, mac, kMacBytes);
}

Radio SimRadio::radio() {
    Radio radio;
    radio.ctx = this;
    radio.name = "sim-radio";
    copy_bytes(radio.mac, mac_, kMacBytes);
    radio.channel_count = kScanChannels;
    for (u32 i = 0; i < kScanChannels; ++i) {
        RadioChannel& channel = radio.channels[i];
        channel.number = static_cast<u8>(i + 1);
        channel.five_ghz = false;
        channel.active = true;
        channel.radar = false;
        channel.max_dbm = 20;
    }
    radio.service = &SimRadio::service;
    radio.busy = &SimRadio::busy;
    radio.scan = &SimRadio::scan;
    radio.join = &SimRadio::join;
    radio.associate = &SimRadio::associate;
    radio.leave = &SimRadio::leave;
    radio.send = &SimRadio::send;
    radio.receive = &SimRadio::receive;
    radio.missed_beacons = &SimRadio::missed_beacons;
    return radio;
}

u64 SimRadio::now_us() const {
    return clock_ != nullptr ? clock_() : 0;
}

void SimRadio::advance(u64 now) {
    if (!scanning_) {
        return;
    }
    const u64 elapsed = now >= scan_start_us_ ? now - scan_start_us_ : 0;
    if (elapsed >= kScanWindowUs) {
        scanning_ = false;
        channel_ = scan_return_channel_;
        return;
    }
    const u32 index = static_cast<u32>(elapsed / kScanSlotUs);
    channel_ = static_cast<u8>(index + 1);
    if ((scan_probed_ & (1u << index)) != 0) {
        return;
    }
    scan_probed_ |= 1u << index;
    probe_channel(now);
}

void SimRadio::probe_channel(u64 now) {
    u8 frame[kScanProbeBytes];
    const u32 bytes = build_probe_request(
        mac_, scan_directed_ ? &scan_ssid_ : nullptr,
        static_cast<u16>(sequence_++ & 0x0FFF), frame, sizeof frame);
    if (bytes == 0) {
        return;
    }
    for (u32 i = 0; i < count_; ++i) {
        if (aps_[i]->config().channel == channel_) {
            aps_[i]->receive_air(frame, bytes, now);
        }
    }
}

ApSim* SimRadio::find(const u8 (&bssid)[kMacBytes]) const {
    for (u32 i = 0; i < count_; ++i) {
        if (same_bytes(aps_[i]->config().bssid, bssid, kMacBytes)) {
            return aps_[i];
        }
    }
    return nullptr;
}

RadioState SimRadio::service(void* ctx) {
    SimRadio* const self = static_cast<SimRadio*>(ctx);
    self->advance(self->now_us());
    return RadioState::Ready;
}

bool SimRadio::busy(void* ctx) {
    SimRadio* const self = static_cast<SimRadio*>(ctx);
    self->advance(self->now_us());
    return self->scanning_;
}

bool SimRadio::scan(void* ctx, const Ssid* ssid) {
    SimRadio* const self = static_cast<SimRadio*>(ctx);
    const u64 now = self->now_us();
    self->advance(now);
    if (self->scanning_) {
        return false;
    }
    self->scanning_ = true;
    self->scan_start_us_ = now;
    self->scan_return_channel_ = self->channel_;
    self->scan_probed_ = 0;
    self->scan_directed_ = ssid != nullptr && ssid->length != 0;
    self->scan_ssid_ = ssid != nullptr ? *ssid : Ssid{};
    self->advance(now);
    return true;
}

bool SimRadio::join(void* ctx, const JoinParams& p) {
    SimRadio* const self = static_cast<SimRadio*>(ctx);
    const u64 now = self->now_us();
    self->advance(now);
    if (p.channel != 0) {
        self->channel_ = p.channel;
    }
    self->joined_ = self->find(p.bssid);
    self->associated_ = false;
    self->last_beacon_us_ = now;
    return true;
}

bool SimRadio::associate(void* ctx, const JoinParams& p) {
    SimRadio* const self = static_cast<SimRadio*>(ctx);
    const u64 now = self->now_us();
    self->advance(now);
    if (p.channel != 0) {
        self->channel_ = p.channel;
    }
    self->joined_ = self->find(p.bssid);
    self->associated_ = self->joined_ != nullptr;
    self->last_beacon_us_ = now;
    return self->associated_;
}

bool SimRadio::leave(void* ctx) {
    SimRadio* const self = static_cast<SimRadio*>(ctx);
    self->joined_ = nullptr;
    self->associated_ = false;
    return true;
}

bool SimRadio::send(void* ctx, const u8* frame, u32 bytes) {
    SimRadio* const self = static_cast<SimRadio*>(ctx);
    const u64 now = self->now_us();
    self->advance(now);
    if (frame == nullptr) {
        return false;
    }
    for (u32 i = 0; i < self->count_; ++i) {
        if (self->aps_[i]->config().channel == self->channel_) {
            self->aps_[i]->receive_air(frame, bytes, now);
        }
    }
    return true;
}

u32 SimRadio::receive(void* ctx, u8* out, u32 capacity, RxInfo& info) {
    SimRadio* const self = static_cast<SimRadio*>(ctx);
    const u64 now = self->now_us();
    self->advance(now);
    for (u32 i = 0; i < self->count_; ++i) {
        ApSim* const ap = self->aps_[i];
        if (ap->config().channel != self->channel_) {
            continue;
        }
        const u32 bytes = ap->send_air(out, capacity, now);
        if (bytes == 0) {
            continue;
        }
        info.signal_dbm = ap->config().signal_dbm;
        info.channel = ap->config().channel;
        if (ap == self->joined_ && out != nullptr && out[0] == kFcBeacon) {
            self->last_beacon_us_ = now;
        }
        return bytes;
    }
    return 0;
}

u32 SimRadio::missed_beacons(void* ctx) {
    SimRadio* const self = static_cast<SimRadio*>(ctx);
    if (!self->associated_ || self->joined_ == nullptr) {
        return 0;
    }
    const u64 interval =
        static_cast<u64>(self->joined_->config().beacon_interval) * kTuUs;
    if (interval == 0) {
        return 0;
    }
    const u64 now = self->now_us();
    const u64 since = now >= self->last_beacon_us_ ? now - self->last_beacon_us_ : 0;
    const u64 missed = since / interval;
    return missed > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<u32>(missed);
}

}
