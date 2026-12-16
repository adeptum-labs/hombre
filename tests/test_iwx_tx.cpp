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
#include "net/iwx_dma.hpp"
#include "net/iwx_tx.hpp"

#include <cstring>

using namespace hombre;
using namespace hombre::net::iwx;

namespace {

constexpr u8 kUnicast[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
constexpr u8 kOwn[6] = {0x02, 0x00, 0x00, 0x12, 0x34, 0x56};
constexpr u8 kMulticast[6] = {0x01, 0x00, 0x5e, 0x00, 0x00, 0x01};
constexpr u64 kSlotPhys = 0x1000;
constexpr u64 kPayloadPhys = 0x2000;
constexpr u8 kQid = kDqaMgmtQueue;
constexpr u8 kIdx = 3;

constexpr u16 u16v(u32 value) {
    return static_cast<u16>(value);
}

bool run_build(const u8* frame, u32 bytes, u8 basic, bool five, u8* slot,
               u8* payload, tfh_tfd& tfd, u16& bc) {
    return build_tx(frame, bytes, kQid, kIdx, basic, five, slot, kSlotPhys,
                    payload, kPayloadPhys, tfd, bc);
}

tx_cmd_gen2 read_tx(const u8* slot) {
    tx_cmd_gen2 tx{};
    std::memcpy(&tx, slot + sizeof(cmd_header), sizeof tx);
    return tx;
}

void make_auth_frame(u8* frame, u32& bytes) {
    std::memset(frame, 0, 64);
    frame[0] = 0xb0;
    std::memcpy(frame + 4, kUnicast, 6);
    std::memcpy(frame + 10, kOwn, 6);
    std::memcpy(frame + 16, kUnicast, 6);
    for (u32 i = 0; i < 6; ++i) {
        frame[24 + i] = static_cast<u8>(0x10 + i);
    }
    bytes = 30;
}

void builds_auth_on_2_4ghz() {
    u8 frame[64]{};
    u32 bytes = 0;
    make_auth_frame(frame, bytes);
    u8 slot[sizeof(device_cmd)]{};
    u8 payload[kTxPayloadBytes]{};
    tfh_tfd tfd{};
    u16 bc = 0;
    CHECK(run_build(frame, bytes, 2, false, slot, payload, tfd, bc));
    CHECK_EQ(slot[0], kTxCmd);
    CHECK_EQ(slot[1], static_cast<u8>(0));
    CHECK_EQ(slot[2], kIdx);
    CHECK_EQ(slot[3], kQid);
    const tx_cmd_gen2 tx = read_tx(slot);
    CHECK_EQ(tx.len, u16v(bytes));
    CHECK_EQ(tx.flags, kTxFlagsEncryptDis | kTxFlagsCmdRate);
    CHECK_EQ(tx.rate_n_flags, kRateMcsAntAMsk | kRateMcsCckMsk);
    CHECK_EQ(tx.offload_assist, u16v(tx_cmd_offld_mh_size(12)));
    CHECK_EQ(tx.rate_n_flags, 0x4000u);
    CHECK_EQ(static_cast<u32>(payload[0]), 0x10u);
    CHECK_EQ(static_cast<u32>(payload[5]), 0x15u);
}

void builds_auth_on_5ghz() {
    u8 frame[64]{};
    u32 bytes = 0;
    make_auth_frame(frame, bytes);
    u8 slot[sizeof(device_cmd)]{};
    u8 payload[kTxPayloadBytes]{};
    tfh_tfd tfd{};
    u16 bc = 0;
    CHECK(run_build(frame, bytes, 12, true, slot, payload, tfd, bc));
    const tx_cmd_gen2 tx = read_tx(slot);
    CHECK_EQ(tx.flags, kTxFlagsEncryptDis | kTxFlagsCmdRate);
    CHECK_EQ(tx.rate_n_flags, kRateMcsAntAMsk | kRateMcsLegacyOfdmMsk);
    CHECK_EQ(tx.rate_n_flags, 0x4100u);
}

void distinguishes_unicast_and_multicast_data() {
    const u8 body[8] = {0xaa, 0xaa, 0x03, 0x00, 0x00, 0x00, 0x08, 0x00};
    u8 frame[40]{};
    frame[0] = 0x08;
    frame[1] = 0x01;
    std::memcpy(frame + 4, kUnicast, 6);
    std::memcpy(frame + 10, kOwn, 6);
    std::memcpy(frame + 16, kUnicast, 6);
    std::memcpy(frame + 24, body, sizeof body);
    u8 slot[sizeof(device_cmd)]{};
    u8 payload[kTxPayloadBytes]{};
    tfh_tfd tfd{};
    u16 bc = 0;
    CHECK(run_build(frame, 32, 2, false, slot, payload, tfd, bc));
    tx_cmd_gen2 tx = read_tx(slot);
    CHECK_EQ(tx.flags, kTxFlagsEncryptDis);
    CHECK_EQ(tx.rate_n_flags, 0u);

    std::memcpy(frame + 4, kMulticast, 6);
    CHECK(run_build(frame, 32, 2, false, slot, payload, tfd, bc));
    tx = read_tx(slot);
    CHECK_EQ(tx.flags, kTxFlagsEncryptDis | kTxFlagsCmdRate);
    CHECK_EQ(tx.rate_n_flags, kRateMcsAntAMsk | kRateMcsCckMsk);
    CHECK_EQ(tx.rate_n_flags, 0x4000u);
}

void marks_eapol_high_priority() {
    const u8 body[10] = {0xaa, 0xaa, 0x03, 0x00, 0x00, 0x00, 0x88, 0x8e, 0x01, 0x02};
    u8 frame[40]{};
    frame[0] = 0x08;
    frame[1] = 0x01;
    std::memcpy(frame + 4, kUnicast, 6);
    std::memcpy(frame + 10, kOwn, 6);
    std::memcpy(frame + 16, kUnicast, 6);
    std::memcpy(frame + 24, body, sizeof body);
    CHECK(is_eapol(frame, 34));
    CHECK(!is_eapol(frame, 31));
    u8 slot[sizeof(device_cmd)]{};
    u8 payload[kTxPayloadBytes]{};
    tfh_tfd tfd{};
    u16 bc = 0;
    CHECK(run_build(frame, 34, 2, false, slot, payload, tfd, bc));
    const tx_cmd_gen2 tx = read_tx(slot);
    CHECK_EQ(tx.flags, kTxFlagsEncryptDis | kTxFlagsHighPri);
    CHECK_EQ(tx.rate_n_flags, 0u);
}

void builds_qos_data_tbs() {
    const u8 body[10] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    u8 frame[40]{};
    frame[0] = 0x88;
    frame[1] = 0x01;
    std::memcpy(frame + 4, kUnicast, 6);
    std::memcpy(frame + 10, kOwn, 6);
    std::memcpy(frame + 16, kUnicast, 6);
    frame[24] = 0x00;
    frame[25] = 0x07;
    std::memcpy(frame + 26, body, sizeof body);
    const u32 bytes = 36;
    u8 slot[sizeof(device_cmd)]{};
    u8 payload[kTxPayloadBytes]{};
    tfh_tfd tfd{};
    u16 bc = 0;
    CHECK(run_build(frame, bytes, 2, false, slot, payload, tfd, bc));
    const tx_cmd_gen2 tx = read_tx(slot);
    CHECK_EQ(tx.offload_assist,
             u16v(tx_cmd_offld_mh_size(13) | kTxCmdOffldPad));
    CHECK_EQ(tx.flags, kTxFlagsEncryptDis);
    CHECK_EQ(slot[24 + 26], static_cast<u8>(0));
    CHECK_EQ(slot[24 + 27], static_cast<u8>(0));
    CHECK(std::memcmp(slot + 24, frame, 26) == 0);
    CHECK(std::memcmp(payload, body, sizeof body) == 0);
    CHECK_EQ(tfd.num_tbs, u16v(3));
    CHECK_EQ(tfd.tbs[0].tb_len, u16v(kFirstTbSize));
    CHECK_EQ(tfd.tbs[0].addr, kSlotPhys);
    CHECK_EQ(tfd.tbs[1].tb_len, u16v(4 + 20 + 26 + 2 - 20));
    CHECK_EQ(tfd.tbs[1].addr, kSlotPhys + 20);
    CHECK_EQ(tfd.tbs[2].tb_len, u16v(10));
    CHECK_EQ(tfd.tbs[2].addr, kPayloadPhys);
    CHECK_EQ(bc, u16v((bytes + 3) / 4));
    CHECK_EQ(static_cast<u32>(bc & 0xf000u), 0u);
}

void checks_header_lengths() {
    u8 frame[40]{};
    frame[0] = 0x08;
    frame[1] = 0x01;
    CHECK_EQ(header_length(frame, 24), 24u);
    CHECK_EQ(header_length(frame, 23), 0u);
    frame[0] = 0x88;
    CHECK_EQ(header_length(frame, 26), 26u);
    CHECK_EQ(header_length(frame, 25), 0u);
    frame[0] = 0x08;
    frame[1] = 0x03;
    CHECK_EQ(header_length(frame, 30), 30u);
    CHECK_EQ(header_length(frame, 29), 0u);
    frame[0] = 0x88;
    frame[1] = 0x03;
    CHECK_EQ(header_length(frame, 32), 32u);
    CHECK_EQ(header_length(frame, 31), 0u);
}

void refuses_bad_frames() {
    u8 large[2401]{};
    large[0] = 0x08;
    large[1] = 0x01;
    std::memcpy(large + 4, kUnicast, 6);
    u8 slot[sizeof(device_cmd)]{};
    u8 payload[kTxPayloadBytes]{};
    tfh_tfd tfd{};
    u16 bc = 0;
    CHECK(!run_build(large, 2401, 2, false, slot, payload, tfd, bc));
    u8 small[10]{};
    small[0] = 0xb0;
    CHECK(!run_build(small, 10, 2, false, slot, payload, tfd, bc));
}

}

int main() {
    builds_auth_on_2_4ghz();
    builds_auth_on_5ghz();
    distinguishes_unicast_and_multicast_data();
    marks_eapol_high_priority();
    builds_qos_data_tbs();
    checks_header_lengths();
    refuses_bad_frames();
    return check::finish("test_iwx_tx");
}
