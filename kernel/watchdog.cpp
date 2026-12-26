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

#include "watchdog.hpp"

#include "../common/format.hpp"
#include "../common/per_core.hpp"
#include "../common/serial.hpp"
#include "../common/watch_round.hpp"
#include "apic.hpp"
#include "clock.hpp"
#include "failsafe.hpp"
#include "panic.hpp"
#include "percpu.hpp"
#include "smp.hpp"

namespace hombre {

namespace {

// A silence this long is sampled, one this long stops the machine, and a
// processor that has not answered the stopping NMI by then is declared hung
// by its watcher.
constexpr u64 kSampleUs = 1000000;
constexpr u64 kStopUs = 4000000;
constexpr u64 kAnswerUs = 500000;

// How far the watch of each processor has gone: an NMI sent to sample it,
// the place it gave, the line that told of it written, an NMI sent to stop
// it.
enum Stage : u32 { kQuiet, kSampling, kSampled, kTold, kStopping };

struct Watch {
    // 0 until its timer first beats: a processor whose timer never ran is
    // not watched.
    u64 beat_us;
    u32 stage;
    // The NMIs sent to it that it has not taken yet.
    u32 nmis;
    u64 rip;
    // When the stopping NMI went, 0 until the watcher that sent it says so.
    u64 stop_sent_us;
    // A stall with interrupts on was told of.
    bool stall_told;
    // Which processors its own ticks look at.
    WatchRound round;
};

constinit bool armed = false;
// One processor alone has none to watch it but its cycle counter.
constinit bool cycle_watch = false;
constinit PerCore<Watch> watches;

bool advance(Watch& watch, u32 from, u32 to) {
    return __atomic_compare_exchange_n(&watch.stage, &from, to, false, __ATOMIC_ACQ_REL,
                                       __ATOMIC_RELAXED);
}

void send_nmi(Watch& watch, const PerCpu& cpu) {
    __atomic_fetch_add(&watch.nmis, 1u, __ATOMIC_ACQ_REL);
    apic_send_nmi(cpu.apic_id);
}

void write_hang(u32 cpu, u64 silent_us, u64 rip) {
    char line[96];
    u32 at = 0;
    const auto add = [&](const char* text) {
        while (*text != '\0' && at + 1 < sizeof line) {
            line[at++] = *text++;
        }
    };
    const auto number = [&](u64 value, unsigned base) {
        char digits[24];
        if (format_u64(digits, sizeof digits, value, base) != 0) {
            add(digits);
        }
    };
    add("watchdog: cpu ");
    number(cpu, 10);
    add(" has had interrupts off for ");
    number(silent_us / 1000, 10);
    add(" ms, at rip 0x");
    number(rip, 16);
    line[at] = '\0';
    // Dropped rather than waited for: the silent processor may hold the port.
    (void)serial::write_line_from_interrupt(line);
}

// The processor was held with interrupts on, which no code of its own can
// do: a stall of the machine under it (SMM, or a host that did not run it).
// Not a hang: its beat starts again from now. Told once per processor.
void stalled(Watch& watch, u32 cpu, u64 now) {
    const u64 beat = __atomic_load_n(&watch.beat_us, __ATOMIC_ACQUIRE);
    __atomic_store_n(&watch.beat_us, now, __ATOMIC_RELEASE);
    __atomic_store_n(&watch.stop_sent_us, u64{0}, __ATOMIC_RELEASE);
    __atomic_store_n(&watch.stage, static_cast<u32>(kQuiet), __ATOMIC_RELEASE);
    if (__atomic_exchange_n(&watch.stall_told, true, __ATOMIC_ACQ_REL)) {
        return;
    }
    char line[96];
    u32 at = 0;
    const auto add = [&](const char* text) {
        while (*text != '\0' && at + 1 < sizeof line) {
            line[at++] = *text++;
        }
    };
    char digits[24];
    add("watchdog: cpu ");
    if (format_u64(digits, sizeof digits, cpu, 10) != 0) {
        add(digits);
    }
    add(" was held for ");
    if (format_u64(digits, sizeof digits, now > beat ? (now - beat) / 1000 : 0, 10) != 0) {
        add(digits);
    }
    add(" ms with interrupts on");
    line[at] = '\0';
    (void)serial::write_line_from_interrupt(line);
}

bool interrupts_were_on(const TrapFrame& frame) {
    constexpr u64 kRflagsInterrupt = 1ull << 9;
    return (frame.rflags & kRflagsInterrupt) != 0;
}

// Stops the machine for a processor that stays silent; called by the
// processor itself from the NMI, or by its watcher when it does not answer.
[[noreturn]] void stop_hung(u32 cpu, u64 rip, u64 silent_us) {
    Failure failure;
    failure.kind = FailureKind::Hang;
    failure.cpu = cpu;
    failure.rip = rip;
    failure.has_rip = rip != 0;
    failure.hung_ms = silent_us / 1000;
    panic_begin();
    serial::write("watchdog: cpu ");
    serial::write_dec(cpu);
    serial::write(" hung with interrupts off for ");
    serial::write_dec(failure.hung_ms);
    if (rip != 0) {
        serial::write(" ms at rip 0x");
        serial::write_hex(rip);
        serial::write("\n");
    } else {
        serial::write(" ms, and took no NMI\n");
    }
    panic_with(failure);
}

void look_at(u32 cpu, u64 now) {
    Watch& watch = watches[cpu];
    const PerCpu* other = smp_cpu(cpu);
    if (other == nullptr) {
        return;
    }
    const u64 beat = __atomic_load_n(&watch.beat_us, __ATOMIC_ACQUIRE);
    if (beat == 0) {
        return;
    }
    const u64 silent = now > beat ? now - beat : 0;
    const u32 stage = __atomic_load_n(&watch.stage, __ATOMIC_ACQUIRE);
    if (stage == kQuiet) {
        if (silent >= kSampleUs && advance(watch, kQuiet, kSampling)) {
            send_nmi(watch, *other);
        }
        return;
    }
    if (stage == kSampled && advance(watch, kSampled, kTold)) {
        write_hang(cpu, silent, __atomic_load_n(&watch.rip, __ATOMIC_ACQUIRE));
    }
    if (stage != kStopping) {
        if (silent >= kStopUs && advance(watch, stage, kStopping)) {
            __atomic_store_n(&watch.stop_sent_us, now, __ATOMIC_RELEASE);
            send_nmi(watch, *other);
        }
        return;
    }
    // A second watcher may come between the one that sent the NMI and the
    // time it notes.
    const u64 sent = __atomic_load_n(&watch.stop_sent_us, __ATOMIC_ACQUIRE);
    if (sent != 0 && now > sent && now - sent >= kAnswerUs) {
        // It took no NMI: blocked, or out of reach. Its watcher stops the
        // machine in its place, from what it last knew of it.
        stop_hung(cpu, __atomic_load_n(&watch.rip, __ATOMIC_ACQUIRE), silent);
    }
}

void note_beat(Watch& own, u64 now) {
    // 0 stays the mark of a timer that never beat.
    __atomic_store_n(&own.beat_us, now != 0 ? now : 1, __ATOMIC_RELEASE);
    if (__atomic_load_n(&own.stage, __ATOMIC_ACQUIRE) != kQuiet) {
        // It beats again: whatever held it ended.
        __atomic_store_n(&own.stop_sent_us, u64{0}, __ATOMIC_RELEASE);
        __atomic_store_n(&own.stage, static_cast<u32>(kQuiet), __ATOMIC_RELEASE);
    }
}

}

bool watchdog_reserve(u32 count) {
    return watches.reserve(count);
}

void watchdog_arm() {
    const u64 now = clock_us();
    for (u32 cpu = 0; cpu < watches.size(); ++cpu) {
        Watch& watch = watches[cpu];
        // Only the processors whose timers beat are watched.
        if (__atomic_load_n(&watch.beat_us, __ATOMIC_ACQUIRE) != 0) {
            __atomic_store_n(&watch.beat_us, now, __ATOMIC_RELEASE);
        }
        __atomic_store_n(&watch.stage, static_cast<u32>(kQuiet), __ATOMIC_RELEASE);
        // No tick goes round before the watch is armed below.
        watch.round.start(cpu);
    }
    __atomic_store_n(&armed, true, __ATOMIC_RELEASE);
    if (smp_online_cpus().next_after(0) == 0) {
        cycle_watch = apic_cycle_nmi_start();
        serial::write(cycle_watch ? "smp: the cycle counter watches cpu 0 for hangs\n"
                                  : "smp: nothing watches cpu 0 for hangs\n");
    }
}

void watchdog_alive() {
    Watch& own = watches[this_cpu().cpu_id];
    if (__atomic_load_n(&own.beat_us, __ATOMIC_ACQUIRE) != 0) {
        note_beat(own, clock_us());
    }
}

void watchdog_tick(const TrapFrame&) {
    const u32 self = this_cpu().cpu_id;
    const u64 now = clock_us();
    Watch& own = watches[self];
    note_beat(own, now);
    if (!__atomic_load_n(&armed, __ATOMIC_ACQUIRE) || panic_underway()) {
        return;
    }
    own.round.tick(self, smp_cpu_count(), [now](u32 cpu) { look_at(cpu, now); });
}

bool watchdog_nmi(const TrapFrame& frame) {
    const u32 self = this_cpu().cpu_id;
    Watch& watch = watches[self];
    if (cycle_watch && self == 0 && apic_cycle_nmi_taken()) {
        const u64 beat = __atomic_load_n(&watch.beat_us, __ATOMIC_ACQUIRE);
        const u64 now = clock_us();
        const u64 silent = now > beat ? now - beat : 0;
        if (silent >= kSampleUs && interrupts_were_on(frame)) {
            stalled(watch, self, now);
            return true;
        }
        if (silent >= kStopUs) {
            stop_hung(self, frame.rip, silent);
        }
        if (silent >= kSampleUs && advance(watch, kQuiet, kTold)) {
            write_hang(self, silent, frame.rip);
        }
        return true;
    }
    u32 sent = __atomic_load_n(&watch.nmis, __ATOMIC_ACQUIRE);
    do {
        if (sent == 0) {
            return false;
        }
    } while (!__atomic_compare_exchange_n(&watch.nmis, &sent, sent - 1, false, __ATOMIC_ACQ_REL,
                                          __ATOMIC_ACQUIRE));
    const u32 stage = __atomic_load_n(&watch.stage, __ATOMIC_ACQUIRE);
    if ((stage == kSampling || stage == kStopping) && interrupts_were_on(frame)) {
        stalled(watch, self, clock_us());
    } else if (stage == kSampling) {
        __atomic_store_n(&watch.rip, frame.rip, __ATOMIC_RELEASE);
        advance(watch, kSampling, kSampled);
    } else if (stage == kStopping) {
        const u64 beat = __atomic_load_n(&watch.beat_us, __ATOMIC_ACQUIRE);
        const u64 now = clock_us();
        stop_hung(this_cpu().cpu_id, frame.rip, now > beat ? now - beat : 0);
    }
    // Otherwise it beat again before the NMI came.
    return true;
}

}
