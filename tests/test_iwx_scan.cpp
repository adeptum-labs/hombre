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

#include "check.hpp"
#include "net/iwx_scan.hpp"

#include <cstring>

using namespace hombre;
using namespace hombre::net::iwx;
using namespace hombre::net::wifi;

namespace {

constexpr u8 kMac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};

bool is_cck_rate(u8 rate) {
    const u8 value = rate & 0x7f;
    return value == 2 || value == 4 || value == 11 || value == 22;
}

RadioChannel make_channel(u8 number, bool five_ghz) {
    RadioChannel channel{};
    channel.number = number;
    channel.five_ghz = five_ghz;
    return channel;
}

constexpr u8 u8v(u32 value) {
    return static_cast<u8>(value);
}

constexpr u16 u16v(u32 value) {
    return static_cast<u16>(value);
}

void builds_a_v14_request() {
    const RadioChannel channels[3] = {make_channel(1, false), make_channel(6, false),
                                      make_channel(36, true)};
    scan_req_umac_v14 request{};
    const u32 size = build_scan(reinterpret_cast<u8*>(&request), sizeof request, kMac,
                                channels, 3, nullptr, 3, 3);
    CHECK_EQ(size, 1940u);
    CHECK_EQ(size, static_cast<u32>(sizeof(scan_req_umac_v14)));
    CHECK_EQ(request.uid, 0u);
    CHECK_EQ(request.ooc_priority, kScanPriorityExt6);

    const scan_general_params_v10& general = request.scan_params.general_params;
    CHECK_EQ(general.flags,
             static_cast<u16>(kUmacScanGenFlagsV2ForcePassive |
                              kUmacScanGenFlagsV2PassAll |
                              kUmacScanGenFlagsV2NtfyIterComplete |
                              kUmacScanGenFlagsV2AdaptiveDwell));
    CHECK_EQ(general.adwell_default_2g, u8v(2));
    CHECK_EQ(general.adwell_default_5g, u8v(8));
    CHECK_EQ(general.adwell_default_social_chn, u8v(10));
    CHECK_EQ(general.adwell_max_budget, u16v(300));
    CHECK_EQ(general.scan_priority, 6u);
    CHECK_EQ(general.active_dwell[0], u8v(10));
    CHECK_EQ(general.passive_dwell[0], u8v(110));
    CHECK_EQ(general.active_dwell[1], u8v(10));
    CHECK_EQ(general.passive_dwell[1], u8v(110));
    CHECK_EQ(general.max_out_of_time[0], 0u);
    CHECK_EQ(general.suspend_time[1], 0u);
    CHECK_EQ(request.scan_params.periodic_params.schedule[0].interval, u16v(0));
    CHECK_EQ(request.scan_params.periodic_params.schedule[0].iter_count, u8v(1));

    const scan_channel_params_v6& channel_params = request.scan_params.channel_params;
    CHECK_EQ(channel_params.flags, u8v(kScanChannelFlagEnableChanOrder));
    CHECK_EQ(channel_params.n_aps_override[0], u8v(10));
    CHECK_EQ(channel_params.n_aps_override[1], u8v(2));
    CHECK_EQ(channel_params.count, u8v(3));
    CHECK_EQ(channel_params.channel_config[0].v2.channel_num, u8v(1));
    CHECK_EQ(channel_params.channel_config[0].v2.band, u8v(kPhyBand24));
    CHECK_EQ(channel_params.channel_config[0].v2.iter_count, u8v(1));
    CHECK_EQ(channel_params.channel_config[0].v2.iter_interval, u8v(0));
    CHECK_EQ(channel_params.channel_config[0].flags, 0u);
    CHECK_EQ(channel_params.channel_config[1].v2.channel_num, u8v(6));
    CHECK_EQ(channel_params.channel_config[1].v2.band, u8v(kPhyBand24));
    CHECK_EQ(channel_params.channel_config[2].v2.channel_num, u8v(36));
    CHECK_EQ(channel_params.channel_config[2].v2.band, u8v(kPhyBand5));
}

void builds_the_probe_template() {
    const RadioChannel channels[2] = {make_channel(1, false), make_channel(36, true)};
    scan_req_umac_v14 request{};
    CHECK_EQ(build_scan(reinterpret_cast<u8*>(&request), sizeof request, kMac, channels,
                        2, nullptr, 3, 3),
             1940u);
    const scan_probe_req& preq = request.scan_params.probe_params.preq;
    CHECK_EQ(preq.mac_header.offset, u16v(0));
    CHECK_EQ(preq.mac_header.len, u16v(26));
    CHECK_EQ(preq.band_data[0].offset, u16v(26));
    CHECK_EQ(preq.band_data[0].len, u16v(19));
    CHECK_EQ(preq.band_data[1].offset, u16v(45));
    CHECK_EQ(preq.band_data[1].len, u16v(10));
    CHECK_EQ(preq.common_data.offset, u16v(55));
    CHECK_EQ(preq.common_data.len, u16v(0));
    CHECK_EQ(preq.mac_header.offset + preq.mac_header.len, preq.band_data[0].offset);
    CHECK_EQ(preq.band_data[0].offset + preq.band_data[0].len, preq.band_data[1].offset);
    CHECK_EQ(preq.band_data[1].offset + preq.band_data[1].len, preq.common_data.offset);
    CHECK(static_cast<u32>(preq.common_data.offset + preq.common_data.len) <=
          static_cast<u32>(sizeof preq.buf));

    CHECK_EQ(preq.buf[0], u8v(0x40));
    CHECK_EQ(preq.buf[1], u8v(0));
    for (u32 i = 0; i < 6; ++i) {
        CHECK_EQ(preq.buf[4 + i], u8v(0xff));
        CHECK_EQ(preq.buf[10 + i], kMac[i]);
        CHECK_EQ(preq.buf[16 + i], u8v(0xff));
    }
    CHECK_EQ(preq.buf[24], u8v(0));
    CHECK_EQ(preq.buf[25], u8v(0));
    CHECK_EQ(preq.buf[26], u8v(1));
    CHECK_EQ(preq.buf[27], u8v(8));
    CHECK_EQ(preq.buf[36], u8v(50));
    CHECK_EQ(preq.buf[37], u8v(4));
    CHECK_EQ(preq.buf[42], u8v(3));
    CHECK_EQ(preq.buf[43], u8v(1));
    CHECK_EQ(preq.buf[44], u8v(0));

    const u32 rates_at = preq.band_data[1].offset;
    CHECK_EQ(preq.buf[rates_at], u8v(1));
    CHECK_EQ(preq.buf[rates_at + 1], u8v(8));
    for (u32 i = 0; i < 8; ++i) {
        CHECK(!is_cck_rate(preq.buf[rates_at + 2 + i]));
    }
}

void builds_a_directed_scan() {
    Ssid ssid{};
    ssid.length = 5;
    std::memcpy(ssid.bytes, "test1", 5);
    const RadioChannel channels[2] = {make_channel(1, false), make_channel(36, true)};
    scan_req_umac_v14 request{};
    CHECK_EQ(build_scan(reinterpret_cast<u8*>(&request), sizeof request, kMac, channels,
                        2, &ssid, 3, 3),
             1940u);
    const scan_probe_params_v4& probe = request.scan_params.probe_params;
    CHECK_EQ(probe.direct_scan[0].id, u8v(0));
    CHECK_EQ(probe.direct_scan[0].len, u8v(5));
    CHECK(std::memcmp(probe.direct_scan[0].ssid, "test1", 5) == 0);
    CHECK_EQ(probe.preq.buf[25], u8v(0));
    CHECK_EQ(request.scan_params.general_params.flags &
                 kUmacScanGenFlagsV2ForcePassive,
             0u);
    CHECK_EQ(request.scan_params.channel_params.channel_config[0].flags, 1u);
    CHECK_EQ(request.scan_params.channel_params.channel_config[1].flags, 1u);
}

void caps_the_channel_count() {
    RadioChannel many[70]{};
    for (u32 i = 0; i < 70; ++i) {
        many[i].number = static_cast<u8>(i + 1);
        many[i].five_ghz = i >= 14;
    }
    scan_req_umac_v14 request{};
    CHECK_EQ(build_scan(reinterpret_cast<u8*>(&request), sizeof request, kMac, many, 70,
                        nullptr, 3, 3),
             1940u);
    CHECK_EQ(request.scan_params.channel_params.count, u8v(67));
    CHECK_EQ(request.scan_params.channel_params.channel_config[66].v2.channel_num,
             u8v(67));
}

void refuses_short_capacity() {
    const RadioChannel channels[1] = {make_channel(1, false)};
    u8 small[sizeof(scan_req_umac_v14) - 1]{};
    CHECK_EQ(build_scan(small, sizeof small, kMac, channels, 1, nullptr, 3, 3), 0u);
    CHECK_EQ(build_scan(nullptr, 1940, kMac, channels, 1, nullptr, 3, 3), 0u);
    scan_req_umac_v14 request{};
    CHECK_EQ(build_scan(reinterpret_cast<u8*>(&request), sizeof request, kMac, nullptr,
                        1, nullptr, 3, 3),
             0u);
}

void parses_scan_notifications() {
    umac_scan_complete short_notif{};
    u8 data[15]{};
    CHECK(!parse_scan_complete(data, sizeof data, short_notif));

    u8 complete[16]{};
    complete[0] = 0x44;
    complete[1] = 0x33;
    complete[2] = 0x22;
    complete[3] = 0x11;
    complete[4] = 1;
    complete[5] = 2;
    complete[6] = 3;
    complete[7] = 4;
    complete[8] = 0x88;
    complete[9] = 0x77;
    complete[10] = 0x66;
    complete[11] = 0x55;
    umac_scan_complete parsed{};
    CHECK(parse_scan_complete(complete, sizeof complete, parsed));
    CHECK_EQ(parsed.uid, 0x11223344u);
    CHECK_EQ(parsed.last_schedule, u8v(1));
    CHECK_EQ(parsed.last_iter, u8v(2));
    CHECK_EQ(parsed.status, u8v(3));
    CHECK_EQ(parsed.ebs_status, u8v(4));
    CHECK_EQ(parsed.time_from_last_iter, 0x55667788u);

    u8 iteration[16]{};
    iteration[4] = 2;
    iteration[5] = 1;
    iteration[6] = 0;
    iteration[7] = 36;
    iteration[8] = 0x78;
    iteration[9] = 0x56;
    iteration[10] = 0x34;
    iteration[11] = 0x12;
    umac_scan_iter_complete_notif iter_parsed{};
    CHECK(parse_scan_iteration(iteration, sizeof iteration, iter_parsed));
    CHECK_EQ(iter_parsed.scanned_channels, u8v(2));
    CHECK_EQ(iter_parsed.status, u8v(1));
    CHECK_EQ(iter_parsed.last_channel, u8v(36));
    CHECK_EQ(iter_parsed.tsf_low, 0x12345678u);
    umac_scan_abort abort{};
    CHECK_EQ(scan_abort(abort), 8u);
    CHECK_EQ(abort.uid, 0u);
    CHECK_EQ(abort.flags, 0u);
}

}

int main() {
    builds_a_v14_request();
    builds_the_probe_template();
    builds_a_directed_scan();
    caps_the_channel_count();
    refuses_short_capacity();
    parses_scan_notifications();
    return check::finish("test_iwx_scan");
}
