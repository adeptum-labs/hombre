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

#include "wifi_frames.hpp"

namespace {

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::wifi;

constexpr u32 kHeaderBytes = 24;
constexpr u32 kBeaconBodyBytes = kHeaderBytes + 12;
constexpr u32 kEthernetHeaderBytes = 14;
constexpr u32 kSnapBytes = 8;

constexpr u8 kFcAssocRequest = 0x00;
constexpr u8 kFcAssocResponse = 0x10;
constexpr u8 kFcReassocResponse = 0x30;
constexpr u8 kFcProbeRequest = 0x40;
constexpr u8 kFcProbeResponse = 0x50;
constexpr u8 kFcBeacon = 0x80;
constexpr u8 kFcDisassoc = 0xA0;
constexpr u8 kFcAuth = 0xB0;
constexpr u8 kFcDeauth = 0xC0;
constexpr u8 kFcData = 0x08;
constexpr u8 kFcNullData = 0x48;
constexpr u8 kFcQosNull = 0xC8;

constexpr u32 kFrameTypeManagement = 0;
constexpr u32 kFrameTypeData = 2;
constexpr u8 kToDs = 0x01;

constexpr u16 kCapabilityEss = 0x0001;
constexpr u16 kCapabilityPrivacy = 0x0010;
constexpr u16 kCapabilityShortPreamble = 0x0020;
constexpr u16 kCapabilityShortSlot = 0x0400;

constexpr u16 kAuthAlgorithmOpen = 0;
constexpr u16 kAuthSequenceRequest = 1;
constexpr u16 kAuthStatusSuccess = 0;
constexpr u16 kListenInterval = 10;

constexpr u8 kElementSsid = 0;
constexpr u8 kElementSupportedRates = 1;
constexpr u8 kElementDs = 3;
constexpr u8 kElementErp = 42;
constexpr u8 kElementRsn = 48;
constexpr u8 kElementExtendedRates = 50;
constexpr u8 kElementVendor = 221;

constexpr u8 kWpa1Oui[] = {0x00, 0x50, 0xF2, 0x01};
constexpr u32 kWpa1OuiBytes = sizeof(kWpa1Oui);

constexpr u16 kRsnVersion = 1;
constexpr u8 kSuiteCcmp = 4;
constexpr u8 kSuitePsk = 2;
constexpr u8 kSuiteOtherOui = 0xFF;
constexpr u16 kRsnMfpr = 0x0040;
constexpr u16 kRsnMfpc = 0x0080;

constexpr u8 kSupportedRates[] = {0x02, 0x04, 0x0B, 0x16, 0x0C, 0x12, 0x18, 0x24};
constexpr u8 kExtendedRates[] = {0x30, 0x48, 0x60, 0x6C};
constexpr u32 kSupportedRateBytes = sizeof(kSupportedRates);
constexpr u32 kExtendedRateBytes = sizeof(kExtendedRates);
constexpr u8 kBroadcast[kMacBytes] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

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

u16 read_le16(const u8* at) {
    return static_cast<u16>(at[0] | (at[1] << 8));
}

void write_le16(u8* at, u16 value) {
    at[0] = static_cast<u8>(value);
    at[1] = static_cast<u8>(value >> 8);
}

void write_header(u8* out, u8 fc0, u8 fc1, const u8* a1, const u8* a2, const u8* a3, u16 seq) {
    out[0] = fc0;
    out[1] = fc1;
    out[2] = 0;
    out[3] = 0;
    copy_bytes(out + 4, a1, kMacBytes);
    copy_bytes(out + 10, a2, kMacBytes);
    copy_bytes(out + 16, a3, kMacBytes);
    write_le16(out + 22, static_cast<u16>((seq & 0x0FFF) << 4));
}

bool readable(u32 at, u32 count, u32 end) {
    return at <= end && count <= end - at;
}

bool suite_has_oui(const u8* suite) {
    return suite[0] == 0x00 && suite[1] == 0x0F && suite[2] == 0xAC;
}

u8 suite_type(const u8* suite) {
    return suite_has_oui(suite) ? suite[3] : kSuiteOtherOui;
}

bool suite_is(const u8* suite, u8 type) {
    return suite_has_oui(suite) && suite[3] == type;
}

}

namespace hombre::net::wifi {

u32 header_length(const u8* frame, u32 bytes) {
    if (frame == nullptr || bytes < 2) {
        return 0;
    }
    const u32 type = (static_cast<u32>(frame[0]) >> 2) & 0x03;
    u32 length;
    if (type == kFrameTypeManagement) {
        length = kHeaderBytes;
    } else if (type == kFrameTypeData) {
        length = kHeaderBytes;
        if ((frame[1] & 0x03) == 0x03) {
            length += 6;
        }
        if ((frame[0] & 0x80) != 0) {
            length += 2;
            if ((frame[1] & 0x80) != 0) {
                length += 4;
            }
        }
    } else {
        return 0;   // control and extension frames carry nothing this stack reads
    }
    return length <= bytes ? length : 0;
}

RsnInfo parse_rsn(const u8* element, u32 bytes) {
    RsnInfo info{};
    if (element == nullptr || bytes < 2 || element[0] != kElementRsn) {
        return info;
    }
    info.present = true;

    const u32 declared = 2 + static_cast<u32>(element[1]);
    const u32 end = declared < bytes ? declared : bytes;
    u32 at = 2;

    if (!readable(at, 2, end) || read_le16(element + at) != kRsnVersion) {
        return info;
    }
    at += 2;
    if (!readable(at, 4, end)) {
        return info;
    }
    info.group = suite_type(element + at);
    at += 4;

    if (!readable(at, 2, end)) {
        return info;
    }
    const u32 pairwise = read_le16(element + at);
    at += 2;
    if (!readable(at, pairwise * 4, end)) {
        return info;
    }
    for (u32 i = 0; i < pairwise; ++i) {
        info.pairwise_ccmp = info.pairwise_ccmp || suite_is(element + at, kSuiteCcmp);
        at += 4;
    }

    if (!readable(at, 2, end)) {
        return info;
    }
    const u32 akm_count = read_le16(element + at);
    at += 2;
    if (!readable(at, akm_count * 4, end)) {
        return info;
    }
    for (u32 i = 0; i < akm_count; ++i) {
        info.akm_psk = info.akm_psk || suite_is(element + at, kSuitePsk);
        at += 4;
    }

    if (!readable(at, 2, end)) {
        return info;
    }
    const u16 capabilities = read_le16(element + at);
    info.mfpr = (capabilities & kRsnMfpr) != 0;
    info.mfpc = (capabilities & kRsnMfpc) != 0;
    return info;
}

Security classify(u16 capability, const RsnInfo& rsn, bool has_wpa1) {
    const bool privacy = (capability & kCapabilityPrivacy) != 0;
    if (rsn.present) {
        if (privacy && rsn.group == kSuiteCcmp && rsn.pairwise_ccmp && rsn.akm_psk && !rsn.mfpr) {
            return Security::Wpa2Psk;
        }
        return Security::Unsupported;
    }
    return !has_wpa1 && !privacy ? Security::Open : Security::Unsupported;
}

bool parse_bss(const u8* frame, u32 bytes, u8 rx_channel, i8 signal_dbm, u64 now_us, Bss& out) {
    if (frame == nullptr || bytes < kBeaconBodyBytes ||
        (frame[0] != kFcBeacon && frame[0] != kFcProbeResponse)) {
        return false;
    }

    out = Bss{};
    copy_bytes(out.bssid, frame + 16, kMacBytes);
    out.beacon_interval = read_le16(frame + 32);
    out.capability = read_le16(frame + 34);
    out.channel = rx_channel;
    out.signal_dbm = signal_dbm;
    out.seen_us = now_us;

    bool has_ssid = false, has_rates = false, has_ds = false, has_erp = false, has_rsn = false;
    bool has_wpa1 = false;
    RsnInfo rsn{};

    u32 at = kBeaconBodyBytes;
    while (at + 2 <= bytes) {
        const u8 id = frame[at];
        const u32 length = frame[at + 1];
        if (length > bytes - at - 2) {
            break;
        }
        const u8* const data = frame + at + 2;
        switch (id) {
        case kElementSsid:
            if (!has_ssid && length <= kSsidBytes) {
                has_ssid = true;
                bool blank = true;
                // Some access points hide the name as zero bytes, not a zero length.
                for (u32 i = 0; i < length; ++i) {
                    out.ssid.bytes[i] = data[i];
                    blank = blank && data[i] == 0;
                }
                out.ssid.length = blank ? 0 : static_cast<u8>(length);
            }
            break;
        case kElementSupportedRates:
            if (!has_rates) {
                has_rates = true;
                constexpr u32 kRateEntries = sizeof(out.rates);
                const u32 count = length < kRateEntries ? length : kRateEntries;
                copy_bytes(out.rates, data, count);
                out.rate_count = static_cast<u8>(count);
            }
            break;
        case kElementExtendedRates: {
            constexpr u32 kRateEntries = sizeof(out.rates);
            const u32 room = kRateEntries - out.rate_count;
            const u32 count = length < room ? length : room;
            copy_bytes(out.rates + out.rate_count, data, count);
            out.rate_count = static_cast<u8>(out.rate_count + count);
            break;
        }
        case kElementDs:
            if (!has_ds && length >= 1) {
                has_ds = true;
                out.channel = data[0];
            }
            break;
        case kElementErp:
            if (!has_erp && length >= 1) {
                has_erp = true;
                out.erp_protection = (data[0] & 0x02) != 0;
            }
            break;
        case kElementRsn:
            if (!has_rsn) {
                has_rsn = true;
                const u32 element_bytes = length + 2;
                if (element_bytes <= kMaxRsnBytes) {
                    copy_bytes(out.rsn, frame + at, element_bytes);
                    out.rsn_bytes = static_cast<u8>(element_bytes);
                    rsn = parse_rsn(out.rsn, element_bytes);
                } else {
                    // Too large to keep for the handshake, so it cannot be used.
                    rsn.present = true;
                }
            }
            break;
        case kElementVendor:
            if (length >= kWpa1OuiBytes && same_bytes(data, kWpa1Oui, kWpa1OuiBytes)) {
                has_wpa1 = true;
            }
            break;
        }
        at += 2 + length;
    }

    out.security = classify(out.capability, rsn, has_wpa1);
    return true;
}

u32 build_probe_request(const u8 (&own)[kMacBytes], const Ssid* ssid, u16 seq, u8* out,
                        u32 capacity) {
    const u32 declared = ssid == nullptr ? 0 : static_cast<u32>(ssid->length);
    const u32 ssid_bytes = declared < kSsidBytes ? declared : kSsidBytes;
    const u32 length = kHeaderBytes + 2 + ssid_bytes +
                       (2 + kSupportedRateBytes) + (2 + kExtendedRateBytes);
    if (out == nullptr || capacity < length) {
        return 0;
    }

    write_header(out, kFcProbeRequest, 0, kBroadcast, own, kBroadcast, seq);
    u32 at = kHeaderBytes;
    out[at++] = kElementSsid;
    out[at++] = static_cast<u8>(ssid_bytes);
    if (ssid != nullptr) {
        copy_bytes(out + at, ssid->bytes, ssid_bytes);
    }
    at += ssid_bytes;
    out[at++] = kElementSupportedRates;
    out[at++] = static_cast<u8>(kSupportedRateBytes);
    copy_bytes(out + at, kSupportedRates, kSupportedRateBytes);
    at += kSupportedRateBytes;
    out[at++] = kElementExtendedRates;
    out[at++] = static_cast<u8>(kExtendedRateBytes);
    copy_bytes(out + at, kExtendedRates, kExtendedRateBytes);
    at += kExtendedRateBytes;
    return at;
}

u32 build_auth(const u8 (&own)[kMacBytes], const u8 (&bssid)[kMacBytes], u16 seq, u8* out,
               u32 capacity) {
    constexpr u32 kLength = kHeaderBytes + 6;
    if (out == nullptr || capacity < kLength) {
        return 0;
    }

    write_header(out, kFcAuth, 0, bssid, own, bssid, seq);
    write_le16(out + kHeaderBytes, kAuthAlgorithmOpen);
    write_le16(out + kHeaderBytes + 2, kAuthSequenceRequest);
    write_le16(out + kHeaderBytes + 4, kAuthStatusSuccess);
    return kLength;
}

u32 build_assoc_request(const u8 (&own)[kMacBytes], const Bss& bss, bool wpa2, u16 seq, u8* out,
                        u32 capacity) {
    constexpr u32 kFixedBodyBytes = 4;
    constexpr u32 kRsnBytes = sizeof(kStationRsn);
    const u32 declared = bss.ssid.length;
    const u32 ssid_bytes = declared < kSsidBytes ? declared : kSsidBytes;
    const u32 length = kHeaderBytes + kFixedBodyBytes + 2 + ssid_bytes +
                       (2 + kSupportedRateBytes) + (2 + kExtendedRateBytes) +
                       (wpa2 ? kRsnBytes : 0);
    if (out == nullptr || capacity < length) {
        return 0;
    }

    u16 capability = kCapabilityEss | kCapabilityShortPreamble | kCapabilityShortSlot;
    if ((bss.capability & kCapabilityPrivacy) != 0) {
        capability |= kCapabilityPrivacy;
    }

    write_header(out, kFcAssocRequest, 0, bss.bssid, own, bss.bssid, seq);
    u32 at = kHeaderBytes;
    write_le16(out + at, capability);
    at += 2;
    write_le16(out + at, kListenInterval);
    at += 2;
    out[at++] = kElementSsid;
    out[at++] = static_cast<u8>(ssid_bytes);
    copy_bytes(out + at, bss.ssid.bytes, ssid_bytes);
    at += ssid_bytes;
    out[at++] = kElementSupportedRates;
    out[at++] = static_cast<u8>(kSupportedRateBytes);
    copy_bytes(out + at, kSupportedRates, kSupportedRateBytes);
    at += kSupportedRateBytes;
    out[at++] = kElementExtendedRates;
    out[at++] = static_cast<u8>(kExtendedRateBytes);
    copy_bytes(out + at, kExtendedRates, kExtendedRateBytes);
    at += kExtendedRateBytes;
    if (wpa2) {
        copy_bytes(out + at, kStationRsn, kRsnBytes);
        at += kRsnBytes;
    }
    return at;
}

u32 build_deauth(const u8 (&own)[kMacBytes], const u8 (&bssid)[kMacBytes], u16 reason, u16 seq,
                 u8* out, u32 capacity) {
    constexpr u32 kLength = kHeaderBytes + 2;
    if (out == nullptr || capacity < kLength) {
        return 0;
    }

    write_header(out, kFcDeauth, 0, bssid, own, bssid, seq);
    write_le16(out + kHeaderBytes, reason);
    return kLength;
}

u32 from_ethernet(const u8* eth, u32 bytes, const u8 (&bssid)[kMacBytes], u16 seq, u8* out,
                  u32 capacity) {
    if (eth == nullptr || bytes < kEthernetHeaderBytes) {
        return 0;
    }
    const u32 payload = bytes - kEthernetHeaderBytes;
    const u32 length = kHeaderBytes + kSnapBytes + payload;
    if (out == nullptr || capacity < length) {
        return 0;
    }

    write_header(out, kFcData, kToDs, bssid, eth + 6, eth, seq);
    u8* const snap = out + kHeaderBytes;
    snap[0] = 0xAA;
    snap[1] = 0xAA;
    snap[2] = 0x03;
    snap[3] = 0x00;
    snap[4] = 0x00;
    const u16 ethertype = static_cast<u16>((eth[12] << 8) | eth[13]);
    snap[5] = ethertype == 0x80F3 || ethertype == 0x8137 ? 0xF8 : 0x00;
    snap[6] = eth[12];
    snap[7] = eth[13];
    copy_bytes(out + kHeaderBytes + kSnapBytes, eth + kEthernetHeaderBytes, payload);
    return length;
}

u32 to_ethernet(const u8* frame, u32 header_bytes, u32 bytes, u8* out, u32 capacity) {
    if (frame == nullptr || header_bytes < kHeaderBytes || header_bytes > bytes) {
        return 0;
    }
    if (frame[0] == kFcNullData || frame[0] == kFcQosNull ||
        ((static_cast<u32>(frame[0]) >> 2) & 0x03) != kFrameTypeData) {
        return 0;
    }
    if (bytes - header_bytes < kSnapBytes) {
        return 0;
    }
    const u8* const snap = frame + header_bytes;
    if (snap[0] != 0xAA || snap[1] != 0xAA || snap[2] != 0x03 ||
        snap[3] != 0x00 || snap[4] != 0x00 || (snap[5] != 0x00 && snap[5] != 0xF8)) {
        return 0;
    }

    const u32 payload = bytes - header_bytes - kSnapBytes;
    const u32 length = kEthernetHeaderBytes + payload;
    if (out == nullptr || capacity < length) {
        return 0;
    }

    copy_bytes(out, frame + 4, kMacBytes);        // A1 is the destination
    copy_bytes(out + 6, frame + 16, kMacBytes);   // A3 is the source
    out[12] = snap[6];
    out[13] = snap[7];
    copy_bytes(out + kEthernetHeaderBytes, snap + kSnapBytes, payload);
    return length;
}

bool parse_auth(const u8* frame, u32 bytes, AuthReply& out) {
    if (frame == nullptr || bytes < kHeaderBytes + 6 || frame[0] != kFcAuth) {
        return false;
    }
    out.algorithm = read_le16(frame + kHeaderBytes);
    out.sequence = read_le16(frame + kHeaderBytes + 2);
    out.status = read_le16(frame + kHeaderBytes + 4);
    return true;
}

bool parse_assoc_response(const u8* frame, u32 bytes, AssocReply& out) {
    if (frame == nullptr || bytes < kHeaderBytes + 6 ||
        (frame[0] != kFcAssocResponse && frame[0] != kFcReassocResponse)) {
        return false;
    }
    out.capability = read_le16(frame + kHeaderBytes);
    out.status = read_le16(frame + kHeaderBytes + 2);
    out.aid = static_cast<u16>(read_le16(frame + kHeaderBytes + 4) & 0x3FFF);
    return true;
}

bool parse_reason(const u8* frame, u32 bytes, u16& reason) {
    if (frame == nullptr || bytes < kHeaderBytes + 2 ||
        (frame[0] != kFcDeauth && frame[0] != kFcDisassoc)) {
        return false;
    }
    reason = read_le16(frame + kHeaderBytes);
    return true;
}

}
