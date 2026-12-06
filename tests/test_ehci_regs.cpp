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
#include "ehci_regs.hpp"

using namespace hombre;
using namespace hombre::ehci;

namespace {

void register_layout_matches_the_specification() {
    CHECK_EQ(kUsbCmd, 0x00u);
    CHECK_EQ(kUsbSts, 0x04u);
    CHECK_EQ(kAsyncListAddr, 0x18u);
    CHECK_EQ(kConfigFlag, 0x40u);
    CHECK_EQ(port_offset(0), 0x44u);
    CHECK_EQ(port_offset(3), 0x50u);
    CHECK_EQ(kStsHalted, 0x1000u);
    CHECK_EQ(kStsAsyncRunning, 0x8000u);
    CHECK_EQ(kPortReset, 0x100u);
    CHECK_EQ(kPortPower, 0x1000u);
    CHECK_EQ(kPortOwner, 0x2000u);
    CHECK_EQ(kPortChanges, 0x2Au);
    // Six ports, power control, four companions: an ICH8 function.
    CHECK_EQ(port_count(0x00103316u), 6u);
    CHECK(((0x00103316u & kHcsPortPowerControl) != 0));
}

void the_extended_capability_list_is_walked_from_hccparams() {
    // An ICH8 controller: EECP 0x68, 64-bit addressing.
    CHECK_EQ(eecp_offset(0x00006871u), 0x68u);
    CHECK_EQ(eecp_offset(0x00000000u), 0u);
    // Offsets inside the PCI header are no capability.
    CHECK_EQ(eecp_offset(0x00002000u), 0u);
    CHECK_EQ(next_capability(0x01000001u), 0u);
    CHECK_EQ(next_capability(0x00007001u), 0x70u);
}

void port_writes_leave_change_bits_and_enable_alone() {
    const u32 status = kPortConnected | kPortConnectChange | kPortEnabled | kPortPower |
                       kPortEnableChange | kPortOverCurrentChange;
    const u32 reset = port_write(status, kPortReset, kPortEnabled);
    CHECK_EQ(reset, kPortConnected | kPortPower | kPortReset);
    const u32 owner = port_write(status, kPortOwner, 0);
    CHECK_EQ(owner, kPortConnected | kPortEnabled | kPortPower | kPortOwner);
    CHECK_EQ(port_write(status | kPortReset, 0, kPortReset),
             kPortConnected | kPortEnabled | kPortPower);
}

void a_port_is_reset_unless_it_is_empty_or_low_speed() {
    CHECK_EQ(port_action(0), PortAction::Empty);
    CHECK_EQ(port_action(kPortPower | (kLineK << kPortLineShift)), PortAction::Empty);
    // SE0, J and the undefined state go to a reset; K is low speed.
    CHECK_EQ(port_action(kPortConnected), PortAction::Reset);
    CHECK_EQ(port_action(kPortConnected | (0x2u << kPortLineShift)), PortAction::Reset);
    CHECK_EQ(port_action(kPortConnected | (0x3u << kPortLineShift)), PortAction::Reset);
    CHECK_EQ(port_action(kPortConnected | (kLineK << kPortLineShift)), PortAction::Companion);
}

void an_enabled_port_after_reset_is_high_speed() {
    CHECK_EQ(port_after_reset(kPortConnected | kPortEnabled), PortAfterReset::HighSpeed);
    CHECK_EQ(port_after_reset(kPortConnected), PortAfterReset::Companion);
    CHECK_EQ(port_after_reset(kPortEnabled), PortAfterReset::Gone);
    CHECK_EQ(port_after_reset(0), PortAfterReset::Gone);
    CHECK_EQ(port_after_reset(kPortConnected | kPortReset), PortAfterReset::Stuck);
}

void links_carry_their_type() {
    CHECK_EQ(qh_link(0x12360), 0x12362u);
    CHECK_EQ(qh_link(0x1234F), 0x12342u);
    CHECK_EQ(qtd_link(0x56780), 0x56780u);
    CHECK(link_terminates(kLinkTerminate));
    CHECK(!link_terminates(qh_link(0x1000)));
}

void queue_head_characteristics_pack_their_fields() {
    const u32 ep0 = qh_characteristics(0, 0, 64, true, false);
    CHECK_EQ(ep0, 0x40406000u);
    const u32 head = qh_characteristics(0, 0, 64, true, true);
    CHECK_EQ(head, 0x4040E000u);
    const u32 bulk = qh_characteristics(5, 2, 512, false, false);
    CHECK_EQ(bulk, 0x42002205u);
    CHECK_EQ(qh_address(bulk), 5u);
    CHECK_EQ(qh_with_address(ep0, 7), 0x40406007u);
    CHECK_EQ(qh_with_address(qh_with_address(ep0, 127), 1), 0x40406001u);
    CHECK_EQ(kQhMultOne, 0x40000000u);
}

void an_idle_overlay_keeps_only_toggle_and_ping() {
    CHECK_EQ(idle_overlay_token(0x80008D41u), 0x80000001u);
    CHECK_EQ(idle_overlay_token(kQtdActive | kQtdHalted), 0u);
}

void a_chain_is_busy_until_its_last_qtd_retires() {
    const u32 lengths[] = {16384, 16384, 1024};
    u32 tokens[] = {make_qtd_token(Pid::In, 16384, false), make_qtd_token(Pid::In, 16384, false),
                    make_qtd_token(Pid::In, 1024, false)};
    ChainStatus status = chain_status(tokens, lengths, 3, true);
    CHECK_EQ(status.state, ChainState::Busy);
    CHECK_EQ(status.stop, 0u);
    CHECK_EQ(status.bytes, 0u);

    tokens[0] = 0;
    status = chain_status(tokens, lengths, 3, true);
    CHECK_EQ(status.state, ChainState::Busy);
    CHECK_EQ(status.stop, 1u);
    CHECK_EQ(status.bytes, 16384u);

    tokens[1] = 0;
    tokens[2] = 0;
    status = chain_status(tokens, lengths, 3, true);
    CHECK_EQ(status.state, ChainState::Done);
    CHECK_EQ(status.stop, 2u);
    CHECK_EQ(status.bytes, 33792u);
}

void a_short_packet_ends_a_bulk_chain() {
    const u32 lengths[] = {16384, 16384};
    // 13 bytes came of the first qTD; the second never runs.
    const u32 tokens[] = {(16384u - 13u) << kQtdTotalBytesShift,
                          make_qtd_token(Pid::In, 16384, false)};
    const ChainStatus status = chain_status(tokens, lengths, 2, true);
    CHECK_EQ(status.state, ChainState::Done);
    CHECK_EQ(status.stop, 0u);
    CHECK_EQ(status.bytes, 13u);
}

void a_short_data_stage_still_waits_for_the_status_stage() {
    const u32 lengths[] = {8, 64, 0};
    u32 tokens[] = {0, 46u << kQtdTotalBytesShift, make_qtd_token(Pid::Out, 0, true)};
    ChainStatus status = chain_status(tokens, lengths, 3, false);
    CHECK_EQ(status.state, ChainState::Busy);
    CHECK_EQ(status.stop, 2u);
    tokens[2] = kQtdDataToggle;
    status = chain_status(tokens, lengths, 3, false);
    CHECK_EQ(status.state, ChainState::Done);
    // The setup bytes count too; the caller takes the data stage's part.
    CHECK_EQ(status.bytes, 8u + 18u);
}

void a_halt_stops_the_walk_and_tells_stall_from_error() {
    const u32 lengths[] = {512, 512};
    const u32 stall = kQtdHalted | (512u << kQtdTotalBytesShift);
    const u32 tokens[] = {stall, make_qtd_token(Pid::In, 512, true)};
    ChainStatus status = chain_status(tokens, lengths, 2, true);
    CHECK_EQ(status.state, ChainState::Halted);
    CHECK_EQ(status.stop, 0u);
    CHECK_EQ(status.bytes, 0u);
    CHECK_EQ(status.token, stall);
    CHECK(halt_is_stall(stall));
    CHECK(!halt_is_stall(kQtdHalted | kQtdTransactionError));
    CHECK(!halt_is_stall(kQtdHalted | kQtdBabble));
    CHECK(!halt_is_stall(kQtdHalted | kQtdDataBufferError));
    CHECK(!halt_is_stall(0));

    // A count the controller left above the length counts as nothing.
    const u32 odd[] = {kQtdHalted | (600u << kQtdTotalBytesShift), 0};
    status = chain_status(odd, lengths, 2, true);
    CHECK_EQ(status.bytes, 0u);
}

void buffer_pointers_follow_the_pages() {
    Qtd qtd{};
    fill_qtd_buffers(qtd, 0x12345678u);
    CHECK_EQ(qtd.buffer[0], 0x12345678u);
    CHECK_EQ(qtd.buffer[1], 0x12346000u);
    CHECK_EQ(qtd.buffer[4], 0x12349000u);
}

}

int main() {
    register_layout_matches_the_specification();
    the_extended_capability_list_is_walked_from_hccparams();
    port_writes_leave_change_bits_and_enable_alone();
    a_port_is_reset_unless_it_is_empty_or_low_speed();
    an_enabled_port_after_reset_is_high_speed();
    links_carry_their_type();
    queue_head_characteristics_pack_their_fields();
    an_idle_overlay_keeps_only_toggle_and_ping();
    a_chain_is_busy_until_its_last_qtd_retires();
    a_short_packet_ends_a_bulk_chain();
    a_short_data_stage_still_waits_for_the_status_stage();
    a_halt_stops_the_walk_and_tells_stall_from_error();
    buffer_pointers_follow_the_pages();
    return check::finish("test_ehci_regs");
}
