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

#include "wifi_station.hpp"

#include "../crypto/hmac_sha1.hpp"
#include "../crypto/wipe.hpp"
#include "../format.hpp"
#include "../random.hpp"

namespace {

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::wifi;

constexpr u32 kEthernetHeaderBytes = 14;
constexpr u32 kA1Offset = 4;
constexpr u32 kA2Offset = 10;
constexpr u32 kA3Offset = 16;

constexpr u8 kFcAssocResponse = 0x10;
constexpr u8 kFcReassocResponse = 0x30;
constexpr u8 kFcProbeResponse = 0x50;
constexpr u8 kFcBeacon = 0x80;
constexpr u8 kFcDisassoc = 0xA0;
constexpr u8 kFcAuth = 0xB0;
constexpr u8 kFcDeauth = 0xC0;

constexpr u32 kFrameTypeManagement = 0;
constexpr u32 kFrameTypeData = 2;
constexpr u8 kDsBits = 0x03;
constexpr u8 kFromDs = 0x02;
constexpr u8 kMoreFragments = 0x04;
constexpr u8 kProtected = 0x40;
constexpr u32 kSequenceOffset = 22;
constexpr u8 kFragmentMask = 0x0F;
constexpr u8 kNoDataSubtype = 0x40;   // byte 0: the null-function data subtypes

constexpr u16 kCapabilityShortPreamble = 0x0020;
constexpr u16 kCapabilityShortSlot = 0x0400;

constexpr u16 kAuthAlgorithmOpen = 0;
constexpr u16 kAuthSequenceReply = 2;
constexpr u16 kAuthStatusSuccess = 0;
constexpr u16 kMaxAid = 2007;

constexpr u16 kReasonLeaving = 3;
constexpr u16 kReasonHandshakeTimeout = 15;

constexpr u16 kEtherTypeEapol = 0x888E;
constexpr u32 kEapolKeyInfoOffset = 5;
constexpr u16 kKeyInfoInstall = 0x0040;

constexpr u64 kMillisecondUs = 1000;
constexpr u64 kSecondUs = 1000 * kMillisecondUs;
constexpr u64 kReplyTimeoutUs = 300 * kMillisecondUs;
constexpr u32 kReplyTries = 3;
constexpr u64 kTuneTimeoutUs = 2 * kSecondUs;
constexpr u64 kHandshakeUs = 3 * kSecondUs;
constexpr u64 kRejoinUs = kSecondUs;
constexpr u64 kProbeAnswerUs = kSecondUs;
constexpr u64 kSilenceUs = 30 * kSecondUs;
constexpr u64 kBssMaxAgeUs = 60 * kSecondUs;
constexpr u32 kMissedBeaconLimit = 6;
constexpr u64 kRetryUs[] = {2 * kSecondUs, 5 * kSecondUs, 10 * kSecondUs, 30 * kSecondUs};
constexpr u32 kRetrySteps = sizeof(kRetryUs) / sizeof(kRetryUs[0]);
constexpr u64 kRetryLastUs = 60 * kSecondUs;
constexpr u32 kWrongPasswordHandshakes = 2;
constexpr u64 kWrongPasswordRetryUs = 60'000'000;
constexpr u64 kAvoidUs = 60 * kSecondUs;
constexpr u32 kLinkMbps = 54;
constexpr u32 kHexPskDigits = 64;

void copy_bytes(u8* dst, const u8* src, u32 bytes) {
    for (u32 i = 0; i < bytes; ++i) {
        dst[i] = src[i];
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

bool is_group(const u8* address) {
    return (address[0] & 0x01) != 0;
}

u16 read_be16(const u8* at) {
    return static_cast<u16>((at[0] << 8) | at[1]);
}

// One log line in a fixed buffer; text that does not fit is cut off.
class Line {
public:
    Line& text(const char* s) {
        while (s != nullptr && *s != '\0' && length_ + 1 < sizeof buffer_) {
            buffer_[length_++] = *s++;
        }
        return *this;
    }

    Line& dec(u64 value) {
        char digits[24];
        if (format_u64(digits, sizeof digits, value, 10) != 0) {
            text(digits);
        }
        return *this;
    }

    Line& signed_dec(i32 value) {
        if (value < 0) {
            text("-");
            return dec(static_cast<u64>(-static_cast<i64>(value)));
        }
        return dec(static_cast<u64>(value));
    }

    Line& ssid(const Ssid& ssid) {
        char name[kSsidBytes + 1];
        format_ssid(ssid, name);
        return text("\"").text(name).text("\"");
    }

    Line& mac(const u8 (&mac)[kMacBytes]) {
        char digits[18];
        format_mac(mac, digits);
        return text(digits);
    }

    const char* finish() {
        buffer_[length_] = '\0';
        return buffer_;
    }

private:
    char buffer_[128]{};
    u32 length_ = 0;
};

}

namespace hombre::net::wifi {

Station::~Station() {
    wipe_secrets();
}

void Station::wipe_secrets() {
    derive_.wipe();
    crypto::secure_zero(psk_, sizeof psk_);
    has_psk_ = false;
    supplicant_.wipe();
    ccmp_wipe(pairwise_);
    ccmp_wipe(group_);
}

void Station::wipe() {
    wipe_secrets();
    crypto::secure_zero(rx_, sizeof rx_);
    rx_head_ = 0;
    rx_count_ = 0;
    crypto::secure_zero(air_, sizeof air_);
    crypto::secure_zero(tx_, sizeof tx_);
    crypto::secure_zero(eth_, sizeof eth_);
    crypto::secure_zero(reply_, sizeof reply_);
}

void Station::attach(const Radio& radio, const StationHooks& hooks) {
    radio_ = radio;
    hooks_ = hooks;
    attached_ = radio.service != nullptr && radio.busy != nullptr && radio.scan != nullptr &&
                radio.join != nullptr && radio.associate != nullptr &&
                radio.leave != nullptr && radio.send != nullptr &&
                radio.receive != nullptr && radio.missed_beacons != nullptr;
    radio_state_ = attached_ ? RadioState::Starting : RadioState::NoCard;
    now_us_ = clock();
}

u64 Station::clock() const {
    return hooks_.now_us != nullptr ? hooks_.now_us() : 0;
}

void Station::log(const char* line) const {
    if (hooks_.log != nullptr) {
        hooks_.log(line);
    }
}

void Station::set_enabled(bool on) {
    if (on == !disabled_) {
        return;
    }
    if (!on) {
        leave_network(kReasonLeaving);
        disabled_ = true;
        rx_count_ = 0;
        scan_requested_ = false;
        return;
    }
    disabled_ = false;
    bad_handshakes_ = 0;
    retry_index_ = 0;
    not_found_logged_ = false;
    unsupported_logged_ = false;
    if (wanted_.length != 0 && phase_ != Phase::Deriving) {
        enter_searching(0, true);
    }
}

bool Station::choose(const Ssid& ssid, const char* passphrase) {
    if (ssid.length == 0 || ssid.length > kSsidBytes) {
        return false;
    }
    u32 length = 0;
    if (passphrase != nullptr) {
        while (length <= kPassphraseMax && passphrase[length] != '\0') {
            ++length;
        }
    }
    if (length > kPassphraseMax) {
        return false;
    }

    u8 psk[32];
    const bool open = length == 0;
    const bool hex = length == kHexPskDigits;
    if (hex) {
        if (!crypto::wpa_parse_hex_psk(passphrase, psk)) {
            crypto::secure_zero(psk, sizeof psk);
            return false;
        }
    } else if (!open && !crypto::wpa_passphrase_valid(passphrase)) {
        return false;
    }

    change_network();
    wanted_ = ssid;
    wanted_security_ = open ? Security::Open : Security::Wpa2Psk;
    if (open) {
        save_pending_ = true;
        enter_searching(0, true);
        return true;
    }
    if (hex) {
        copy_bytes(psk_, psk, sizeof psk_);
        crypto::secure_zero(psk, sizeof psk);
        has_psk_ = true;
        save_pending_ = true;
        enter_searching(0, true);
        return true;
    }
    // The derived key is offered for saving once it exists.
    save_pending_ = false;
    if (!derive_.start(reinterpret_cast<const u8*>(passphrase), length, wanted_.bytes,
                       wanted_.length, crypto::kWpaPskIterations, sizeof psk_)) {
        wanted_ = Ssid{};
        return false;
    }
    phase_ = Phase::Deriving;
    return true;
}

void Station::restore(const SavedNetwork& network) {
    change_network();
    if (network.ssid.length == 0 || network.ssid.length > kSsidBytes) {
        return;
    }
    if (network.security == Security::Wpa2Psk) {
        if (!network.has_psk) {
            return;
        }
        copy_bytes(psk_, network.psk, sizeof psk_);
        has_psk_ = true;
    } else if (network.security != Security::Open) {
        return;
    }
    wanted_ = network.ssid;
    wanted_security_ = network.security;
    enter_searching(0, true);
}

void Station::forget() {
    change_network();
    save_pending_ = true;
}

void Station::request_scan() {
    scan_requested_ = true;
}

void Station::change_network() {
    leave_network(kReasonLeaving);
    derive_.wipe();
    crypto::secure_zero(psk_, sizeof psk_);
    has_psk_ = false;
    wanted_ = Ssid{};
    wanted_security_ = Security::Open;
    bad_handshakes_ = 0;
    retry_index_ = 0;
    not_found_logged_ = false;
    unsupported_ = false;
    unsupported_logged_ = false;
    force_scan_ = false;
    phase_ = Phase::Idle;
}

void Station::enter_searching(u64 delay_us, bool scan_first) {
    if (wanted_.length == 0) {
        phase_ = Phase::Idle;
        return;
    }
    phase_ = Phase::Searching;
    search_after_us_ = now_us_ + delay_us;
    next_scan_us_ = search_after_us_;
    force_scan_ = scan_first;
}

u64 Station::backoff_us() {
    if (retry_index_ >= kRetrySteps) {
        return kRetryLastUs;
    }
    return kRetryUs[retry_index_++];
}

void Station::derive_step() {
    if (!derive_.step(crypto::kPbkdf2SliceIterations)) {
        return;
    }
    derive_.finish(psk_);
    has_psk_ = true;
    save_pending_ = true;
    enter_searching(0, true);
}

void Station::track_radio(RadioState state) {
    if (state > RadioState::Failed) {
        state = RadioState::Failed;
    }
    const bool was_ready = radio_state_ == RadioState::Ready;
    const bool ready = state == RadioState::Ready;
    if (was_ready && !ready) {
        // The card can no longer send, so the network is left without a word.
        const bool held = joined();
        leave_network(0);
        scanning_ = false;
        if (held) {
            enter_searching(0, true);
        }
    }
    radio_state_ = state;
    if (!was_ready && ready) {
        if (radio_.refresh != nullptr) {
            radio_.refresh(radio_.ctx, radio_);
        }
        scanning_ = false;
        retry_index_ = 0;
        if (phase_ == Phase::Searching) {
            enter_searching(0, true);
        }
    }
}

void Station::poll() {
    if (!attached_) {
        return;
    }
    now_us_ = clock();
    track_radio(radio_.service(radio_.ctx));
    if (phase_ == Phase::Deriving) {
        derive_step();
    }
    if (radio_state_ != RadioState::Ready) {
        return;
    }
    receive_frames();
    if (disabled_) {
        return;
    }
    age_table();
    if (scanning_ && !radio_.busy(radio_.ctx)) {
        finish_scan();
    }

    switch (phase_) {
    case Phase::Searching:
        search();
        break;
    case Phase::Joining:
        join_step();
        break;
    case Phase::Handshaking:
        handshake_step();
        break;
    case Phase::Connected:
        connected_step();
        break;
    case Phase::WrongPassword:
        // Anyone can send the disconnect that looks like a refused password,
        // so one more try is made now and then.
        if (now_us_ >= password_retry_us_) {
            bad_handshakes_ = kWrongPasswordHandshakes - 1;
            enter_searching(0, true);
            break;
        }
        [[fallthrough]];
    case Phase::Idle:
    case Phase::Deriving:
        if (scan_requested_ && !scanning_) {
            start_scan(false);
        }
        break;
    }
}

void Station::receive_frames() {
    for (u32 i = 0; i < kRadioFramesPerPoll; ++i) {
        RxInfo info{};
        const u32 bytes = radio_.receive(radio_.ctx, air_, sizeof air_, info);
        if (bytes == 0) {
            break;
        }
        if (bytes > sizeof air_) {
            ++rx_rejected_;
            continue;
        }
        stir(air_, bytes, info.signal_dbm);
        if (!disabled_) {
            handle_frame(bytes, info);
        }
    }
}

void Station::stir(const u8* frame, u32 bytes, i8 signal_dbm) {
    // The kernel's generator takes the frame's time, credited nothing: the
    // sender chooses it.
    u64 value = static_cast<u64>(bytes) << 48 ^ static_cast<u64>(static_cast<u8>(signal_dbm)) << 40;
    for (u32 i = 0; i < 8 && i < bytes; ++i) {
        value ^= static_cast<u64>(frame[i]) << (8 * i);
    }
    random::add_event(random::Source::Network, value);
}

void Station::handle_frame(u32 bytes, const RxInfo& info) {
    // header_length is 0 for anything shorter than its header.
    if (header_length(air_, bytes) == 0) {
        ++rx_rejected_;
        return;
    }
    const u32 type = (static_cast<u32>(air_[0]) >> 2) & 0x03;
    if (type == kFrameTypeManagement) {
        handle_management(bytes, info);
    } else if (type == kFrameTypeData) {
        handle_data(bytes);
    }
}

void Station::handle_management(u32 bytes, const RxInfo& info) {
    const u8 fc0 = air_[0];
    const u8* const a1 = air_ + kA1Offset;
    const u8* const a2 = air_ + kA2Offset;
    const u8* const a3 = air_ + kA3Offset;
    const bool from_target = joined() && same_bytes(a2, target_.bss.bssid, kMacBytes) &&
                             same_bytes(a3, target_.bss.bssid, kMacBytes);

    if (fc0 == kFcBeacon || fc0 == kFcProbeResponse) {
        if (!same_bytes(a2, a3, kMacBytes)) {
            return;
        }
        Bss bss;
        if (!parse_bss(air_, bytes, info.channel, info.signal_dbm, now_us_, bss)) {
            return;
        }
        update_table(bss, fc0 == kFcProbeResponse);
        if (from_target) {
            last_ap_frame_us_ = now_us_;
            probe_pending_ = false;
            target_.bss.signal_dbm = bss.signal_dbm;
        }
        return;
    }

    if (!from_target) {
        return;
    }
    const bool leaving = fc0 == kFcDeauth || fc0 == kFcDisassoc;
    if (!same_bytes(a1, radio_.mac, kMacBytes) && !(leaving && is_group(a1))) {
        return;
    }
    last_ap_frame_us_ = now_us_;
    probe_pending_ = false;
    switch (fc0) {
    case kFcAuth:
        handle_auth_reply(bytes);
        break;
    case kFcAssocResponse:
    case kFcReassocResponse:
        handle_assoc_reply(bytes);
        break;
    case kFcDeauth:
    case kFcDisassoc:
        handle_deauth(bytes);
        break;
    default:
        break;
    }
}

void Station::handle_data(u32 bytes) {
    if (phase_ != Phase::Handshaking && phase_ != Phase::Connected) {
        return;
    }
    if ((air_[1] & kDsBits) != kFromDs) {
        return;
    }
    const u8* const a1 = air_ + kA1Offset;
    const u8* const a2 = air_ + kA2Offset;
    const u8* const a3 = air_ + kA3Offset;
    if (!same_bytes(a2, target_.bss.bssid, kMacBytes)) {
        ++rx_rejected_;
        return;
    }
    const bool group = is_group(a1);
    if (!group && !same_bytes(a1, radio_.mac, kMacBytes)) {
        return;
    }
    if (group && same_bytes(a3, radio_.mac, kMacBytes)) {
        return;   // our own frame, sent back to everyone
    }
    last_ap_frame_us_ = now_us_;
    probe_pending_ = false;
    if ((air_[0] & kNoDataSubtype) != 0) {
        return;
    }
    // A fragment is only part of a frame and none are put together here, so
    // one is never taken for a whole frame.
    if ((air_[1] & kMoreFragments) != 0 || (air_[kSequenceOffset] & kFragmentMask) != 0) {
        ++rx_rejected_;
        return;
    }

    const u32 header = header_length(air_, bytes);
    u32 length = bytes;
    const bool protected_frame = (air_[1] & kProtected) != 0;
    const bool wpa2 = wanted_security_ == Security::Wpa2Psk;
    if (protected_frame) {
        if (!wpa2) {
            ++rx_rejected_;
            return;
        }
        CcmpKey& key = group ? group_ : pairwise_;
        if (ccmp_decrypt(key, air_, header, bytes, length) != CcmpResult::Ok) {
            ++rx_rejected_;
            return;
        }
    }

    const u32 eth_bytes = to_ethernet(air_, header, length, eth_, sizeof eth_);
    if (eth_bytes < kEthernetHeaderBytes) {
        return;
    }
    const u16 ethertype = read_be16(eth_ + 12);
    if (ethertype == kEtherTypeEapol) {
        // Key messages carry their own MIC, so they count in the clear as
        // well; only those sent to this station are taken.
        if (!group) {
            handle_eapol(eth_ + kEthernetHeaderBytes, eth_bytes - kEthernetHeaderBytes);
        }
        return;
    }
    if (wpa2 && !protected_frame) {
        ++rx_rejected_;
        return;
    }
    if (!port_open()) {
        return;
    }
    queue_rx(eth_, eth_bytes);
}

void Station::handle_eapol(const u8* eapol, u32 bytes) {
    if (wanted_security_ != Security::Wpa2Psk) {
        return;
    }
    const bool had_keys = supplicant_.keys_in_place();
    const bool install = bytes >= kEapolKeyInfoOffset + 2 &&
                         (read_be16(eapol + kEapolKeyInfoOffset) & kKeyInfoInstall) != 0;
    u32 reply_bytes = 0;
    const Supplicant::Result result =
        supplicant_.receive(eapol, bytes, reply_, sizeof reply_, reply_bytes);
    if (result == Supplicant::Result::Failed) {
        const EapolFailure failure = supplicant_.failure();
        if (failure == EapolFailure::MicMismatch) {
            mic_failed_ = true;
        } else if (failure == EapolFailure::RsnMismatch && phase_ == Phase::Handshaking) {
            // The third message passed its MIC but names other ciphers than
            // the beacon did: someone tampered with the beacon.
            log(Line().text("wifi: handshake failed: rsn mismatch").finish());
            leave_network(kReasonHandshakeTimeout);
            enter_searching(kRejoinUs, false);
        }
        return;
    }
    if (result != Supplicant::Result::Reply) {
        return;
    }
    if (install) {
        m3_seen_ = true;
    }
    // The reply leaves before a new pairwise key is put in, so it goes out
    // under the key the access point expects.
    send_eapol(reply_, reply_bytes);

    u8 key[16];
    if (supplicant_.take_pairwise(key)) {
        ccmp_install(pairwise_, key, 0, 0);
    }
    u8 key_id = 0;
    u64 rsc = 0;
    if (supplicant_.take_group(key, key_id, rsc)) {
        ccmp_install(group_, key, key_id, rsc);
        if (had_keys) {
            log(Line().text("wifi: group key updated").finish());
        }
    }
    crypto::secure_zero(key, sizeof key);

    if (phase_ == Phase::Handshaking && supplicant_.keys_in_place()) {
        phase_ = Phase::Connected;
        bad_handshakes_ = 0;
        retry_index_ = 0;
        not_found_logged_ = false;
        unsupported_logged_ = false;
        last_ap_frame_us_ = now_us_;
        log(Line().text("wifi: keys in place").finish());
    }
}

void Station::handle_auth_reply(u32 bytes) {
    if (phase_ != Phase::Joining || join_step_ != JoinStep::Auth) {
        return;
    }
    AuthReply reply{};
    if (!parse_auth(air_, bytes, reply) || reply.algorithm != kAuthAlgorithmOpen ||
        reply.sequence != kAuthSequenceReply) {
        return;
    }
    if (reply.status != kAuthStatusSuccess) {
        log(Line().text("wifi: authentication refused, status ").dec(reply.status).finish());
        fail_join(false);
        return;
    }
    join_step_ = JoinStep::Assoc;
    tries_ = 0;
    send_assoc();
}

void Station::handle_assoc_reply(u32 bytes) {
    if (phase_ != Phase::Joining || join_step_ != JoinStep::Assoc) {
        return;
    }
    AssocReply reply{};
    if (!parse_assoc_response(air_, bytes, reply)) {
        return;
    }
    if (reply.status != 0) {
        log(Line().text("wifi: association refused, status ").dec(reply.status).finish());
        fail_join(false);
        return;
    }
    if (reply.aid == 0 || reply.aid > kMaxAid) {
        return;
    }
    associated(reply.aid);
}

void Station::handle_deauth(u32 bytes) {
    u16 reason = 0;
    if (!parse_reason(air_, bytes, reason)) {
        return;
    }
    if (phase_ == Phase::Joining && join_step_ != JoinStep::Assoc &&
        join_step_ != JoinStep::Auth) {
        return;
    }
    log(Line().text("wifi: disconnected by the access point, reason ").dec(reason).finish());
    const bool was_connected = phase_ == Phase::Connected;
    const bool before_m3 = phase_ == Phase::Handshaking && !m3_seen_;
    const bool counts = before_m3 && supplicant_.sent_m2();
    // Another access point of the network may take the password.
    const bool other = before_m3 && avoid_target();
    leave_network(0);
    if (counts && !other && count_failed_handshake()) {
        return;
    }
    // A link that worked is looked for again at once; an access point that
    // sends the station away before that is asked less and less often.
    enter_searching(was_connected || counts ? kRejoinUs : backoff_us(), false);
}

void Station::update_table(const Bss& bss, bool probe_response) {
    if (is_group(bss.bssid) || find_channel(bss.channel) == nullptr) {
        return;
    }
    Entry* slot = nullptr;
    for (Entry& entry : table_) {
        if (entry.used && same_bytes(entry.bss.bssid, bss.bssid, kMacBytes)) {
            slot = &entry;
            break;
        }
    }
    const bool known = slot != nullptr;
    if (!known) {
        for (Entry& entry : table_) {
            if (!entry.used) {
                slot = &entry;
                break;
            }
        }
    }
    if (slot == nullptr) {
        slot = &table_[0];
        for (Entry& entry : table_) {
            if (entry.bss.seen_us < slot->bss.seen_us) {
                slot = &entry;
            }
        }
    }
    if (!known) {
        *slot = Entry{};
    }

    const Ssid name = slot->bss.ssid;
    u8 beacon_rsn[kMaxRsnBytes];
    const u8 beacon_rsn_bytes = slot->bss.rsn_bytes;
    copy_bytes(beacon_rsn, slot->bss.rsn, sizeof beacon_rsn);

    slot->bss = bss;
    slot->used = true;
    // A hidden network beacons without its name; a probe answer gave it.
    if (bss.ssid.length == 0) {
        slot->bss.ssid = name;
    }
    if (probe_response) {
        const u32 rsn_bytes = bss.rsn_bytes <= kMaxRsnBytes ? bss.rsn_bytes : 0;
        copy_bytes(slot->probe_rsn, bss.rsn, rsn_bytes);
        slot->probe_rsn_bytes = static_cast<u8>(rsn_bytes);
        if (known) {
            copy_bytes(slot->bss.rsn, beacon_rsn, sizeof beacon_rsn);
            slot->bss.rsn_bytes = beacon_rsn_bytes;
        }
    }
}

void Station::age_table() {
    for (Entry& entry : table_) {
        if (entry.used && now_us_ - entry.bss.seen_us > kBssMaxAgeUs) {
            entry.used = false;
        }
    }
}

void Station::forget_bss(const u8 (&bssid)[kMacBytes]) {
    for (Entry& entry : table_) {
        if (entry.used && same_bytes(entry.bss.bssid, bssid, kMacBytes)) {
            entry.used = false;
        }
    }
}

// The strongest access point of the network wanted, one whose handshake
// failed lately only when no other is left.
const Station::Entry* Station::best_match(bool& unsupported) const {
    unsupported = false;
    const Entry* best = nullptr;
    const Entry* best_avoided = nullptr;
    if (wanted_.length == 0) {
        return nullptr;
    }
    for (const Entry& entry : table_) {
        if (!entry.used || !ssid_equal(entry.bss.ssid, wanted_)) {
            continue;
        }
        if (entry.bss.security == wanted_security_) {
            const Entry*& pick = avoided(entry) ? best_avoided : best;
            if (pick == nullptr || entry.bss.signal_dbm > pick->bss.signal_dbm) {
                pick = &entry;
            }
        } else if (entry.bss.security == Security::Unsupported) {
            unsupported = true;
        }
    }
    return best != nullptr ? best : best_avoided;
}

bool Station::avoided(const Entry& entry) const {
    return entry.avoid_until_us > now_us_;
}

// Puts the access point whose handshake just failed behind the others for a
// while, and tells whether another one is left to try.
bool Station::avoid_target() {
    for (Entry& entry : table_) {
        if (entry.used && same_bytes(entry.bss.bssid, target_.bss.bssid, kMacBytes)) {
            entry.avoid_until_us = now_us_ + kAvoidUs;
        }
    }
    bool unsupported = false;
    const Entry* const next = best_match(unsupported);
    return next != nullptr && !avoided(*next);
}

const RadioChannel* Station::find_channel(u8 number) const {
    const u32 count = radio_.channel_count < kMaxChannels ? radio_.channel_count : kMaxChannels;
    for (u32 i = 0; i < count; ++i) {
        if (radio_.channels[i].number == number && number != 0) {
            return &radio_.channels[i];
        }
    }
    return nullptr;
}

bool Station::start_scan(bool directed) {
    if (radio_.busy(radio_.ctx)) {
        return false;
    }
    const Ssid* const ssid = directed && wanted_.length != 0 ? &wanted_ : nullptr;
    if (!radio_.scan(radio_.ctx, ssid)) {
        return false;
    }
    scanning_ = true;
    scan_directed_ = ssid != nullptr;
    if (!scan_directed_) {
        scan_requested_ = false;
    }
    return true;
}

void Station::finish_scan() {
    scanning_ = false;
    ++scan_generation_;
    ScanEntry entries[kMaxScanEntries];
    const u32 found = scan_results(entries, kMaxScanEntries);
    // The scans of a search repeat themselves; one asked for is always told.
    if (!scan_directed_ || !scan_found_logged_ || found != scan_found_) {
        log(Line().text("wifi: scan found ").dec(found).text(" networks").finish());
    }
    scan_found_logged_ = true;
    scan_found_ = found;

    if (phase_ != Phase::Searching) {
        return;
    }
    bool unsupported = false;
    if (best_match(unsupported) != nullptr) {
        return;
    }
    if (!unsupported && !not_found_logged_) {
        not_found_logged_ = true;
        log(Line().text("wifi: ").ssid(wanted_).text(" not found").finish());
    }
    next_scan_us_ = now_us_ + backoff_us();
}

void Station::search() {
    if (scanning_) {
        return;
    }
    if (scan_requested_) {
        start_scan(false);
        return;
    }
    if (now_us_ < search_after_us_) {
        return;
    }
    if (force_scan_) {
        if (start_scan(true)) {
            force_scan_ = false;
        }
        return;
    }
    bool unsupported = false;
    const Entry* const match = best_match(unsupported);
    if (match != nullptr) {
        start_join(*match);
        return;
    }
    // A forged beacon, or a neighbour of the same name while the network
    // wanted is away for a moment, says no more than that: the search goes on
    // with fewer scans.
    unsupported_ = unsupported;
    if (unsupported && !unsupported_logged_) {
        unsupported_logged_ = true;
        log(Line().text("wifi: ").ssid(wanted_).text(" uses security Hombre lacks").finish());
    }
    if (now_us_ >= next_scan_us_) {
        start_scan(true);
    }
}

void Station::start_join(const Entry& entry) {
    target_ = entry;
    unsupported_ = false;
    phase_ = Phase::Joining;
    join_step_ = JoinStep::Tune;
    tries_ = 0;
    aid_ = 0;
    probe_pending_ = false;
    log(Line()
            .text("wifi: joining ")
            .ssid(wanted_)
            .text(" ")
            .mac(target_.bss.bssid)
            .text(" channel ")
            .dec(target_.bss.channel)
            .text(" signal ")
            .signed_dec(target_.bss.signal_dbm)
            .text(" dBm")
            .finish());
}

void Station::join_step() {
    switch (join_step_) {
    case JoinStep::Tune: {
        if (radio_.busy(radio_.ctx)) {
            return;
        }
        JoinParams params;
        make_join_params(params);
        if (!radio_.join(radio_.ctx, params)) {
            fail_join(false);
            return;
        }
        join_step_ = JoinStep::Tuning;
        deadline_us_ = now_us_ + kTuneTimeoutUs;
        return;
    }
    case JoinStep::Tuning:
        if (radio_.busy(radio_.ctx)) {
            if (now_us_ >= deadline_us_) {
                fail_join(false);
            }
            return;
        }
        join_step_ = JoinStep::Auth;
        tries_ = 0;
        send_auth();
        return;
    case JoinStep::Auth:
        if (now_us_ < deadline_us_) {
            return;
        }
        if (tries_ < kReplyTries) {
            send_auth();
            return;
        }
        log(Line().text("wifi: no answer to authentication").finish());
        fail_join(true);
        return;
    case JoinStep::Assoc:
        if (now_us_ < deadline_us_) {
            return;
        }
        if (tries_ < kReplyTries) {
            send_assoc();
            return;
        }
        log(Line().text("wifi: no answer to association").finish());
        fail_join(true);
        return;
    }
}

void Station::fail_join(bool forget_entry) {
    u8 bssid[kMacBytes];
    copy_bytes(bssid, target_.bss.bssid, kMacBytes);
    leave_network(0);
    if (forget_entry) {
        forget_bss(bssid);
    }
    enter_searching(backoff_us(), false);
}

void Station::send_auth() {
    ++tries_;
    deadline_us_ = now_us_ + kReplyTimeoutUs;
    send_frame(build_auth(radio_.mac, target_.bss.bssid, next_sequence(), tx_, sizeof tx_));
}

void Station::send_assoc() {
    ++tries_;
    deadline_us_ = now_us_ + kReplyTimeoutUs;
    send_frame(build_assoc_request(radio_.mac, target_.bss,
                                   wanted_security_ == Security::Wpa2Psk, next_sequence(), tx_,
                                   sizeof tx_));
}

void Station::associated(u16 aid) {
    aid_ = aid;
    JoinParams params;
    make_join_params(params);
    if (!radio_.associate(radio_.ctx, params)) {
        fail_join(false);
        return;
    }
    log(Line().text("wifi: associated, id ").dec(aid).finish());
    last_ap_frame_us_ = now_us_;
    probe_pending_ = false;
    if (wanted_security_ == Security::Open) {
        phase_ = Phase::Connected;
        retry_index_ = 0;
        not_found_logged_ = false;
        unsupported_logged_ = false;
        return;
    }

    phase_ = Phase::Handshaking;
    deadline_us_ = now_us_ + kHandshakeUs;
    m3_seen_ = false;
    mic_failed_ = false;
    ccmp_wipe(pairwise_);
    ccmp_wipe(group_);
    u8 snonce[32];
    make_snonce(snonce);
    supplicant_.begin(psk_, radio_.mac, target_.bss.bssid, target_.bss.rsn,
                      target_.bss.rsn_bytes, target_.probe_rsn, target_.probe_rsn_bytes, snonce);
    crypto::secure_zero(snonce, sizeof snonce);
}

void Station::handshake_step() {
    if (now_us_ < deadline_us_) {
        return;
    }
    const bool counts = supplicant_.sent_m2() && !m3_seen_;
    log(Line()
            .text("wifi: handshake failed: ")
            .text(mic_failed_ ? "mic" : "timeout")
            .finish());
    // The password is counted wrong only when no other access point of the
    // network is left to try it on.
    const bool other = avoid_target();
    leave_network(kReasonHandshakeTimeout);
    if (counts && !other && count_failed_handshake()) {
        return;
    }
    enter_searching(kRejoinUs, false);
}

bool Station::count_failed_handshake() {
    ++bad_handshakes_;
    if (bad_handshakes_ < kWrongPasswordHandshakes) {
        return false;
    }
    phase_ = Phase::WrongPassword;
    password_retry_us_ = now_us_ + kWrongPasswordRetryUs;
    log(Line().text("wifi: wrong password for ").ssid(wanted_).text("?").finish());
    return true;
}

void Station::connected_step() {
    if (scan_requested_) {
        // A scan needs the radio on every channel, so the network is left
        // and joined again afterwards.
        leave_network(kReasonLeaving);
        enter_searching(0, false);
        return;
    }
    if (now_us_ - last_ap_frame_us_ >= kSilenceUs) {
        lose_network();
        return;
    }
    if (probe_pending_) {
        if (now_us_ - probe_sent_us_ >= kProbeAnswerUs) {
            lose_network();
        }
        return;
    }
    if (radio_.missed_beacons(radio_.ctx) > kMissedBeaconLimit &&
        now_us_ - probe_sent_us_ >= kProbeAnswerUs) {
        const u32 bytes = build_probe_request(radio_.mac, &wanted_, next_sequence(), tx_,
                                              sizeof tx_);
        if (bytes != 0) {
            // Addressed to the access point alone.
            copy_bytes(tx_ + kA1Offset, target_.bss.bssid, kMacBytes);
            copy_bytes(tx_ + kA3Offset, target_.bss.bssid, kMacBytes);
            send_frame(bytes);
            probe_pending_ = true;
            probe_sent_us_ = now_us_;
        }
    }
}

void Station::lose_network() {
    log(Line().text("wifi: lost ").ssid(wanted_).finish());
    u8 bssid[kMacBytes];
    copy_bytes(bssid, target_.bss.bssid, kMacBytes);
    leave_network(kReasonLeaving);
    forget_bss(bssid);
    enter_searching(kRejoinUs, false);
}

bool Station::joined() const {
    return (phase_ == Phase::Joining && join_step_ != JoinStep::Tune) ||
           phase_ == Phase::Handshaking || phase_ == Phase::Connected;
}

bool Station::port_open() const {
    return phase_ == Phase::Connected && !disabled_ && radio_state_ == RadioState::Ready;
}

void Station::leave_network(u16 reason) {
    if (joined()) {
        const bool talking = phase_ == Phase::Handshaking || phase_ == Phase::Connected ||
                             (phase_ == Phase::Joining && join_step_ == JoinStep::Assoc);
        if (reason != 0 && talking && radio_state_ == RadioState::Ready) {
            send_frame(build_deauth(radio_.mac, target_.bss.bssid, reason, next_sequence(), tx_,
                                    sizeof tx_));
        }
        radio_.leave(radio_.ctx);
    }
    drop_keys();
    probe_pending_ = false;
    aid_ = 0;
    rx_count_ = 0;
    rx_head_ = 0;
    if (phase_ == Phase::Joining || phase_ == Phase::Handshaking ||
        phase_ == Phase::Connected) {
        phase_ = wanted_.length != 0 ? Phase::Searching : Phase::Idle;
    }
}

void Station::drop_keys() {
    supplicant_.wipe();
    ccmp_wipe(pairwise_);
    ccmp_wipe(group_);
    m3_seen_ = false;
    mic_failed_ = false;
}

void Station::make_join_params(JoinParams& out) const {
    out = JoinParams{};
    copy_bytes(out.bssid, target_.bss.bssid, kMacBytes);
    out.channel = target_.bss.channel;
    const RadioChannel* const channel = find_channel(target_.bss.channel);
    out.five_ghz = channel != nullptr && channel->five_ghz;
    const u32 rates = target_.bss.rate_count < sizeof out.rates ? target_.bss.rate_count
                                                                 : sizeof out.rates;
    copy_bytes(out.rates, target_.bss.rates, rates);
    out.rate_count = static_cast<u8>(rates);
    out.short_preamble = (target_.bss.capability & kCapabilityShortPreamble) != 0;
    out.short_slot = (target_.bss.capability & kCapabilityShortSlot) != 0;
    out.protection = target_.bss.erp_protection;
    out.beacon_interval = target_.bss.beacon_interval != 0 ? target_.bss.beacon_interval : 100;
    out.aid = aid_;
}

void Station::make_snonce(u8 (&snonce)[32]) {
    // IEEE 802.11 asks for a nonce no one can foresee: 32 bytes of the
    // kernel's generator, or of the hook that stands in for it.
    if (hooks_.random != nullptr) {
        hooks_.random(snonce, sizeof snonce);
        return;
    }
    random::fill(snonce, sizeof snonce);
    if (!random::seeded() && !warned_unseeded_) {
        warned_unseeded_ = true;
        log("wifi: random generator not seeded, nonce weak");
    }
}

bool Station::send_frame(u32 bytes) {
    if (bytes == 0 || bytes > sizeof tx_) {
        return false;
    }
    return radio_.send(radio_.ctx, tx_, bytes);
}

bool Station::send_eapol(const u8* eapol, u32 bytes) {
    if (bytes > kMaxFrameBytes - kEthernetHeaderBytes) {
        return false;
    }
    // eth_ held the received key message, which the supplicant is done with.
    copy_bytes(eth_, target_.bss.bssid, kMacBytes);
    copy_bytes(eth_ + 6, radio_.mac, kMacBytes);
    eth_[12] = static_cast<u8>(kEtherTypeEapol >> 8);
    eth_[13] = static_cast<u8>(kEtherTypeEapol);
    copy_bytes(eth_ + kEthernetHeaderBytes, eapol, bytes);
    u32 length = from_ethernet(eth_, kEthernetHeaderBytes + bytes, target_.bss.bssid,
                               next_sequence(), tx_, sizeof tx_);
    if (length != 0 && pairwise_.installed) {
        length = ccmp_encrypt(pairwise_, tx_, header_length(tx_, length), length, sizeof tx_);
    }
    return send_frame(length);
}

bool Station::send_ethernet(const u8* frame, u32 bytes) {
    if (frame == nullptr || bytes < kEthernetHeaderBytes || bytes > kMaxFrameBytes ||
        !link().up) {
        return false;
    }
    // A2 is the station's own address, so only its own frames can go.
    if (!same_bytes(frame + 6, radio_.mac, kMacBytes)) {
        return false;
    }
    u32 length = from_ethernet(frame, bytes, target_.bss.bssid, next_sequence(), tx_,
                               sizeof tx_);
    if (length == 0) {
        return false;
    }
    if (wanted_security_ == Security::Wpa2Psk) {
        length = ccmp_encrypt(pairwise_, tx_, header_length(tx_, length), length, sizeof tx_);
    }
    return send_frame(length);
}

void Station::queue_rx(const u8* eth, u32 bytes) {
    if (bytes > kMaxFrameBytes) {
        ++rx_dropped_;
        return;
    }
    if (rx_count_ == kStationRxFrames) {
        ++rx_dropped_;
        return;
    }
    RxSlot& slot = rx_[(rx_head_ + rx_count_) % kStationRxFrames];
    slot.bytes = bytes;
    copy_bytes(slot.data, eth, bytes);
    ++rx_count_;
}

u32 Station::receive_ethernet(u8* out, u32 capacity) {
    if (rx_count_ == 0) {
        return 0;
    }
    const RxSlot& slot = rx_[rx_head_];
    rx_head_ = (rx_head_ + 1) % kStationRxFrames;
    --rx_count_;
    if (out == nullptr || capacity < slot.bytes) {
        ++rx_dropped_;
        return 0;
    }
    copy_bytes(out, slot.data, slot.bytes);
    return slot.bytes;
}

u16 Station::next_sequence() {
    const u16 value = sequence_;
    sequence_ = static_cast<u16>((sequence_ + 1) & 0x0FFF);
    return value;
}

LinkStatus Station::link() const {
    LinkStatus out;
    out.up = attached_ && port_open();
    out.mbps = out.up ? kLinkMbps : 0;
    out.full_duplex = false;
    return out;
}

void Station::status(WifiStatus& out) const {
    out = WifiStatus{};
    if (!attached_) {
        out.state = WifiState::NoCard;
    } else if (radio_state_ == RadioState::NoCard) {
        out.state = WifiState::NoCard;
    } else if (radio_state_ == RadioState::NoFirmware) {
        out.state = WifiState::NoFirmware;
    } else if (radio_state_ == RadioState::SwitchedOff) {
        out.state = WifiState::SwitchedOff;
    } else if (disabled_) {
        out.state = WifiState::Off;
    } else if (radio_state_ == RadioState::Starting) {
        out.state = WifiState::Starting;
    } else if (radio_state_ == RadioState::Failed) {
        out.state = WifiState::CardFailed;
    } else {
        switch (phase_) {
        case Phase::Idle: out.state = WifiState::NoNetwork; break;
        case Phase::Deriving: out.state = WifiState::Deriving; break;
        case Phase::Searching:
            out.state = unsupported_ ? WifiState::Unsupported : WifiState::Searching;
            break;
        case Phase::Joining: out.state = WifiState::Joining; break;
        case Phase::Handshaking: out.state = WifiState::Handshaking; break;
        case Phase::Connected: out.state = WifiState::Connected; break;
        case Phase::WrongPassword: out.state = WifiState::WrongPassword; break;
        }
    }

    const char* const name = radio_.name != nullptr ? radio_.name : "";
    for (u32 i = 0; i + 1 < sizeof out.card && name[i] != '\0'; ++i) {
        out.card[i] = name[i];
    }
    copy_bytes(out.mac, radio_.mac, kMacBytes);
    out.network = wanted_;
    out.security = wanted_security_;
    out.has_key = has_psk_;
    if (phase_ == Phase::Joining || phase_ == Phase::Handshaking ||
        phase_ == Phase::Connected) {
        copy_bytes(out.bssid, target_.bss.bssid, kMacBytes);
        out.channel = target_.bss.channel;
        out.signal_dbm = target_.bss.signal_dbm;
    }
    out.scanning = scanning_;
    out.scan_generation = scan_generation_;
}

u32 Station::scan_results(ScanEntry* out, u32 capacity) const {
    if (out == nullptr || capacity == 0) {
        return 0;
    }
    ScanEntry merged[kBssTableEntries];
    u32 count = 0;
    for (const Entry& entry : table_) {
        if (!entry.used || entry.bss.ssid.length == 0 ||
            now_us_ - entry.bss.seen_us > kBssMaxAgeUs) {
            continue;
        }
        u32 at = 0;
        while (at < count && !ssid_equal(merged[at].ssid, entry.bss.ssid)) {
            ++at;
        }
        if (at == count) {
            ++count;
        } else if (merged[at].signal_dbm >= entry.bss.signal_dbm) {
            continue;
        }
        merged[at].ssid = entry.bss.ssid;
        merged[at].signal_dbm = entry.bss.signal_dbm;
        merged[at].channel = entry.bss.channel;
        merged[at].security = entry.bss.security;
    }
    // Strongest first.
    for (u32 i = 1; i < count; ++i) {
        const ScanEntry moving = merged[i];
        u32 at = i;
        while (at > 0 && merged[at - 1].signal_dbm < moving.signal_dbm) {
            merged[at] = merged[at - 1];
            --at;
        }
        merged[at] = moving;
    }
    u32 limit = capacity < kMaxScanEntries ? capacity : kMaxScanEntries;
    if (limit > count) {
        limit = count;
    }
    for (u32 i = 0; i < limit; ++i) {
        out[i] = merged[i];
    }
    return limit;
}

bool Station::take_saved_network(SavedNetwork& out) {
    if (!save_pending_ || phase_ == Phase::Deriving) {
        return false;
    }
    save_pending_ = false;
    out = SavedNetwork{};
    if (wanted_.length == 0) {
        return true;
    }
    out.ssid = wanted_;
    out.security = wanted_security_;
    if (has_psk_) {
        out.has_psk = true;
        copy_bytes(out.psk, psk_, sizeof out.psk);
    }
    return true;
}

}
