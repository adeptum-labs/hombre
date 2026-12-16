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
#include "net/iwx_rx.hpp"

#include <cstddef>
#include <cstring>

using namespace hombre;
using namespace hombre::net::iwx;

namespace {

void put16(u8* at, u16 value) {
    at[0] = static_cast<u8>(value);
    at[1] = static_cast<u8>(value >> 8);
}

void put32(u8* at, u32 value) {
    at[0] = static_cast<u8>(value);
    at[1] = static_cast<u8>(value >> 8);
    at[2] = static_cast<u8>(value >> 16);
    at[3] = static_cast<u8>(value >> 24);
}

void put64(u8* at, u64 value) {
    put32(at, static_cast<u32>(value));
    put32(at + 4, static_cast<u32>(value >> 32));
}

u32 aligned_next(u32 total) {
    return (total + kFhRscsrFrameAlign - 1) & ~(kFhRscsrFrameAlign - 1);
}

u32 put_packet(u8* rb, u32 offset, u8 code, u8 group, u8 idx, u8 qid,
               const u8* payload, u32 bytes) {
    put32(rb + offset, 4 + bytes);
    rb[offset + 4] = code;
    rb[offset + 5] = group;
    rb[offset + 6] = idx;
    rb[offset + 7] = qid;
    if (bytes != 0) {
        std::memcpy(rb + offset + 8, payload, bytes);
    }
    return offset + aligned_next(8 + bytes);
}

void put_mpdu_desc(u8* desc, u16 mpdu_len, u32 status, u8 flags2, u8 energy_a,
                   u8 energy_b, u8 channel, u32 gp2, u32 tsf0, u32 tsf1) {
    put16(desc + offsetof(rx_mpdu_desc, mpdu_len), mpdu_len);
    desc[offsetof(rx_mpdu_desc, mac_flags2)] = flags2;
    put32(desc + offsetof(rx_mpdu_desc, status), status);
    const u32 v1 = offsetof(rx_mpdu_desc, v1);
    desc[v1 + offsetof(rx_mpdu_desc_v1, energy_a)] = energy_a;
    desc[v1 + offsetof(rx_mpdu_desc_v1, energy_b)] = energy_b;
    desc[v1 + offsetof(rx_mpdu_desc_v1, channel)] = channel;
    put32(desc + v1 + offsetof(rx_mpdu_desc_v1, gp2_on_air_rise), gp2);
    put32(desc + v1 + offsetof(rx_mpdu_desc_v1, tsf_on_air_rise0), tsf0);
    put32(desc + v1 + offsetof(rx_mpdu_desc_v1, tsf_on_air_rise1), tsf1);
}

u32 put_mpdu(u8* out, u16 mpdu_len, const u8* frame, u32 frame_bytes, u32 status,
             u8 flags2, u8 energy_a = 40, u8 energy_b = 0, u8 channel = 1,
             u32 gp2 = 0, u32 tsf0 = 0, u32 tsf1 = 0) {
    put_mpdu_desc(out, mpdu_len, status, flags2, energy_a, energy_b, channel, gp2,
                  tsf0, tsf1);
    std::memcpy(out + kRxDescSizeV1, frame, frame_bytes);
    return kRxDescSizeV1 + frame_bytes;
}

void make_data_header(u8* frame, u8 fc0, u8 fc1, u32 header_bytes) {
    frame[0] = fc0;
    frame[1] = fc1;
    for (u32 i = 2; i < header_bytes; ++i) {
        frame[i] = static_cast<u8>(i);
    }
}

void walks_three_packets_and_removes_pad() {
    u8 rb[kRbufSize]{};
    const u8 reply_payload[4] = {1, 2, 3, 4};
    u32 offset = put_packet(rb, 0, kNvmGetInfo, kRegulatoryAndNvmGroup, 4, 0,
                            reply_payload, 4);

    u8 frame24[27]{};
    make_data_header(frame24, 0x08, 0x01, 24);
    frame24[24] = 0xaa;
    frame24[25] = 0xbb;
    frame24[26] = 0xcc;
    u8 mpdu_payload[128]{};
    const u32 mpdu_bytes = put_mpdu(
        mpdu_payload, 27, frame24, 27, kRxMpduResStatusCrcOk |
                                           kRxMpduResStatusOverrunOk,
        0);
    offset = put_packet(rb, offset, kReplyRxMpduCmd, kLegacyGroup, 0, 0x80,
                        mpdu_payload, mpdu_bytes);

    u8 frame_qos[32]{};
    make_data_header(frame_qos, 0x88, 0x01, 26);
    frame_qos[26] = 0xde;
    frame_qos[27] = 0xad;
    frame_qos[28] = 0x11;
    frame_qos[29] = 0x22;
    frame_qos[30] = 0x33;
    frame_qos[31] = 0x44;
    const u32 qos_bytes = put_mpdu(
        mpdu_payload, 32, frame_qos, 32, kRxMpduResStatusCrcOk |
                                           kRxMpduResStatusOverrunOk,
        kRxMpduMflg2Pad);
    put_packet(rb, offset, kReplyRxMpduCmd, kLegacyGroup, 0, 0x80, mpdu_payload,
               qos_bytes);

    struct Seen {
        u32 visits = 0;
        u8 code[3]{};
        u8 group[3]{};
        u8 qid[3]{};
        u8 idx[3]{};
        u8 payload_bytes[3]{};
        bool mpdu_ok[3]{};
        u32 frame_bytes[3]{};
        u8 frames[3][64]{};
    } seen{};
    const u32 walked = walk_buffer(rb, nullptr, [&](const Packet& packet) {
        const u32 at = seen.visits;
        seen.code[at] = packet.code;
        seen.group[at] = packet.group;
        seen.qid[at] = packet.qid;
        seen.idx[at] = packet.idx;
        seen.payload_bytes[at] = static_cast<u8>(packet.bytes);
        if (packet.code == kReplyRxMpduCmd) {
            MpduInfo info{};
            info.frame = seen.frames[at];
            info.capacity = sizeof seen.frames[at];
            seen.mpdu_ok[at] = parse_mpdu(packet, info);
            seen.frame_bytes[at] = info.bytes;
        }
        ++seen.visits;
    });
    CHECK_EQ(walked, 3u);
    CHECK_EQ(seen.visits, 3u);
    CHECK_EQ(seen.code[0], kNvmGetInfo);
    CHECK_EQ(seen.group[0], kRegulatoryAndNvmGroup);
    CHECK_EQ(seen.qid[0], static_cast<u8>(0));
    CHECK_EQ(seen.idx[0], static_cast<u8>(4));
    CHECK_EQ(seen.payload_bytes[0], static_cast<u8>(4));
    CHECK_EQ(seen.code[1], kReplyRxMpduCmd);
    CHECK(seen.mpdu_ok[1]);
    CHECK_EQ(seen.frame_bytes[1], 27u);
    CHECK(std::memcmp(seen.frames[1], frame24, 27) == 0);
    CHECK_EQ(seen.code[2], kReplyRxMpduCmd);
    CHECK(seen.mpdu_ok[2]);
    CHECK_EQ(seen.frame_bytes[2], 30u);
    CHECK(std::memcmp(seen.frames[2], frame_qos, 26) == 0);
    const u8 expected_body[4] = {0x11, 0x22, 0x33, 0x44};
    CHECK(std::memcmp(seen.frames[2] + 26, expected_body, 4) == 0);
}

void maps_narrow_group_one_reply() {
    u8 rb[kRbufSize]{};
    const u8 payload[2] = {7, 8};
    put_packet(rb, 0, kAddSta, kLongGroup, 9, 0, payload, 2);
    bool narrow[256]{};
    narrow[9] = true;

    struct Seen {
        u32 visits = 0;
        u8 code = 0;
        u8 group = 0xff;
        u8 idx = 0;
        u8 qid = 0xff;
    } seen{};
    CHECK_EQ(walk_buffer(rb, narrow, [&](const Packet& packet) {
                 seen.code = packet.code;
                 seen.group = packet.group;
                 seen.idx = packet.idx;
                 seen.qid = packet.qid;
                 ++seen.visits;
             }),
             1u);
    CHECK_EQ(seen.visits, 1u);
    CHECK_EQ(seen.code, kAddSta);
    CHECK_EQ(seen.group, kLegacyGroup);
    CHECK_EQ(seen.idx, static_cast<u8>(9));
    CHECK_EQ(seen.qid, static_cast<u8>(0));

    narrow[9] = false;
    u32 count = 0;
    CHECK_EQ(walk_buffer(rb, narrow, [&](const Packet& packet) {
                 CHECK_EQ(packet.group, kLongGroup);
                 ++count;
             }),
             1u);
    CHECK_EQ(count, 1u);
}

void stops_on_bad_packets() {
    const u8 good_payload[4] = {5, 6, 7, 8};
    const u32 after_good = aligned_next(8 + 4);

    u8 overrun[kRbufSize]{};
    put_packet(overrun, 0, kInitCompleteNotif, kLegacyGroup, 1, 0, good_payload, 4);
    put32(overrun + after_good, 4096u);
    overrun[after_good + 4] = kInitCompleteNotif;
    overrun[after_good + 6] = 1;
    u32 seen = 0;
    CHECK_EQ(walk_buffer(overrun, nullptr, [&](const Packet&) { ++seen; }), 1u);
    CHECK_EQ(seen, 1u);

    u8 short_len[kRbufSize]{};
    put_packet(short_len, 0, kInitCompleteNotif, kLegacyGroup, 1, 0, good_payload, 4);
    put32(short_len + after_good, 3u);
    short_len[after_good + 4] = kInitCompleteNotif;
    short_len[after_good + 6] = 1;
    seen = 0;
    CHECK_EQ(walk_buffer(short_len, nullptr, [&](const Packet&) { ++seen; }), 1u);
    CHECK_EQ(seen, 1u);

    u8 invalid[kRbufSize]{};
    put_packet(invalid, 0, kInitCompleteNotif, kLegacyGroup, 1, 0, good_payload, 4);
    put32(invalid + after_good, kFhRscsrFrameInvalid);
    invalid[after_good + 4] = kInitCompleteNotif;
    invalid[after_good + 6] = 1;
    seen = 0;
    CHECK_EQ(walk_buffer(invalid, nullptr, [&](const Packet&) { ++seen; }), 1u);
    CHECK_EQ(seen, 1u);
}

void drops_bad_mpdu() {
    u8 frame[24]{};
    make_data_header(frame, 0x08, 0x01, 24);
    u8 payload[128]{};
    u8 output[64]{};
    const u32 bytes = put_mpdu(payload, 24, frame, 24, kRxMpduResStatusOverrunOk, 0);
    Packet packet{};
    packet.payload = payload;
    packet.bytes = bytes;
    MpduInfo info{};
    info.frame = output;
    info.capacity = sizeof output;
    CHECK(!parse_mpdu(packet, info));

    const u32 bad_bytes =
        put_mpdu(payload, 25, frame, 24, kRxMpduResStatusCrcOk |
                                           kRxMpduResStatusOverrunOk,
                 0);
    packet.bytes = bad_bytes;
    CHECK(!parse_mpdu(packet, info));
}

void computes_signal_and_metadata() {
    u8 frame[24]{};
    make_data_header(frame, 0x08, 0x01, 24);
    u8 payload[128]{};
    u8 output[64]{};
    const u32 bytes = put_mpdu(payload, 24, frame, 24,
                               kRxMpduResStatusCrcOk | kRxMpduResStatusOverrunOk,
                               0, 40, 0, 36, 0x11223344u, 0x55667788u, 1u);
    Packet packet{};
    packet.payload = payload;
    packet.bytes = bytes;
    MpduInfo info{};
    info.frame = output;
    info.capacity = sizeof output;
    CHECK(parse_mpdu(packet, info));
    CHECK_EQ(info.bytes, 24u);
    CHECK_EQ(static_cast<i32>(info.signal_dbm), -40);
    CHECK_EQ(info.channel, static_cast<u8>(36));
    CHECK_EQ(info.gp2, 0x11223344u);
    CHECK_EQ(info.tsf, 0x0000000155667788ull);

    put_mpdu_desc(payload, 24, kRxMpduResStatusCrcOk | kRxMpduResStatusOverrunOk,
                  0, 0, 0, 1, 0, 0, 0);
    CHECK(parse_mpdu(packet, info));
    CHECK_EQ(static_cast<i32>(info.signal_dbm), 0);
}

void parses_tx_resp_bounded() {
    u8 resp[48]{};
    resp[offsetof(tx_resp, frame_count)] = 1;
    put16(resp + offsetof(tx_resp, status) + offsetof(agg_tx_status, status),
          0x0101u);
    put32(resp + 44, 42u);
    u8 status = 0;
    u32 ssn = 0;
    CHECK(parse_tx_resp(resp, sizeof resp, status, ssn));
    CHECK_EQ(status, static_cast<u8>(kTxStatusSuccess));
    CHECK_EQ(ssn, 42u);
    CHECK(!parse_tx_resp(resp, 47, status, ssn));
    resp[offsetof(tx_resp, frame_count)] = 2;
    CHECK(!parse_tx_resp(resp, sizeof resp, status, ssn));
}

void parses_notifications() {
    u8 missed_bytes[20]{};
    put32(missed_bytes + offsetof(missed_beacons_notif,
                                  consec_missed_beacons_since_last_rx),
          7u);
    put32(missed_bytes + offsetof(missed_beacons_notif, consec_missed_beacons), 9u);
    u32 missed = 0;
    CHECK(parse_missed_beacons(missed_bytes, sizeof missed_bytes, missed));
    CHECK_EQ(missed, 7u);
    CHECK(!parse_missed_beacons(missed_bytes, 19, missed));

    u8 session[16]{};
    put32(session + 0, 0x11111111u);
    put32(session + 4, 1u);
    put32(session + 8, 1u);
    put32(session + 12, 0x22222222u);
    session_prot_notif notif{};
    CHECK(parse_session_notif(session, sizeof session, notif));
    CHECK_EQ(notif.mac_id, 0x11111111u);
    CHECK_EQ(notif.status, 1u);
    CHECK_EQ(notif.start, 1u);
    CHECK_EQ(notif.conf_id, 0x22222222u);
    CHECK(!parse_session_notif(session, 15, notif));

    u8 error[20]{};
    put32(error + 0, 2u);
    error[4] = 0x1c;
    put16(error + 6, 9u);
    put32(error + 8, 3u);
    put64(error + 12, 0x0102030405060708ull);
    error_resp parsed_error{};
    CHECK(parse_error_resp(error, sizeof error, parsed_error));
    CHECK_EQ(parsed_error.error_type, 2u);
    CHECK_EQ(parsed_error.cmd_id, static_cast<u8>(0x1c));
    CHECK_EQ(parsed_error.bad_cmd_seq_num, static_cast<u16>(9));
    CHECK_EQ(parsed_error.error_service, 3u);
    CHECK_EQ(parsed_error.timestamp, 0x0102030405060708ull);
    CHECK(!parse_error_resp(error, 19, parsed_error));
    CHECK(parse_init_complete(nullptr, 0));
}

void computes_ring_indexes() {
    rb_status status{};
    status.closed_rb_num = 0x0205;
    CHECK_EQ(closed_rb(status), 5u);
    status.closed_rb_num = 0xffff;
    CHECK_EQ(closed_rb(status), 511u);
    CHECK_EQ(widx_after(0), 504u);
    CHECK_EQ(widx_after(17), 16u);
}

}

int main() {
    walks_three_packets_and_removes_pad();
    maps_narrow_group_one_reply();
    stops_on_bad_packets();
    drops_bad_mpdu();
    computes_signal_and_metadata();
    parses_tx_resp_bounded();
    parses_notifications();
    computes_ring_indexes();
    return check::finish("test_iwx_rx");
}
