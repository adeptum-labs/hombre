/*
 * The Hombre Operating System.
 * Copyright © 2026 Adam Waldenberg and Adeptum AB.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later AND ISC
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

/*
 * Ported from OpenBSD sys/dev/pci/if_iwn.c 1.264.
 *
 * Copyright (c) 2007-2010 Damien Bergamini <damien.bergamini@free.fr>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 */

#include "iwn4965_cmds.hpp"

#include <cstddef>
#include <cstring>

#include "wifi_frames.hpp"

namespace {

using namespace hombre;
using namespace hombre::net;
using namespace hombre::net::iwn;

constexpr u32 kFrameHeaderBytes = 24;
constexpr u32 kScanEssidSlots = 20;
constexpr u32 kScanHeaderBytes = sizeof(ScanHdr);
constexpr u32 kCmdDataBytes = sizeof(CmdData);
constexpr u32 kScanEssidBytes = sizeof(ScanEssid);
constexpr u32 kScanChanBytes = sizeof(ScanChan);
constexpr u32 kProbeBufferBytes = 96;
constexpr u16 kScanQuietTime = 10;
constexpr u16 kScanQuietThreshold = 1;
constexpr u8 kElementSsid = 0;

constexpr u32 kActiveDwell2ghz = 30;
constexpr u32 kActiveDwellFactor2ghz = 3;
constexpr u32 kPassiveDwellBase = 100;
constexpr u32 kPassiveDwell2ghz = 20;
constexpr u16 kGoodCrcDefault = 1;
constexpr u16 kGoodCrcNever = 0xFFFF;

constexpr u16 kLinkqAmpduLimit = 4000;
constexpr u8 kLinkqAmpduThreshold = 3;
constexpr u8 kHighestLegacyRidx = 11;

constexpr u8 kNonQosTid = 8;
constexpr u8 kQosAckPolicyMask = 0x60;
constexpr u8 kQosAckPolicyNoack = 0x20;
constexpr u8 kSubtypeMask = 0xF0;
constexpr u8 kSubtypeAssocRequest = 0x00;
constexpr u8 kSubtypeReassocRequest = 0x20;
constexpr u8 kAntennaMask = 0x03;
constexpr u8 kRtsNtries = 60;
constexpr u8 kDataNtries = 15;

constexpr u8 kRfGain2ghz = 0x28;
constexpr u8 kDspGain = 0x6E;
constexpr u16 kEnergyOfdmThreshold = 62;
constexpr u16 kBarker = 190;
constexpr u16 kBarkerMrc = 390;
constexpr u16 kCckX4Initial = 125;

constexpr u32 kCommandQueue = 4;
constexpr u32 kQueueMask = 0x0F;
constexpr u32 kReplyBit = 0x80;

u16 le16(const u8* at) {
    return static_cast<u16>(at[0] | (at[1] << 8));
}

u32 le32(const u8* at) {
    return static_cast<u32>(at[0]) | (static_cast<u32>(at[1]) << 8) |
           (static_cast<u32>(at[2]) << 16) | (static_cast<u32>(at[3]) << 24);
}

bool is_qos_data(u8 fc0) {
    return (fc0 & 0x0C) == 0x08 && (fc0 & 0x80) != 0;
}

u16 rxchain_scan(u16 mask) {
    return static_cast<u16>(rxchain_valid(mask) | rxchain_force_mimo_sel(mask) |
                            kRxchainDriverForce | rxchain_force_sel(mask));
}

}

namespace hombre::net::iwn {

u32 build_rxon_config(const u8 (&mac)[6], u8 channel, Rxon& out) {
    out = Rxon{};
    std::memcpy(out.myaddr, mac, sizeof out.myaddr);
    std::memcpy(out.wlap, mac, sizeof out.wlap);
    out.mode = kModeSta;
    out.chan = channel;
    out.flags = kRxonTsf | kRxonCtsToSelf | kRxonAuto | kRxon24ghz;
    out.filter = kFilterMulticast;
    out.cck_mask = 0x0F;
    out.ofdm_mask = 0xFF;
    out.ht_single_mask = 0xFF;
    out.ht_dual_mask = 0xFF;
    out.ht_triple_mask = 0xFF;
    const u16 mask = static_cast<u16>(kAntAbc);
    out.rxchain = static_cast<u16>(rxchain_valid(mask) | rxchain_mimo_count(3) |
                                   rxchain_idle_count(3));
    return kRxonSize4965;
}

u32 build_rxon_auth(const Rxon& base, const wifi::JoinParams& join, Rxon& out) {
    out = base;
    std::memcpy(out.bssid, join.bssid, sizeof out.bssid);
    out.chan = join.channel;
    u32 flags = kRxonTsf | kRxonCtsToSelf;
    if (!join.five_ghz) {
        flags |= kRxonAuto | kRxon24ghz;
    }
    if (join.protection) {
        flags |= kRxonTggProt;
    }
    if (join.short_slot) {
        flags |= kRxonShslot;
    }
    if (join.short_preamble) {
        flags |= kRxonShpreamble;
    }
    out.flags = flags;
    out.cck_mask = 0x0F;
    out.ofdm_mask = 0x15;
    return kRxonSize4965;
}

u32 build_rxon_run(const Rxon& base, const wifi::JoinParams& join, Rxon& out) {
    out = base;
    out.associd = join.aid;
    out.filter |= kFilterBss;
    return kRxonSize4965;
}

u32 build_timing(const wifi::JoinParams& join, u64 tsf, CmdTiming& out) {
    out = CmdTiming{};
    out.tstamp = tsf;
    out.bintval = join.beacon_interval;
    out.lintval = 10;
    const u64 interval = static_cast<u64>(join.beacon_interval) * 1024;
    out.binitval = interval == 0 ? 0 : static_cast<u32>(interval - tsf % interval);
    return static_cast<u32>(sizeof out);
}

u32 build_node(const u8 (&mac)[6], u8 id, NodeInfo4965& out) {
    out = NodeInfo4965{};
    std::memcpy(out.macaddr, mac, sizeof out.macaddr);
    out.id = id;
    return static_cast<u32>(sizeof out);
}

u32 build_link_quality(u8 id, u8 ridx_top, u8 txant, LinkQuality& out) {
    out = LinkQuality{};
    out.id = id;
    out.antmsk_1stream = static_cast<u8>(txant & kAntennaMask);
    out.antmsk_2stream = static_cast<u8>(kAntAb);
    out.ampdu_max = id == k4965IdBroadcast ? kAmpduMaxNoAgg : kAmpduMax;
    out.ampdu_threshold = kLinkqAmpduThreshold;
    out.ampdu_limit = kLinkqAmpduLimit;

    u32 ridx = ridx_top > kHighestLegacyRidx ? kHighestLegacyRidx : ridx_top;
    for (u32 i = 0; i < kMaxTxRetries; ++i) {
        const Rate& rate = iwn_rates[ridx];
        out.retry[i].plcp = rate.plcp;
        out.retry[i].rflags = static_cast<u8>(rate.flags | rflag_ant(out.antmsk_1stream));
        if (ridx > kRidxCck1) {
            --ridx;
        }
    }
    return static_cast<u32>(sizeof out);
}

u32 build_scan(const wifi::Radio& channels, const wifi::Ssid* ssid, const u8 (&mac)[6],
               u8* out, u32 capacity) {
    if (out == nullptr) {
        return 0;
    }
    const u32 declared = channels.channel_count < wifi::kMaxChannels ? channels.channel_count
                                                                     : wifi::kMaxChannels;
    u32 count = 0;
    bool any_active = false;
    for (u32 i = 0; i < declared; ++i) {
        const wifi::RadioChannel& channel = channels.channels[i];
        if (channel.five_ghz || channel.number == 0) {
            continue;
        }
        ++count;
        any_active = any_active || channel.active;
    }

    u8 probe[kProbeBufferBytes]{};
    const u32 probe_bytes = wifi::build_probe_request(mac, ssid, 0, probe, sizeof probe);
    const u32 head = kScanHeaderBytes + kCmdDataBytes + kScanEssidSlots * kScanEssidBytes;
    const u32 total = head + probe_bytes + count * kScanChanBytes;
    if (probe_bytes == 0 || total > capacity || total > 0xFFFFu) {
        return 0;
    }
    std::memset(out, 0, total);

    ScanHdr hdr{};
    hdr.len = static_cast<u16>(total);
    hdr.nchan = static_cast<u8>(count);
    hdr.quiet_time = kScanQuietTime;
    hdr.quiet_threshold = kScanQuietThreshold;
    hdr.crc_threshold = any_active ? kGoodCrcDefault : kGoodCrcNever;
    hdr.rxchain = rxchain_scan(static_cast<u16>(kAntAbc));
    hdr.flags = kRxon24ghz | kRxonAuto;
    hdr.filter = kFilterMulticast | kFilterBeacon;
    std::memcpy(out, &hdr, sizeof hdr);

    CmdData tx{};
    tx.len = static_cast<u16>(probe_bytes);
    tx.flags = kTxAutoSeq;
    tx.plcp = iwn_rates[kRidxCck1].plcp;
    tx.rflags = static_cast<u8>(kRflagCck | rflag_ant(static_cast<u8>(kAntA)));
    tx.id = k4965IdBroadcast;
    tx.lifetime = kLifetimeInfinite;
    std::memcpy(out + kScanHeaderBytes, &tx, sizeof tx);

    if (ssid != nullptr && ssid->length != 0) {
        ScanEssid essid{};
        essid.id = kElementSsid;
        const u32 ssid_bytes = static_cast<u32>(ssid->length) < wifi::kSsidBytes
                                   ? ssid->length
                                   : wifi::kSsidBytes;
        essid.len = static_cast<u8>(ssid_bytes);
        std::memcpy(essid.data, ssid->bytes, essid.len);
        std::memcpy(out + kScanHeaderBytes + kCmdDataBytes, &essid, sizeof essid);
    }
    std::memcpy(out + head, probe, probe_bytes);

    const u16 passive_dwell = static_cast<u16>(kPassiveDwellBase + kPassiveDwell2ghz);
    u32 at = head + probe_bytes;
    for (u32 i = 0; i < declared; ++i) {
        const wifi::RadioChannel& channel = channels.channels[i];
        if (channel.five_ghz || channel.number == 0) {
            continue;
        }
        const u32 probes = channel.active ? 1 : 0;
        const u16 active_dwell =
            static_cast<u16>(kActiveDwell2ghz + kActiveDwellFactor2ghz * (probes + 1));

        ScanChan entry{};
        entry.flags = kChanPassive;
        if (channel.active) {
            entry.flags = kChanActive | chan_npbreqs(probes);
        }
        entry.chan = channel.number;
        entry.rf_gain = kRfGain2ghz;
        entry.dsp_gain = kDspGain;
        entry.active = active_dwell;
        entry.passive = passive_dwell > active_dwell ? passive_dwell
                                                     : static_cast<u16>(active_dwell + 1);
        std::memcpy(out + at, &entry, sizeof entry);
        at += kScanChanBytes;
    }
    return total;
}

u32 build_tx(const u8* frame, u32 bytes, bool mgmt, bool multicast, u8 ridx, u8 node_id,
             CmdData& cmd) {
    cmd = CmdData{};
    if (frame == nullptr || bytes < kFrameHeaderBytes || bytes > 0xFFFFu) {
        return 0;
    }
    const u32 header_bytes = wifi::header_length(frame, bytes);
    if (header_bytes == 0) {
        return 0;
    }
    u8 tid = kNonQosTid;
    bool no_ack = false;
    if (is_qos_data(frame[0])) {
        const u32 qos_at = kFrameHeaderBytes + ((frame[1] & 0x03) == 0x03 ? 6 : 0);
        if (qos_at + 2 <= header_bytes) {
            tid = frame[qos_at] & 0x0F;
            no_ack = (frame[qos_at] & kQosAckPolicyMask) == kQosAckPolicyNoack;
        }
    }
    const u32 pad = (header_bytes & 3) == 0 ? 0 : 4 - (header_bytes & 3);

    const bool broadcast = mgmt || multicast;
    u32 rate_index = broadcast ? kRidxCck1 : ridx;
    if (rate_index > kRidxMax) {
        rate_index = kRidxCck1;
    }
    u32 flags = 0;
    if (!multicast && !no_ack) {
        flags |= kTxNeedAck;
    }
    if (pad != 0) {
        flags |= kTxNeedPadding;
    }
    if (!broadcast) {
        flags |= kTxLinkq;
    }

    cmd.len = static_cast<u16>(bytes);
    cmd.flags = flags;
    cmd.plcp = iwn_rates[rate_index].plcp;
    cmd.rflags = iwn_rates[rate_index].flags;
    if (broadcast) {
        // Frames that use the link quality table take the antenna from it.
        cmd.rflags = static_cast<u8>(cmd.rflags | rflag_ant(static_cast<u8>(kAntA)));
    }
    cmd.id = broadcast ? k4965IdBroadcast : node_id;
    cmd.security = 0;
    cmd.linkq = 0;
    cmd.rts_ntries = kRtsNtries;
    cmd.data_ntries = kDataNtries;
    cmd.tid = tid;
    cmd.lifetime = kLifetimeInfinite;
    cmd.timeout = 0;
    if (mgmt) {
        const u8 subtype = frame[0] & kSubtypeMask;
        const bool assoc =
            subtype == kSubtypeAssocRequest || subtype == kSubtypeReassocRequest;
        cmd.timeout = assoc ? 3 : 2;
    }
    return header_bytes + pad;
}

u32 build_sensitivity_initial(SensitivityCmd& out) {
    out = SensitivityCmd{};
    const SensitivityLimits& limits = iwn4965_sensitivity_limits;
    out.which = kSensitivityWorktbl;
    out.energy_cck = static_cast<u16>(limits.energy_cck);
    out.energy_ofdm = static_cast<u16>(limits.energy_ofdm);
    out.corr_ofdm_x1 = static_cast<u16>(limits.min_ofdm_x1);
    out.corr_ofdm_mrc_x1 = static_cast<u16>(limits.min_ofdm_mrc_x1);
    out.corr_cck_mrc_x4 = static_cast<u16>(limits.min_cck_mrc_x4);
    out.corr_ofdm_x4 = static_cast<u16>(limits.min_ofdm_x4);
    out.corr_ofdm_mrc_x4 = static_cast<u16>(limits.min_ofdm_mrc_x4);
    out.corr_barker = kBarker;
    out.corr_barker_mrc = kBarkerMrc;
    out.corr_cck_x4 = kCckX4Initial;
    out.energy_ofdm_th = kEnergyOfdmThreshold;
    return static_cast<u32>(sizeof out);
}

u32 build_critical_temp(CriticalTemp& out) {
    out = CriticalTemp{};
    out.tempR = ctok(110);
    return static_cast<u32>(sizeof out);
}

u32 build_power_cam(bool pcie_l0s_enabled, PmgtCmd& out) {
    out = PmgtCmd{};
    if (!pcie_l0s_enabled) {
        out.flags = kPsPciPmgt;
    }
    return static_cast<u32>(sizeof out);
}

u32 build_btcoex(Bluetooth& out) {
    out = Bluetooth{};
    out.flags = kBtCoexChanAnn | kBtCoexBtPrio;
    out.lead_time = kBtLeadTimeDef;
    out.max_kill = kBtMaxKillDef;
    return static_cast<u32>(sizeof out);
}

bool parse_rx_buffer(const u8* buffer, u32 capacity, RxEvent& out) {
    out = RxEvent{};
    const u32 desc_bytes = static_cast<u32>(sizeof(RxDesc));
    if (buffer == nullptr || capacity < desc_bytes) {
        return false;
    }
    const u32 bytes = le32(buffer) & kRxDescLenMask;
    if (bytes > capacity - desc_bytes) {
        return false;
    }
    out.type = buffer[4];
    out.flags = buffer[5];
    out.idx = buffer[6];
    out.qid = buffer[7];
    out.is_reply = (out.qid & kReplyBit) == 0 && (out.qid & kQueueMask) == kCommandQueue;
    out.data = buffer + desc_bytes;
    out.bytes = bytes;
    return true;
}

bool parse_rx_done(const RxEvent& event, const u8*& frame, u32& frame_bytes, const RxStat*& stat) {
    frame = nullptr;
    frame_bytes = 0;
    stat = nullptr;
    if (event.data == nullptr) {
        return false;
    }
    const u32 stat_bytes = static_cast<u32>(sizeof(RxStat));
    if (event.bytes < stat_bytes) {
        return false;
    }
    const u8 cfg_phy_len = event.data[offsetof(RxStat, cfg_phy_len)];
    if (static_cast<u32>(cfg_phy_len) > kStatMaxlen) {
        return false;
    }
    const u16 length = le16(event.data + offsetof(RxStat, len));
    const u64 needed = static_cast<u64>(stat_bytes) + cfg_phy_len + length + sizeof(u32);
    if (needed > event.bytes) {
        return false;
    }
    const u8* const at = event.data + stat_bytes + cfg_phy_len;
    if ((le32(at + length) & kRxNoerror) != kRxNoerror) {
        return false;
    }
    stat = reinterpret_cast<const RxStat*>(event.data);
    frame = at;
    frame_bytes = length;
    return true;
}

bool parse_rx_mpdu(const RxEvent& event, const u8*& frame, u32& frame_bytes) {
    frame = nullptr;
    frame_bytes = 0;
    constexpr u32 kMpduHeaderBytes = 4;
    if (event.data == nullptr || event.bytes < kMpduHeaderBytes) {
        return false;
    }
    const u16 length = le16(event.data);
    const u64 needed = u64{kMpduHeaderBytes} + length + sizeof(u32);
    if (needed > event.bytes) {
        return false;
    }
    const u8* const at = event.data + kMpduHeaderBytes;
    if ((le32(at + length) & kRxNoerror) != kRxNoerror) {
        return false;
    }
    frame = at;
    frame_bytes = length;
    return true;
}

bool parse_alive(const RxEvent& event, UcodeInfo& out) {
    out = UcodeInfo{};
    constexpr u32 kNeeded = offsetof(UcodeInfo, valid) + sizeof(u32);
    if (event.data == nullptr || event.bytes < kNeeded) {
        return false;
    }
    const u32 bytes = event.bytes < sizeof out ? event.bytes : static_cast<u32>(sizeof out);
    std::memcpy(&out, event.data, bytes);
    return true;
}

bool parse_statistics(const RxEvent& event, u32& flags, u32& rawtemp) {
    flags = 0;
    rawtemp = 0;
    constexpr u32 kTempAt = offsetof(Stats, general) + offsetof(GeneralStats, temp);
    if (event.data == nullptr || event.bytes < kTempAt + sizeof(u32)) {
        return false;
    }
    flags = le32(event.data + offsetof(Stats, flags));
    rawtemp = le32(event.data + kTempAt);
    return true;
}

bool error_log_in_range(u32 errptr) {
    return errptr >= kFwDataBase &&
           u64{errptr} + sizeof(FwDump) <= u64{kFwDataBase} + k4965FwDataMaxsz;
}

const char* fw_error_name(u32 id) {
    constexpr u32 kNames = sizeof iwn_fw_errmsg / sizeof iwn_fw_errmsg[0];
    return id < kNames ? iwn_fw_errmsg[id] : "UNKNOWN";
}

void update_sched(u16* sched, u32 qid, u32 idx, u32 bytes) {
    if (sched == nullptr || qid >= k4965Ntxqueues || idx >= k4965SchedCount) {
        return;
    }
    u16* const slot = sched + qid * k4965SchedCount + idx;
    *slot = static_cast<u16>(bytes + 8);
    if (idx < kSchedWinsz) {
        slot[kTxRingCount] = *slot;
    }
}

u32 rx_write_pointer(u32 hw_index) {
    const u32 previous = hw_index == 0 ? kRxRingCount - 1 : hw_index - 1;
    return previous & ~7u;
}

bool CommandScript::push(u8 code, const void* data, u32 bytes) {
    if (count_ == kCapacity || bytes > kSlotBytes || (bytes != 0 && data == nullptr)) {
        return false;
    }
    Command& command = commands_[(head_ + count_) % kCapacity];
    command = Command{};
    command.code = code;
    command.bytes = static_cast<u16>(bytes);
    if (bytes != 0) {
        std::memcpy(command.data, data, bytes);
    }
    ++count_;
    return true;
}

bool CommandScript::push_large(u8 code, u32 bytes) {
    if (count_ == kCapacity || bytes > 0xFFFFu || has_large()) {
        return false;
    }
    Command& command = commands_[(head_ + count_) % kCapacity];
    command = Command{};
    command.code = code;
    command.large = true;
    command.bytes = static_cast<u16>(bytes);
    ++count_;
    return true;
}

void CommandScript::pop() {
    if (count_ == 0) {
        return;
    }
    commands_[head_] = Command{};
    head_ = (head_ + 1) % kCapacity;
    --count_;
}

void CommandScript::clear() {
    while (count_ != 0) {
        pop();
    }
    head_ = 0;
}

bool CommandScript::has_large() const {
    for (u32 i = 0; i < count_; ++i) {
        if (commands_[(head_ + i) % kCapacity].large) {
            return true;
        }
    }
    return false;
}

}
