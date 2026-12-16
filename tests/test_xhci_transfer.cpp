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
#include "xhci_transfer.hpp"

#include <vector>

using namespace hombre;
using namespace hombre::xhci;

namespace {

u32 td_size_of(const Trb& trb) {
    return (trb.status >> 17) & 0x1Fu;
}

void a_buffer_inside_one_64k_window_is_one_trb() {
    Trb td[kMaxTdTrbs] = {};
    const u32 count = build_bulk_td(0x12340200, 4096, 512, true, td, kMaxTdTrbs);
    CHECK_EQ(count, 1u);
    CHECK_EQ(td[0].parameter, 0x12340200u);
    CHECK_EQ(trb_length(td[0]), 4096u);
    CHECK_EQ(td_size_of(td[0]), 0u);
    CHECK_EQ(trb_type(td[0].control), kTrbNormal);
    CHECK(td[0].control & kTrbIoc);
    CHECK(td[0].control & kTrbIsp);
    CHECK(!(td[0].control & kTrbChain));
}

void an_out_transfer_asks_for_no_short_packet_event() {
    Trb td[kMaxTdTrbs] = {};
    CHECK_EQ(build_bulk_td(0x1000, 31, 512, false, td, kMaxTdTrbs), 1u);
    CHECK(!(td[0].control & kTrbIsp));
    CHECK_EQ(trb_length(td[0]), 31u);
}

void a_buffer_across_a_64k_boundary_is_cut_there() {
    Trb td[kMaxTdTrbs] = {};
    // 0x1000 bytes below the boundary, 0x3000 above it.
    const u32 count = build_bulk_td(0x2000F000, 0x4000, 512, true, td, kMaxTdTrbs);
    CHECK_EQ(count, 2u);
    CHECK_EQ(td[0].parameter, 0x2000F000u);
    CHECK_EQ(trb_length(td[0]), 0x1000u);
    CHECK_EQ(td[1].parameter, 0x20010000u);
    CHECK_EQ(trb_length(td[1]), 0x3000u);
    CHECK(td[0].control & kTrbChain);
    CHECK(!(td[0].control & kTrbIoc));
    CHECK(td[1].control & kTrbIoc);
    CHECK(!(td[1].control & kTrbChain));
    // 32 packets in all, 8 of them in the first TRB.
    CHECK_EQ(td_size_of(td[0]), 24u);
    CHECK_EQ(td_size_of(td[1]), 0u);
}

void no_trb_crosses_a_boundary_for_any_placement() {
    for (u64 start = 0x30000000 - 0x200; start < 0x30000000 + 0x200; start += 0x40) {
        for (u32 length : {1u, 511u, 4096u, 0x10000u, 0x10001u, 0x30000u}) {
            Trb td[kMaxTdTrbs] = {};
            const u32 count = build_bulk_td(start, length, 512, true, td, kMaxTdTrbs);
            CHECK(count >= 1);
            u64 at = start;
            u32 total = 0;
            for (u32 i = 0; i < count; ++i) {
                CHECK_EQ(td[i].parameter, at);
                const u32 piece = trb_length(td[i]);
                CHECK(piece <= 0x10000u);
                if (piece != 0) {
                    CHECK_EQ(at / 0x10000, (at + piece - 1) / 0x10000);
                }
                at += piece;
                total += piece;
            }
            CHECK_EQ(total, length);
        }
    }
}

void a_whole_64k_trb_starts_on_a_boundary() {
    Trb td[kMaxTdTrbs] = {};
    CHECK_EQ(build_bulk_td(0x40000, 0x20000, 512, false, td, kMaxTdTrbs), 2u);
    CHECK_EQ(trb_length(td[0]), 0x10000u);
    CHECK_EQ(trb_length(td[1]), 0x10000u);
    CHECK_EQ(td_size_of(td[0]), 31u);
}

void too_many_trbs_is_refused() {
    Trb td[2] = {};
    CHECK_EQ(build_bulk_td(0xF000, 0x20000, 512, true, td, 2), 0u);
    CHECK_EQ(build_bulk_td(0xF000, 0x20000, 512, true, nullptr, 2), 0u);
}

void a_zero_length_transfer_is_one_empty_trb() {
    Trb td[kMaxTdTrbs] = {};
    CHECK_EQ(build_bulk_td(0x5000, 0, 512, false, td, kMaxTdTrbs), 1u);
    CHECK_EQ(trb_length(td[0]), 0u);
    CHECK(td[0].control & kTrbIoc);
}

void td_size_counts_the_packets_still_to_come() {
    CHECK_EQ(td_size(0, 1024, 4096, 512, false), 6u);
    CHECK_EQ(td_size(0, 1000, 4096, 512, false), 7u);
    CHECK_EQ(td_size(0, 512, 1u << 20, 512, false), 31u);
    CHECK_EQ(td_size(0, 512, 1024, 512, true), 0u);
    CHECK_EQ(td_size(0, 512, 1024, 0, false), 0u);
}

void bytes_done_follow_the_trb_the_event_names() {
    Trb td[kMaxTdTrbs] = {};
    const u32 count = build_bulk_td(0x2000F000, 0x4000, 512, true, td, kMaxTdTrbs);
    CHECK_EQ(td_bytes_done(td, count, 1, 0), 0x4000u);
    CHECK_EQ(td_bytes_done(td, count, 1, 0x100), 0x3F00u);
    CHECK_EQ(td_bytes_done(td, count, 0, 0x800), 0x800u);
    CHECK_EQ(td_bytes_done(td, count, 0, 0x2000), 0u);
}

void endpoint_dci_of_addresses() {
    CHECK_EQ(endpoint_dci(0x00), 1u);
    CHECK_EQ(endpoint_dci(0x80), 1u);
    CHECK_EQ(endpoint_dci(0x01), 2u);
    CHECK_EQ(endpoint_dci(0x81), 3u);
    CHECK_EQ(endpoint_dci(0x02), 4u);
    CHECK_EQ(endpoint_dci(0x8F), 31u);
}

void bulk_max_packet_falls_back_to_the_speed() {
    CHECK_EQ(bulk_max_packet(0x0200, 3), 512u);
    CHECK_EQ(bulk_max_packet(0x0040, 2), 64u);
    CHECK_EQ(bulk_max_packet(0x1840, 2), 64u);
    CHECK_EQ(bulk_max_packet(0, 4), 1024u);
    CHECK_EQ(bulk_max_packet(0, 3), 512u);
    CHECK_EQ(bulk_max_packet(0, 1), 64u);
}

void a_bulk_endpoint_context() {
    u32 ep[5] = {};
    EndpointConfig config;
    config.type = kEndpointTypeBulkIn;
    config.max_packet = 1024;
    config.max_burst = 15;
    config.dequeue = 0x1'2345'6000ull;
    config.average_trb = 3072;
    fill_endpoint_context(ep, config);
    CHECK_EQ(ep[0], 0u);
    CHECK_EQ((ep[1] >> 1) & 3u, 3u);
    CHECK_EQ((ep[1] >> 3) & 7u, 6u);
    CHECK_EQ((ep[1] >> 8) & 0xFFu, 15u);
    CHECK_EQ(ep[1] >> 16, 1024u);
    CHECK_EQ(ep[2], 0x23456001u);
    CHECK_EQ(ep[3], 1u);
    CHECK_EQ(ep[4], 3072u);
}

void an_interrupt_endpoint_context_keeps_the_old_layout() {
    // As the boot keyboard's endpoint was always built.
    u32 ep[5] = {};
    EndpointConfig config;
    config.type = kEndpointTypeInterruptIn;
    config.max_packet = 8;
    config.interval = 6;
    config.dequeue = 0x7000;
    config.average_trb = 8;
    config.max_esit = 8;
    fill_endpoint_context(ep, config);
    CHECK_EQ(ep[0], 6u << 16);
    CHECK_EQ(ep[1], (3u << 1) | (7u << 3) | (8u << 16));
    CHECK_EQ(ep[2], 0x7001u);
    CHECK_EQ(ep[3], 0u);
    CHECK_EQ(ep[4], 8u | (8u << 16));
}

void a_slot_context_and_input_offsets() {
    u32 slot[3] = {};
    DeviceRoute route{};
    route.root_port = 7;
    fill_slot_context(slot, route, 3, 5);
    CHECK_EQ(slot[0], (3u << 20) | (5u << 27));
    CHECK_EQ(slot[1], 7u << 16);
    CHECK_EQ(slot[2], 0u);
    CHECK_EQ(input_context_offset(0, 32), 32u);
    CHECK_EQ(input_context_offset(3, 64), 256u);
}

void root_port_device_has_no_route() {
    u32 slot[3] = {};
    DeviceRoute route{};
    route.root_port = 3;
    fill_slot_context(slot, route, 3, 4);
    CHECK_EQ(slot[0], (3u << 20) | (4u << 27));
    CHECK_EQ(slot[1], 3u << 16);
    CHECK_EQ(slot[2], 0u);
}

void route_below_a_root_hub_port() {
    DeviceRoute hub{};
    hub.root_port = 1;
    const DeviceRoute child = route_below(hub, 4, 1, 3);
    CHECK_EQ(child.route, 3u);
    CHECK_EQ(child.depth, 1);
    CHECK_EQ(child.root_port, 1);
}

void route_two_tiers_down() {
    DeviceRoute hub{};
    hub.root_port = 1;
    const DeviceRoute first = route_below(hub, 4, 1, 3);
    const DeviceRoute second = route_below(first, 5, 1, 4);
    CHECK_EQ(second.route, 0x43u);
    CHECK_EQ(second.depth, 2);
    CHECK_EQ(second.root_port, 1);
}

void port_above_15_is_clamped() {
    DeviceRoute hub{};
    hub.root_port = 2;
    const DeviceRoute child = route_below(hub, 1, 1, 20);
    CHECK_EQ(child.route, 15u);
    CHECK_EQ(child.depth, 1);
}

void low_speed_behind_high_speed_hub_names_the_tt() {
    DeviceRoute hub{};
    hub.root_port = 1;
    const DeviceRoute child = route_below(hub, 5, 3, 2);
    CHECK_EQ(child.tt_slot, 5);
    CHECK_EQ(child.tt_port, 2);
    u32 slot[3] = {};
    fill_slot_context(slot, child, 2, 1);
    CHECK_EQ(slot[2], (2u << 8) | 5u);
}

void full_speed_behind_full_speed_hub_has_no_tt() {
    DeviceRoute hub{};
    hub.root_port = 1;
    const DeviceRoute child = route_below(hub, 5, 1, 2);
    CHECK_EQ(child.tt_slot, 0);
    CHECK_EQ(child.tt_port, 0);
    u32 slot[3] = {};
    fill_slot_context(slot, child, 1, 1);
    CHECK_EQ(slot[2], 0u);
}

void tt_is_inherited_below_a_full_speed_hub() {
    DeviceRoute hub{};
    hub.root_port = 1;
    const DeviceRoute full_speed_hub = route_below(hub, 5, 3, 2);
    const DeviceRoute device = route_below(full_speed_hub, 9, 1, 4);
    CHECK_EQ(device.tt_slot, 5);
    CHECK_EQ(device.tt_port, 2);
    u32 slot[3] = {};
    fill_slot_context(slot, device, 2, 1);
    CHECK_EQ(slot[2], (2u << 8) | 5u);
}

void hub_fields_set_hub_bit_ports_and_think_time() {
    u32 slot[3] = {};
    fill_hub_fields(slot, 8, 1);
    CHECK((slot[0] & (1u << 26)) != 0);
    CHECK_EQ(slot[1], 8u << 24);
    CHECK_EQ(slot[2], 1u << 16);
}

void routes_match_and_nest() {
    DeviceRoute root{};
    root.root_port = 1;
    const DeviceRoute hub = route_below(root, 5, 3, 2);
    const DeviceRoute child = route_below(hub, 6, 1, 3);
    CHECK(route_same(root, root));
    CHECK(!route_same(root, hub));
    CHECK(route_under(root, root));
    CHECK(route_under(hub, root));
    CHECK(route_under(child, root));
    CHECK(route_under(child, hub));
    CHECK(!route_under(hub, child));
    DeviceRoute other{};
    other.root_port = 2;
    CHECK(!route_under(child, other));
}

Trb transfer_event(u64 trb, u32 code, u32 residue, u8 slot, u8 dci) {
    return Trb{trb, (code << 24) | residue,
               (kTrbTransferEvent << kTrbTypeShift) | (static_cast<u32>(slot) << 24) |
                   (static_cast<u32>(dci) << 16)};
}

struct Table {
    std::vector<CompletionTable::Entry> memory;
    CompletionTable table;

    explicit Table(u32 slots) : memory(CompletionTable::bytes_for(slots) / sizeof(CompletionTable::Entry)) {
        table.init(memory.data(), slots);
    }
};

constexpr u64 kRing = 0x80000;
constexpr u32 kRingTrbs = 256;

u64 trb_at(u32 index) {
    return kRing + index * sizeof(Trb);
}

void the_last_trb_ends_the_td() {
    Table t(8);
    TransferCompletion done;
    CHECK(t.table.arm(2, 3, kRing, kRingTrbs, 10, 2, true));
    CHECK(!t.table.take(2, 3, done));
    CHECK(t.table.record(transfer_event(trb_at(11), kCompletionSuccess, 0, 2, 3)));
    CHECK(t.table.take(2, 3, done));
    CHECK_EQ(done.code, kCompletionSuccess);
    CHECK_EQ(done.offset, 1u);
    CHECK_EQ(done.residue, 0u);
    // Taken once only.
    CHECK(!t.table.take(2, 3, done));
}

void other_endpoints_and_idle_entries_are_left_alone() {
    Table t(8);
    TransferCompletion done;
    CHECK(!t.table.record(transfer_event(trb_at(0), kCompletionSuccess, 0, 2, 3)));
    CHECK(t.table.arm(2, 3, kRing, kRingTrbs, 0, 1, true));
    CHECK(!t.table.record(transfer_event(trb_at(0), kCompletionSuccess, 0, 2, 2)));
    CHECK(!t.table.record(transfer_event(trb_at(0), kCompletionSuccess, 0, 3, 3)));
    CHECK(!t.table.record(transfer_event(trb_at(0), kCompletionSuccess, 0, 9, 3)));
    CHECK(!t.table.record(transfer_event(trb_at(0), kCompletionSuccess, 0, 0, 3)));
    CHECK(!t.table.take(2, 3, done));
    t.table.disarm(2, 3);
    CHECK(!t.table.record(transfer_event(trb_at(0), kCompletionSuccess, 0, 2, 3)));
    CHECK(!t.table.take(2, 3, done));
}

void an_event_outside_the_td_is_ignored() {
    Table t(4);
    TransferCompletion done;
    CHECK(t.table.arm(1, 4, kRing, kRingTrbs, 20, 2, true));
    // The second event of the TD before, for its last TRB.
    CHECK(!t.table.record(transfer_event(trb_at(19), kCompletionShortPacket, 0, 1, 4)));
    CHECK(!t.table.record(transfer_event(trb_at(22), kCompletionSuccess, 0, 1, 4)));
    CHECK(!t.table.record(transfer_event(trb_at(20) + 4, kCompletionSuccess, 0, 1, 4)));
    CHECK(!t.table.record(transfer_event(kRing - 16, kCompletionSuccess, 0, 1, 4)));
    CHECK(!t.table.record(transfer_event(trb_at(kRingTrbs - 1), kCompletionSuccess, 0, 1, 4)));
    CHECK(!t.table.take(1, 4, done));
}

void a_short_packet_mid_td_ends_a_bulk_td() {
    Table t(4);
    TransferCompletion done;
    CHECK(t.table.arm(1, 3, kRing, kRingTrbs, 5, 3, true));
    CHECK(t.table.record(transfer_event(trb_at(6), kCompletionShortPacket, 100, 1, 3)));
    CHECK(t.table.take(1, 3, done));
    CHECK_EQ(done.code, kCompletionShortPacket);
    CHECK_EQ(done.offset, 1u);
    CHECK_EQ(done.residue, 100u);
    // A second event for the last TRB finds the entry idle.
    CHECK(!t.table.record(transfer_event(trb_at(7), kCompletionShortPacket, 0, 1, 3)));
}

void a_short_data_stage_waits_for_the_status_stage() {
    Table t(4);
    TransferCompletion done;
    CHECK(t.table.arm(1, 1, kRing, kRingTrbs, 0, 3, false));
    CHECK(t.table.record(transfer_event(trb_at(1), kCompletionShortPacket, 10, 1, 1)));
    CHECK(!t.table.take(1, 1, done));
    CHECK(t.table.record(transfer_event(trb_at(2), kCompletionSuccess, 0, 1, 1)));
    CHECK(t.table.take(1, 1, done));
    CHECK_EQ(done.code, kCompletionShortPacket);
    CHECK_EQ(done.offset, 1u);
    CHECK_EQ(done.residue, 10u);
}

void an_error_mid_td_ends_it() {
    Table t(4);
    TransferCompletion done;
    CHECK(t.table.arm(1, 2, kRing, kRingTrbs, 0, 3, false));
    CHECK(t.table.record(transfer_event(trb_at(0), kCompletionStall, 0, 1, 2)));
    CHECK(t.table.take(1, 2, done));
    CHECK_EQ(done.code, kCompletionStall);
    CHECK_EQ(done.offset, 0u);
}

void a_success_mid_td_is_not_the_end() {
    Table t(4);
    TransferCompletion done;
    CHECK(t.table.arm(1, 2, kRing, kRingTrbs, 0, 2, true));
    CHECK(t.table.record(transfer_event(trb_at(0), kCompletionSuccess, 0, 1, 2)));
    CHECK(!t.table.take(1, 2, done));
}

void a_td_across_the_link_trb_is_followed_through_the_wrap() {
    Table t(4);
    TransferCompletion done;
    // TRBs 253 and 254, then 0 after the Link TRB at 255.
    CHECK(t.table.arm(4, 5, kRing, kRingTrbs, 253, 3, true));
    CHECK(t.table.record(transfer_event(trb_at(254), kCompletionSuccess, 0, 4, 5)));
    CHECK(!t.table.take(4, 5, done));
    CHECK(!t.table.record(transfer_event(trb_at(1), kCompletionSuccess, 0, 4, 5)));
    CHECK(t.table.record(transfer_event(trb_at(0), kCompletionSuccess, 0, 4, 5)));
    CHECK(t.table.take(4, 5, done));
    CHECK_EQ(done.offset, 2u);
}

void arming_checks_its_arguments() {
    Table t(4);
    CHECK(!t.table.arm(0, 2, kRing, kRingTrbs, 0, 1, true));
    CHECK(!t.table.arm(5, 2, kRing, kRingTrbs, 0, 1, true));
    CHECK(!t.table.arm(1, 0, kRing, kRingTrbs, 0, 1, true));
    CHECK(!t.table.arm(1, 32, kRing, kRingTrbs, 0, 1, true));
    CHECK(!t.table.arm(1, 2, kRing, kRingTrbs, 0, 0, true));
    CHECK(!t.table.arm(1, 2, kRing, kRingTrbs, 255, 1, true));
    CHECK(!t.table.arm(1, 2, kRing, kRingTrbs, 0, 256, true));
    CHECK(t.table.arm(4, 31, kRing, kRingTrbs, 254, 255, true));
}

void a_chained_trb_before_the_wrap_chains_the_link_trb() {
    Trb ring[4] = {};
    ProducerRing producer;
    producer.init(ring, 4, 0x9000);
    CHECK(producer.push(make_normal(0x1000, 8)));
    CHECK(producer.push(make_normal(0x2000, 8)));
    Trb chained = make_normal(0x3000, 8);
    chained.control = (chained.control & ~kTrbIoc) | kTrbChain;
    CHECK(producer.push(chained));
    CHECK_EQ(trb_type(ring[3].control), kTrbLink);
    CHECK(ring[3].control & kTrbChain);
    CHECK(ring[3].control & kTrbToggleCycle);
    producer.push(make_normal(0x4000, 8));
    producer.push(make_normal(0x5000, 8));
    producer.push(make_normal(0x6000, 8));
    CHECK(!(ring[3].control & kTrbChain));
    CHECK_EQ(producer.physical_of(2), 0x9020u);
    CHECK_EQ(producer.trb_count(), 4u);
    CHECK_EQ(producer.base_physical(), 0x9000u);
}

void the_new_command_trbs() {
    const Trb disable = make_disable_slot(9);
    CHECK_EQ(trb_type(disable.control), 10u);
    CHECK_EQ(disable.control >> 24, 9u);
    const Trb stop = make_stop_endpoint(3, 5);
    CHECK_EQ(trb_type(stop.control), 15u);
    CHECK_EQ(stop.control >> 24, 3u);
    CHECK_EQ((stop.control >> 16) & 0x1Fu, 5u);
}

}

int main() {
    a_buffer_inside_one_64k_window_is_one_trb();
    an_out_transfer_asks_for_no_short_packet_event();
    a_buffer_across_a_64k_boundary_is_cut_there();
    no_trb_crosses_a_boundary_for_any_placement();
    a_whole_64k_trb_starts_on_a_boundary();
    too_many_trbs_is_refused();
    a_zero_length_transfer_is_one_empty_trb();
    td_size_counts_the_packets_still_to_come();
    bytes_done_follow_the_trb_the_event_names();
    endpoint_dci_of_addresses();
    bulk_max_packet_falls_back_to_the_speed();
    a_bulk_endpoint_context();
    an_interrupt_endpoint_context_keeps_the_old_layout();
    a_slot_context_and_input_offsets();
    root_port_device_has_no_route();
    route_below_a_root_hub_port();
    route_two_tiers_down();
    port_above_15_is_clamped();
    low_speed_behind_high_speed_hub_names_the_tt();
    full_speed_behind_full_speed_hub_has_no_tt();
    tt_is_inherited_below_a_full_speed_hub();
    hub_fields_set_hub_bit_ports_and_think_time();
    routes_match_and_nest();
    the_last_trb_ends_the_td();
    other_endpoints_and_idle_entries_are_left_alone();
    an_event_outside_the_td_is_ignored();
    a_short_packet_mid_td_ends_a_bulk_td();
    a_short_data_stage_waits_for_the_status_stage();
    an_error_mid_td_ends_it();
    a_success_mid_td_is_not_the_end();
    a_td_across_the_link_trb_is_followed_through_the_wrap();
    arming_checks_its_arguments();
    a_chained_trb_before_the_wrap_chains_the_link_trb();
    the_new_command_trbs();
    return check::finish("test_xhci_transfer");
}
