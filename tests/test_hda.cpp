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
#include "hda.hpp"

#include <vector>

using namespace hombre;

namespace {

constexpr u32 kTestGuard = 96;

void verbs_pack_their_fields() {
    CHECK_EQ(hda_verb(0, 0, 0xF00, 0x00), 0x000F0000u);
    CHECK_EQ(hda_verb(2, 0x14, 0x707, 0x40), 0x21470740u);
    CHECK_EQ(hda_verb16(0, 2, 0x3, 0xB04A), 0x0023B04Au);
    CHECK_EQ(hda_verb16(1, 3, 0x2, kHdaStreamFormat), 0x10320011u);
}

void verbs_mask_oversized_fields() {
    CHECK_EQ(hda_verb(0x1F, 0xFF, 0x1F00, 0x1FF), 0xF7FF00FFu);
    CHECK_EQ(hda_verb16(0x1F, 0xFF, 0x13, 0x1FFFF), 0xF7F3FFFFu);
}

void connections_short_form() {
    HdaConnections list{};
    hda_add_connections(list, 0x05040302, 4, false);
    CHECK_EQ(list.count, 4u);
    CHECK_EQ(list.nodes[0], 2);
    CHECK_EQ(list.nodes[3], 5);

    // Only the entries the list length leaves are taken.
    hda_add_connections(list, 0x7F0A0908, 2, false);
    CHECK_EQ(list.count, 6u);
    CHECK_EQ(list.nodes[4], 8);
    CHECK_EQ(list.nodes[5], 9);
}

void connections_long_form() {
    HdaConnections list{};
    hda_add_connections(list, 0x00150014, 2, true);
    CHECK_EQ(list.count, 2u);
    CHECK_EQ(list.nodes[0], 0x14);
    CHECK_EQ(list.nodes[1], 0x15);

    // At most two entries fit in a long-form response.
    HdaConnections capped{};
    hda_add_connections(capped, 0x00030002, 4, true);
    CHECK_EQ(capped.count, 2u);
}

void connections_ranges() {
    HdaConnections list{};
    hda_add_connections(list, 0x8602, 2, false);
    CHECK_EQ(list.count, 5u);
    for (u32 i = 0; i < 5; ++i) {
        CHECK_EQ(list.nodes[i], static_cast<u16>(2 + i));
    }

    HdaConnections wide{};
    hda_add_connections(wide, 0x80130010, 2, true);
    CHECK_EQ(wide.count, 4u);
    CHECK_EQ(wide.nodes[3], 0x13);

    // A range with nothing before it is a single node.
    HdaConnections first{};
    hda_add_connections(first, 0x85, 1, false);
    CHECK_EQ(first.count, 1u);
    CHECK_EQ(first.nodes[0], 5);

    // A range that ends below the previous entry adds nothing.
    HdaConnections backwards{};
    hda_add_connections(backwards, 0x8510, 2, false);
    CHECK_EQ(backwards.count, 1u);
    CHECK_EQ(backwards.nodes[0], 0x10);
}

void connections_keep_the_first_nodes() {
    HdaConnections list{};
    hda_add_connections(list, 0xFF01, 2, false);
    CHECK_EQ(list.count, kHdaMaxConnections);
    CHECK_EQ(list.nodes[kHdaMaxConnections - 1], static_cast<u16>(kHdaMaxConnections));
    hda_add_connections(list, 0x02, 1, false);
    CHECK_EQ(list.count, kHdaMaxConnections);
}

void amplifiers_unmute_at_zero_db() {
    // Offset 0x4A of 0x4A steps.
    const u32 caps = (0x4Au << 8) | 0x4Au;
    CHECK_EQ(hda_amp_unmute(caps, true, 0), 0xB04Au);
    CHECK_EQ(hda_amp_unmute(caps, false, 2), 0x724Au);
    // An offset past the last step is capped.
    CHECK_EQ(hda_amp_unmute((0x10u << 8) | 0x20u, true, 0), 0xB010u);
    // A fixed amplifier only loses its mute.
    CHECK_EQ(hda_amp_unmute(0, true, 0), 0xB000u);
}

void ring_sizes() {
    CHECK_EQ(hda_ring_size(0x42).code, 2);
    CHECK_EQ(hda_ring_size(0x42).entries, 256u);
    CHECK_EQ(hda_ring_size(0x70).entries, 256u);
    CHECK_EQ(hda_ring_size(0x30).code, 1);
    CHECK_EQ(hda_ring_size(0x30).entries, 16u);
    CHECK_EQ(hda_ring_size(0x11).code, 0);
    CHECK_EQ(hda_ring_size(0x11).entries, 2u);
    // Without offers the selection stands.
    CHECK_EQ(hda_ring_size(0x01).entries, 16u);
    CHECK_EQ(hda_ring_size(0x02).entries, 256u);
    CHECK_EQ(hda_ring_size(0x03).entries, 2u);
}

void guard_frames_follow_the_fifo() {
    CHECK_EQ(hda_guard_frames(0), 64u);
    CHECK_EQ(hda_guard_frames(128), 64u);
    CHECK_EQ(hda_guard_frames(192), 96u);
    CHECK_EQ(hda_guard_frames(256), 128u);
    CHECK_EQ(hda_guard_frames(4096), 128u);
}

void fill_starts_past_the_guard() {
    const HdaSpan span = hda_fill_span(0, 0, kTestGuard);
    CHECK_EQ(span.start, kTestGuard);
    CHECK_EQ(span.frames, kHdaLeadFrames - kTestGuard);
    CHECK(span.restarted);
}

void fill_tops_up_to_the_lead() {
    HdaSpan span = hda_fill_span(100, 2048, kTestGuard);
    CHECK_EQ(span.start, 2048u);
    CHECK_EQ(span.frames, 100u);
    CHECK(!span.restarted);

    span = hda_fill_span(0, 2048, kTestGuard);
    CHECK_EQ(span.frames, 0u);
    CHECK(!span.restarted);

    span = hda_fill_span(1024, 2048, kTestGuard);
    CHECK_EQ(span.start, 2048u);
    CHECK_EQ(span.frames, 1024u);
    CHECK(!span.restarted);
}

void fill_wraps_around_the_ring() {
    HdaSpan span = hda_fill_span(4000, 1852, kTestGuard);
    CHECK_EQ(span.start, 1852u);
    CHECK_EQ(span.frames, 100u);
    CHECK(!span.restarted);

    span = hda_fill_span(3500, 904, kTestGuard);
    CHECK_EQ(span.start, 904u);
    CHECK_EQ(span.frames, 548u);
    CHECK(!span.restarted);

    span = hda_fill_span(3900, 1852, kTestGuard);
    CHECK_EQ(span.frames, 0u);
    CHECK(!span.restarted);
}

void fill_keeps_a_short_lead() {
    HdaSpan span = hda_fill_span(1500, 2048, kTestGuard);
    CHECK_EQ(span.start, 2048u);
    CHECK_EQ(span.frames, 1500u);
    CHECK(!span.restarted);

    span = hda_fill_span(3500, 3600, kTestGuard);
    CHECK_EQ(span.start, 3600u);
    CHECK_EQ(span.frames, 1948u);
    CHECK(!span.restarted);
}

void fill_restarts_after_an_underrun() {
    HdaSpan span = hda_fill_span(2100, 2048, kTestGuard);
    CHECK_EQ(span.start, 2196u);
    CHECK_EQ(span.frames, kHdaLeadFrames - kTestGuard);
    CHECK(span.restarted);

    span = hda_fill_span(100, 4000, kTestGuard);
    CHECK_EQ(span.start, 196u);
    CHECK_EQ(span.frames, kHdaLeadFrames - kTestGuard);
    CHECK(span.restarted);
}

void fill_never_reaches_the_guard() {
    for (u32 play = 0; play < kHdaRingFrames; play += 97) {
        for (u32 write = 0; write < kHdaRingFrames; write += 89) {
            const HdaSpan span = hda_fill_span(play, write, kTestGuard);
            const u32 offset = (span.start + kHdaRingFrames - play) % kHdaRingFrames;
            CHECK(offset >= kTestGuard);
            CHECK(offset + span.frames <= kHdaLeadFrames);
        }
    }
}

void fill_continues_after_30_ms() {
    const HdaSpan span = hda_fill_span(1440, 2048, kTestGuard);
    CHECK_EQ(span.start, 2048u);
    CHECK_EQ(span.frames, 1440u);
    CHECK(!span.restarted);
}

void fill_restarts_after_41_ms() {
    const HdaSpan span = hda_fill_span(1968, 2048, kTestGuard);
    CHECK_EQ(span.start, 2064u);
    CHECK_EQ(span.frames, kHdaLeadFrames - kTestGuard);
    CHECK(span.restarted);
}

void fill_restarts_when_play_overtakes_write() {
    HdaSpan span = hda_fill_span(3000, 2048, kTestGuard);
    CHECK_EQ(span.start, 3096u);
    CHECK_EQ(span.frames, kHdaLeadFrames - kTestGuard);
    CHECK(span.restarted);

    // The restart position wraps past the ring end.
    span = hda_fill_span(4050, 3500, kTestGuard);
    CHECK_EQ(span.start, 50u);
    CHECK_EQ(span.frames, kHdaLeadFrames - kTestGuard);
    CHECK(span.restarted);
}

void guard_frames_feed_the_fill() {
    const u32 guard = hda_guard_frames(256);
    HdaSpan span = hda_fill_span(1900, 2048, guard);
    CHECK_EQ(span.start, 2048u);
    CHECK_EQ(span.frames, 1900u);
    CHECK(!span.restarted);

    span = hda_fill_span(1968, 2048, guard);
    CHECK_EQ(span.start, 2096u);
    CHECK_EQ(span.frames, kHdaLeadFrames - guard);
    CHECK(span.restarted);
}

void clear_played_zeroes_the_frames_behind() {
    std::vector<i16> ring(kHdaRingFrames * 2, 7);
    hda_clear_played(ring.data(), 100, 200, false);
    for (u32 frame = 0; frame < kHdaRingFrames; ++frame) {
        const i16 expected = frame >= 100u && frame < 200u ? 0 : 7;
        CHECK_EQ(ring[frame * 2], expected);
        CHECK_EQ(ring[frame * 2 + 1], expected);
    }

    ring.assign(kHdaRingFrames * 2, 7);
    hda_clear_played(ring.data(), 4000, 100, false);
    for (u32 frame = 0; frame < kHdaRingFrames; ++frame) {
        const i16 expected = frame >= 4000u || frame < 100u ? 0 : 7;
        CHECK_EQ(ring[frame * 2], expected);
        CHECK_EQ(ring[frame * 2 + 1], expected);
    }

    ring.assign(kHdaRingFrames * 2, 7);
    hda_clear_played(ring.data(), 500, 500, false);
    for (i16 sample : ring) {
        CHECK_EQ(sample, 7);
    }

    ring.assign(kHdaRingFrames * 2, 7);
    hda_clear_played(ring.data(), 500, 500, true);
    for (i16 sample : ring) {
        CHECK_EQ(sample, 0);
    }
}

void fade_in_starts_at_silence() {
    std::vector<i16> ring(kHdaRingFrames * 2, 1000);
    hda_fade_in(ring.data(), 100, 200, kHdaFadeFrames);
    for (u32 i = 0; i < kHdaFadeFrames; ++i) {
        const i32 expected = 1000 * static_cast<i32>(i) / static_cast<i32>(kHdaFadeFrames);
        CHECK_EQ(static_cast<i32>(ring[(100 + i) * 2]), expected);
        CHECK_EQ(static_cast<i32>(ring[(100 + i) * 2 + 1]), expected);
    }
    CHECK_EQ(ring[100 * 2], 0);
    CHECK_EQ(ring[(100 + kHdaFadeFrames) * 2], 1000);
    CHECK_EQ(ring[(100 + kHdaFadeFrames) * 2 + 1], 1000);
    CHECK_EQ(ring[(100 + 199) * 2], 1000);
    CHECK_EQ(ring[99 * 2], 1000);
    CHECK_EQ(ring[99 * 2 + 1], 1000);

    // A span shorter than the fade scales only its own frames.
    std::vector<i16> short_ring(kHdaRingFrames * 2, 1000);
    hda_fade_in(short_ring.data(), 10, 10, kHdaFadeFrames);
    for (u32 i = 0; i < 10; ++i) {
        const i32 expected = 1000 * static_cast<i32>(i) / static_cast<i32>(kHdaFadeFrames);
        CHECK_EQ(static_cast<i32>(short_ring[(10 + i) * 2]), expected);
        CHECK_EQ(static_cast<i32>(short_ring[(10 + i) * 2 + 1]), expected);
    }
    CHECK_EQ(short_ring[(10 + 10) * 2], 1000);
    CHECK_EQ(short_ring[9 * 2], 1000);

    // The fade wraps past the ring end.
    std::vector<i16> wrap_ring(kHdaRingFrames * 2, 1000);
    hda_fade_in(wrap_ring.data(), kHdaRingFrames - 2, 4, 4);
    const u32 frames[4] = {kHdaRingFrames - 2, kHdaRingFrames - 1, 0, 1};
    for (u32 i = 0; i < 4; ++i) {
        const i32 expected = 1000 * static_cast<i32>(i) / 4;
        CHECK_EQ(static_cast<i32>(wrap_ring[frames[i] * 2]), expected);
        CHECK_EQ(static_cast<i32>(wrap_ring[frames[i] * 2 + 1]), expected);
    }
    CHECK_EQ(wrap_ring[2 * 2], 1000);
    CHECK_EQ(wrap_ring[(kHdaRingFrames - 3) * 2], 1000);
}

void fade_tail_ends_at_silence() {
    const u32 at = 1000;
    std::vector<i16> ring(kHdaRingFrames * 2, 1234);
    ring[(at - 1) * 2] = 10000;
    ring[(at - 1) * 2 + 1] = -20000;
    hda_fade_tail(ring.data(), at, kHdaFadeFrames);
    for (u32 k = 0; k < kHdaFadeFrames; ++k) {
        const i32 factor = static_cast<i32>(kHdaFadeFrames - 1 - k);
        const i32 divisor = static_cast<i32>(kHdaFadeFrames);
        CHECK_EQ(static_cast<i32>(ring[(at + k) * 2]), 10000 * factor / divisor);
        CHECK_EQ(static_cast<i32>(ring[(at + k) * 2 + 1]), -20000 * factor / divisor);
    }
    CHECK_EQ(ring[(at + kHdaFadeFrames - 1) * 2], 0);
    CHECK_EQ(ring[(at + kHdaFadeFrames - 1) * 2 + 1], 0);
    CHECK_EQ(ring[(at + kHdaFadeFrames) * 2], 1234);
    CHECK_EQ(ring[(at + kHdaFadeFrames) * 2 + 1], 1234);
    CHECK_EQ(ring[(at - 2) * 2], 1234);
    CHECK_EQ(ring[(at - 2) * 2 + 1], 1234);
    CHECK_EQ(ring[(at - 1) * 2], 10000);
    CHECK_EQ(ring[(at - 1) * 2 + 1], -20000);

    // The tail wraps past the ring end.
    const u32 wrap_at = kHdaRingFrames - 2;
    std::vector<i16> wrap_ring(kHdaRingFrames * 2, 1234);
    wrap_ring[(wrap_at - 1) * 2] = 8000;
    wrap_ring[(wrap_at - 1) * 2 + 1] = 4000;
    hda_fade_tail(wrap_ring.data(), wrap_at, 4);
    const u32 frames[4] = {kHdaRingFrames - 2, kHdaRingFrames - 1, 0, 1};
    for (u32 k = 0; k < 4; ++k) {
        const i32 factor = static_cast<i32>(4 - 1 - k);
        CHECK_EQ(static_cast<i32>(wrap_ring[frames[k] * 2]), 8000 * factor / 4);
        CHECK_EQ(static_cast<i32>(wrap_ring[frames[k] * 2 + 1]), 4000 * factor / 4);
    }
    CHECK_EQ(wrap_ring[2 * 2], 1234);
    CHECK_EQ(wrap_ring[2 * 2 + 1], 1234);
    CHECK_EQ(wrap_ring[(wrap_at - 2) * 2], 1234);
    CHECK_EQ(wrap_ring[(wrap_at - 1) * 2], 8000);
    CHECK_EQ(wrap_ring[(wrap_at - 1) * 2 + 1], 4000);
}

void a_quiet_stream_stops() {
    using Action = HdaRunGate::Action;
    HdaRunGate g;
    g.started(0);
    CHECK(g.running());
    CHECK(g.pump(0, false) == Action::Keep);
    CHECK(g.pump(kHdaStopAfterUs - 1, false) == Action::Keep);
    CHECK(g.pump(kHdaStopAfterUs, false) == Action::Stop);
    CHECK(!g.running());
    CHECK(g.pump(kHdaStopAfterUs + 5, false) == Action::Keep);
    CHECK(g.pump(kHdaStopAfterUs + 9, true) == Action::Start);
    CHECK(g.running());
    CHECK(g.pump(kHdaStopAfterUs + 10, true) == Action::Keep);
    // Sound restarts the count of silence:
    const u64 t = 5000000;
    CHECK(g.pump(t, true) == Action::Keep);
    CHECK(g.pump(t + kHdaStopAfterUs - 1, false) == Action::Keep);
    CHECK(g.pump(t + kHdaStopAfterUs, false) == Action::Stop);
    // A gate never started starts at the first sound:
    HdaRunGate fresh;
    CHECK(fresh.pump(7, false) == Action::Keep);
    CHECK(fresh.pump(8, true) == Action::Start);
}

void late_pumps_are_measured_from_the_last() {
    CHECK(!hda_pump_late(kHdaTickPumpUs, 0));
    CHECK(hda_pump_late(kHdaTickPumpUs + 1, 0));
    CHECK(!hda_pump_late(kHdaTickPumpUs, kHdaTickPumpUs + 1));
}

void the_watch_falls_due_after_a_stall() {
    const u64 pumped = 5000000;
    CHECK(!hda_watch_due(pumped, pumped));
    CHECK(!hda_watch_due(pumped + kHdaStallUs - 1, pumped));
    CHECK(!hda_watch_due(pumped + kHdaStallUs, pumped));
    CHECK(hda_watch_due(pumped + kHdaStallUs + 1, pumped));
    CHECK(!hda_watch_due(pumped - 1, pumped));
    CHECK(!hda_watch_due(kHdaStallUs, 0));
    CHECK(hda_watch_due(kHdaStallUs + 1, 0));
}

void one_pump_renders_at_a_time() {
    HdaPumpTurn turn;
    CHECK(turn.enter());
    CHECK(!turn.enter());
    turn.leave();
    CHECK(turn.enter());
    turn.leave();
    CHECK_EQ(turn.since(), 0u);
    CHECK(turn.enter(700));
    CHECK(!turn.enter(900));
    CHECK_EQ(turn.since(), 700u);
    turn.leave();
    CHECK_EQ(turn.since(), 0u);
}

void a_pump_is_stuck_a_stall_after_it_was_seen() {
    const u64 seen = 5000000;
    CHECK(!hda_pump_stuck(seen, seen));
    CHECK(!hda_pump_stuck(seen + kHdaStallUs, seen));
    CHECK(hda_pump_stuck(seen + kHdaStallUs + 1, seen));
    CHECK(!hda_pump_stuck(seen - 1, seen));
    CHECK(!hda_pump_stuck(seen, 0));
}

}

int main() {
    verbs_pack_their_fields();
    verbs_mask_oversized_fields();
    connections_short_form();
    connections_long_form();
    connections_ranges();
    connections_keep_the_first_nodes();
    amplifiers_unmute_at_zero_db();
    ring_sizes();
    guard_frames_follow_the_fifo();
    fill_starts_past_the_guard();
    fill_tops_up_to_the_lead();
    fill_wraps_around_the_ring();
    fill_keeps_a_short_lead();
    fill_restarts_after_an_underrun();
    fill_never_reaches_the_guard();
    fill_continues_after_30_ms();
    fill_restarts_after_41_ms();
    fill_restarts_when_play_overtakes_write();
    guard_frames_feed_the_fill();
    clear_played_zeroes_the_frames_behind();
    fade_in_starts_at_silence();
    fade_tail_ends_at_silence();
    a_quiet_stream_stops();
    late_pumps_are_measured_from_the_last();
    the_watch_falls_due_after_a_stall();
    one_pump_renders_at_a_time();
    a_pump_is_stuck_a_stall_after_it_was_seen();
    return check::finish("test_hda");
}
