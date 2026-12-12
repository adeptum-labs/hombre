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

#include "entropy.hpp"

#include "../common/crypto/jitter.hpp"
#include "../common/crypto/wipe.hpp"
#include "../common/port_io.hpp"
#include "../common/random.hpp"
#include "../common/serial.hpp"
#include "apic.hpp"
#include "clock.hpp"
#include "nx.hpp"
#include "percpu.hpp"

namespace hombre {

namespace {

using random::Source;

constexpr u32 kCpuidRdrand = 1u << 30;  // leaf 1, ecx
constexpr u32 kCpuidRdseed = 1u << 18;  // leaf 7, ebx

// Intel's guidance: RDRAND fails only when drained, and ten tries cover
// that; RDSEED may fail far more often under load.
constexpr u32 kRdrandTries = 10;
constexpr u32 kRdseedTries = 100;
// Drawn at boot, in 64-bit words, and the share of their bits credited:
// RDSEED's output is meant to be full entropy and is credited half,
// RDRAND's comes from a DRBG and is credited a quarter.
constexpr u32 kBootWords = 8;
constexpr u32 kRdseedShare = 2;
constexpr u32 kRdrandShare = 4;

// The jitter batches: a deadline the whole collection keeps, the batches it
// takes at least, so that there is more than enough even where the estimate
// is generous, and at most.
constexpr u64 kCollectUs = 20000;
// However slow the samples turn out, every batch stops here.
constexpr u64 kHardStopUs = 40000;
// Port reads leave a virtual machine, which may take a long while: the
// batch of them stops at this.
constexpr u64 kIoBatchUs = 5000;
constexpr u32 kMinJitterBatches = 4;
constexpr u32 kMaxJitterBatches = 24;
constexpr u64 kJitterGoal = 256 * random::kCreditPerBit;
constexpr u32 kJitterMemoryBytes = 64 * 1024;

// The RTC's periodic flag at 8192 Hz, timed on the TSC: two crystals with
// nothing in common.
constexpr u16 kCmosIndexPort = 0x70;
constexpr u16 kCmosDataPort = 0x71;
constexpr u8 kRtcStatusA = 0x0A;
constexpr u8 kRtcStatusC = 0x0C;
constexpr u8 kRtcRate8192 = 3;
constexpr u8 kRtcPeriodicFlag = 1u << 6;
constexpr u32 kRtcEdges = 48;
constexpr u64 kRtcEdgeUs = 1000;
constexpr u32 kRtcEdgePolls = 4000;
// The CMOS clock's registers, read as they are: for uniqueness only.
constexpr u8 kCmosTimeRegisters[] = {0x00, 0x02, 0x04, 0x06, 0x07, 0x08, 0x09, 0x32};

// The NMI status port: reading it crosses into the chipset, whose clock is
// not the CPU's.
constexpr u16 kNmiStatusPort = 0x61;

constexpr u64 kTickBatchTicks = 1000;

constinit bool has_rdrand = false;
constinit bool has_rdseed = false;
constinit bool seeded_now = false;
constinit LocalDeadline io_end{};
constinit LocalDeadline hard_end{};
constinit u64 tick_count = 0;

alignas(64) constinit u8 jitter_memory[kJitterMemoryBytes]{};
constinit crypto::JitterSampler cpu_sampler{};
constinit crypto::JitterSampler io_sampler{};

u64 read_tsc() {
    return __builtin_ia32_rdtsc();
}

u64 hook_irq_save() {
    return irq_save();
}

void hook_irq_restore(u64 flags) {
    irq_restore(flags);
}

u32 hook_cpu() {
    return this_cpu().cpu_id;
}

bool rdrand64(u64& out) {
    for (u32 i = 0; i < kRdrandTries; ++i) {
        u8 ok = 0;
        asm volatile("rdrand %0; setc %1" : "=r"(out), "=qm"(ok) : : "cc");
        if (ok != 0) {
            return true;
        }
    }
    return false;
}

bool rdseed64(u64& out) {
    for (u32 i = 0; i < kRdseedTries; ++i) {
        u8 ok = 0;
        asm volatile("rdseed %0; setc %1" : "=r"(out), "=qm"(ok) : : "cc");
        if (ok != 0) {
            return true;
        }
        asm volatile("pause");
    }
    return false;
}

// Fresh bits for every reseed, credited nowhere.
bool hook_hardware(u64& out) {
    return (has_rdseed && rdseed64(out)) || (has_rdrand && rdrand64(out));
}

// Draws kBootWords words and checks them: a source that answers the same
// word twice in a row, or all zeros or all ones, is broken (some processors'
// RDRAND has answered all ones after a resume) and is not used.
bool draw_words(bool (*draw)(u64&), u64 (&words)[kBootWords]) {
    for (u32 i = 0; i < kBootWords; ++i) {
        if (!draw(words[i]) || words[i] == 0 || words[i] == ~u64{0} ||
            (i != 0 && words[i] == words[i - 1])) {
            return false;
        }
    }
    return true;
}

bool io_time_left() {
    return !expired(io_end) && !expired(hard_end);
}

bool time_left() {
    return !expired(hard_end);
}

void port_read_work() {
    (void)inb(kNmiStatusPort);
}

u8 cmos_read(u8 reg) {
    outb(kCmosIndexPort, reg);
    return inb(kCmosDataPort);
}

void cmos_write(u8 reg, u8 value) {
    outb(kCmosIndexPort, reg);
    outb(kCmosDataPort, value);
}

void write_bits(u64 credit) {
    serial::write_dec(credit / random::kCreditPerBit);
}

struct Collected {
    u64 rdseed = 0;
    u64 rdrand = 0;
    u64 jitter = 0;
    u32 jitter_batches = 0;
    u32 jitter_failed = 0;
    u64 io = 0;
    bool io_failed = false;
    u64 rtc = 0;
    bool rtc_failed = false;
    bool rtc_silent = false;
    bool rdseed_broken = false;
    bool rdrand_broken = false;
};

void collect_cpu(Collected& got) {
    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    nx::cpuid(0, eax, ebx, ecx, edx);
    const u32 max_leaf = eax;
    nx::cpuid(1, eax, ebx, ecx, edx);
    has_rdrand = (ecx & kCpuidRdrand) != 0;
    if (max_leaf >= 7) {
        nx::cpuid(7, eax, ebx, ecx, edx);
        has_rdseed = (ebx & kCpuidRdseed) != 0;
    }

    u64 words[kBootWords];
    if (has_rdseed) {
        if (draw_words(rdseed64, words)) {
            got.rdseed = sizeof words * 8 * random::kCreditPerBit / kRdseedShare;
            random::add(Source::Rdseed, words, sizeof words, got.rdseed);
        } else {
            has_rdseed = false;
            got.rdseed_broken = true;
        }
    }
    if (has_rdrand) {
        if (draw_words(rdrand64, words)) {
            got.rdrand = sizeof words * 8 * random::kCreditPerBit / kRdrandShare;
            random::add(Source::Rdrand, words, sizeof words, got.rdrand);
        } else {
            has_rdrand = false;
            got.rdrand_broken = true;
        }
    }
    crypto::secure_zero(words, sizeof words);
}

// One batch of `sampler` into the pool. Returns the credit given.
u64 jitter_batch(crypto::JitterSampler& sampler, Source source, bool& failed,
                 bool (*keep_going)() = nullptr) {
    crypto::Sha256 sink;
    sink.init();
    const crypto::JitterBatch batch = sampler.run(sink, keep_going);
    u8 digest[crypto::kSha256Bytes];
    sink.final(digest);
    failed = batch.failed_repetition || batch.failed_proportion || batch.too_stuck ||
             batch.samples < crypto::kJitterMinSamples;
    random::add(source, digest, sizeof digest, batch.credit);
    crypto::secure_zero(digest, sizeof digest);
    return batch.credit;
}

// The RTC's periodic flag against the TSC: the time between edges, judged
// as jitter samples are.
void collect_rtc_drift(Collected& got) {
    const u8 status_a = cmos_read(kRtcStatusA);
    cmos_write(kRtcStatusA, static_cast<u8>((status_a & 0xF0) | kRtcRate8192));
    (void)cmos_read(kRtcStatusC);

    crypto::Sha256 sink;
    sink.init();
    crypto::HealthTests health;
    health.reset();
    u16 values[kRtcEdges]{};
    u32 count = 0;
    u32 stuck = 0;
    u64 last_edge = 0;
    u64 last_delta = 0;
    bool timed_out = false;
    for (u32 edge = 0; edge <= kRtcEdges; ++edge) {
        const LocalDeadline end = local_deadline_in_us(kRtcEdgeUs);
        u32 polls = 0;
        while ((cmos_read(kRtcStatusC) & kRtcPeriodicFlag) == 0) {
            // The poll count bounds the wait where the TSC rate is unknown.
            if (expired(end) || ++polls >= kRtcEdgePolls) {
                timed_out = true;
                break;
            }
        }
        if (timed_out) {
            break;
        }
        const u64 now = read_tsc();
        sink.update(&now, sizeof now);
        if (edge != 0) {
            const u64 delta = now - last_edge;
            stuck += delta == last_delta ? 1 : 0;
            health.feed(delta);
            values[count++] = static_cast<u16>(delta);
            last_delta = delta;
        }
        last_edge = now;
    }
    cmos_write(kRtcStatusA, status_a);
    (void)cmos_read(kRtcStatusC);

    u64 credit = 0;
    got.rtc_silent = timed_out && count == 0;
    got.rtc_failed = timed_out || health.failed() || stuck * 2 > count;
    if (!got.rtc_failed) {
        const u32 entropy = crypto::min_entropy_64ths(values, count);
        const u32 limited = entropy < 64 ? entropy : 64;
        credit = u64{count - stuck} * limited * crypto::kJitterMaxCredit / 64;
    }
    u8 digest[crypto::kSha256Bytes];
    sink.final(digest);
    random::add(Source::Clock, digest, sizeof digest, credit);
    crypto::secure_zero(digest, sizeof digest);
    got.rtc = credit;
}

// What tells this machine and this boot from others, credited nothing.
void collect_identity(const BootInfo& info) {
    u8 cmos[sizeof kCmosTimeRegisters];
    for (u32 i = 0; i < sizeof cmos; ++i) {
        cmos[i] = cmos_read(kCmosTimeRegisters[i]);
    }
    random::add(Source::Clock, cmos, sizeof cmos, 0);
    random::add(Source::Clock, &info, sizeof info, 0);
    if (info.regions != nullptr && info.region_count != 0) {
        random::add(Source::Clock, info.regions, info.region_count * sizeof info.regions[0], 0);
    }
    const u64 now = read_tsc();
    random::add(Source::Clock, &now, sizeof now, 0);
}

void log_sources(const Collected& got) {
    serial::write("random: ");
    bool first = true;
    auto item = [&first](const char* name, u64 credit) {
        serial::write(first ? "" : ", ");
        first = false;
        serial::write(name);
        serial::write(" ");
        write_bits(credit);
    };
    if (got.rdseed != 0) {
        item("rdseed", got.rdseed);
    }
    if (got.rdrand != 0) {
        item("rdrand", got.rdrand);
    }
    item("cpu jitter", got.jitter);
    item("i/o timing", got.io);
    item("rtc drift", got.rtc);
    serial::write(" bits credited, ");
    serial::write_dec(got.jitter_batches);
    serial::write(" jitter batches\n");
}

void log_failures(const Collected& got) {
    if (!has_rdrand && !has_rdseed && !got.rdrand_broken && !got.rdseed_broken) {
        serial::write("random: the cpu has no rdrand or rdseed\n");
    }
    if (got.rdseed_broken) {
        serial::write("random: rdseed failed its check and is not used\n");
    }
    if (got.rdrand_broken) {
        serial::write("random: rdrand failed its check and is not used\n");
    }
    if (got.jitter_failed != 0) {
        serial::write("random: ");
        serial::write_dec(got.jitter_failed);
        serial::write(" cpu jitter batches failed a health test\n");
    }
    if (got.io_failed) {
        serial::write("random: i/o timing failed a health test or ran out of time\n");
    }
    if (got.rtc_silent) {
        serial::write("random: the rtc's periodic flag does not tick\n");
    } else if (got.rtc_failed) {
        serial::write("random: rtc drift failed a health test\n");
    }
}

}

void entropy_init(const BootInfo& info) {
    random::Hooks hooks;
    hooks.irq_save = &hook_irq_save;
    hooks.irq_restore = &hook_irq_restore;
    hooks.cpu = &hook_cpu;
    hooks.stamp = &read_tsc;
    hooks.now_us = &clock_us;
    hooks.hardware = &hook_hardware;
    random::install(hooks);

    const u64 flags = irq_save();
    const u64 started = read_tsc();
    const LocalDeadline end = local_deadline_in_us(kCollectUs);
    hard_end = local_deadline_in_us(kHardStopUs);
    Collected got{};

    collect_identity(info);
    collect_cpu(got);

    cpu_sampler.init(&read_tsc, nullptr, jitter_memory, kJitterMemoryBytes);
    io_sampler.init(&read_tsc, &port_read_work, jitter_memory, kJitterMemoryBytes);
    io_end = local_deadline_in_us(kIoBatchUs);
    got.io = jitter_batch(io_sampler, Source::IoTiming, got.io_failed, &io_time_left);
    collect_rtc_drift(got);
    while (got.jitter_batches < kMaxJitterBatches && time_left() &&
           (got.jitter_batches < kMinJitterBatches ||
            (got.jitter < kJitterGoal && !expired(end)))) {
        bool failed = false;
        got.jitter += jitter_batch(cpu_sampler, Source::Jitter, failed, &time_left);
        got.jitter_failed += failed ? 1 : 0;
        ++got.jitter_batches;
    }
    random::reseed();
    const u64 took_us = clock_ticks_to_us(read_tsc() - started);
    irq_restore(flags);

    const random::Status status = random::status();
    seeded_now = status.seeded;
    log_sources(got);
    log_failures(got);
    if (status.seeded) {
        serial::write("random: seeded in ");
        serial::write_dec(took_us);
        serial::write(" us\n");
    } else {
        serial::write("random: NOT seeded: ");
        write_bits(status.key_credit);
        serial::write(" of 256 bits in ");
        serial::write_dec(took_us);
        serial::write(" us; input and disk events and more jitter will top it up\n");
    }
}

void entropy_tick() {
    if (seeded_now || ++tick_count % kTickBatchTicks != 0) {
        return;
    }
    bool failed = false;
    jitter_batch(cpu_sampler, Source::Jitter, failed);
    // A line lost to a busy port is tried again a second later.
    if (random::seeded() && serial::write_line_from_interrupt("random: seeded")) {
        seeded_now = true;
    }
}

}
