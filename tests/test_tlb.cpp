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
#include "failing_memory.hpp"
#include "tlb.hpp"

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

using namespace hombre;

namespace {

constexpr u32 kCpus = 4;
// So many that a set of them takes three words.
constexpr u32 kManyCpus = 140;
constexpr u32 kRounds = 2000;
constexpr auto kPatience = std::chrono::seconds(20);

struct Machine {
    // Room for so many CPUs, and the online ones of the first 64, a bit for
    // each.
    explicit Machine(u32 cpus = kCpus, u64 first_online = 0b0001) : online(first_online) {
        CHECK(shootdown.reserve(cpus) && online.reserve(cpus));
    }

    TlbShootdown shootdown;
    // The online CPUs; set before any of them runs.
    CoreSet online;
    std::atomic<u32> interrupts[kManyCpus]{};
    std::atomic<u32> flushes[kManyCpus]{};
    std::atomic<u64> last_virt[kManyCpus]{};
    std::atomic<u64> last_pages[kManyCpus]{};
    // How many requests of each sender (second index) a CPU has carried out.
    std::atomic<u32> done_of[kManyCpus][kManyCpus]{};
    std::atomic<bool> out_of_order{false};
    // An interrupt flag restored out of turn.
    std::atomic<bool> unbalanced{false};
};

// One simulated processor. Its interrupts never arrive by themselves: it
// answers only when the test or a wait inside run makes it.
struct Cpu {
    Machine& machine;
    u32 self;
    // Whether the requests carry a sender and a round to be checked.
    bool numbered = false;
    u32 irq_depth = 0;
    std::chrono::steady_clock::time_point end{};

    u64 irq_save() { return irq_depth++; }

    void irq_restore(u64 saved) {
        if (irq_depth == 0 || saved != --irq_depth) {
            machine.unbalanced = true;
        }
    }

    const CoreSet& online() { return machine.online; }

    void flush(u64 virt, u64 pages) {
        if (numbered) {
            const u32 sender = static_cast<u32>(virt >> 32);
            const u32 round = static_cast<u32>(virt);
            if (sender != self) {
                if (machine.done_of[self][sender] != round || pages != round % 40 + 1) {
                    machine.out_of_order = true;
                }
                ++machine.done_of[self][sender];
            }
        }
        machine.last_virt[self] = virt;
        machine.last_pages[self] = pages;
        ++machine.flushes[self];
    }

    void interrupt(u32 cpu) { ++machine.interrupts[cpu]; }
    void start_wait() { end = std::chrono::steady_clock::now() + kPatience; }
    bool timed_out() { return std::chrono::steady_clock::now() > end; }
    void pause() { std::this_thread::yield(); }
};

void a_lone_cpu_flushes_only_itself() {
    Machine machine;
    Cpu cpu{machine, 0};
    CHECK(machine.shootdown.run(cpu, 0, 0x1000, 3));
    CHECK_EQ(machine.flushes[0].load(), 1u);
    CHECK_EQ(machine.last_virt[0].load(), 0x1000u);
    CHECK_EQ(machine.last_pages[0].load(), 3u);
    for (u32 i = 0; i < kCpus; ++i) {
        CHECK_EQ(machine.interrupts[i].load(), 0u);
    }
    CHECK_EQ(cpu.irq_depth, 0u);
}

void only_the_targets_are_asked() {
    Machine machine(kCpus, 0b1111);
    std::atomic<bool> stop{false};
    std::thread other([&machine, &stop] {
        Cpu cpu{machine, 2};
        u32 seen = 0;
        while (!stop) {
            if (machine.interrupts[2] != seen) {
                seen = machine.interrupts[2];
                machine.shootdown.answer(cpu, 2);
            }
            std::this_thread::yield();
        }
    });
    Cpu cpu{machine, 0};
    const CoreSet targets{0b0100};
    const bool done = machine.shootdown.run_on(cpu, 0, &targets, 0x5000, 2);
    stop = true;
    other.join();
    CHECK(done);
    // The sender is not among the targets, so it keeps its translations.
    CHECK_EQ(machine.flushes[0].load(), 0u);
    CHECK_EQ(machine.flushes[2].load(), 1u);
    CHECK_EQ(machine.last_virt[2].load(), 0x5000u);
    CHECK_EQ(machine.interrupts[1].load(), 0u);
    CHECK_EQ(machine.interrupts[3].load(), 0u);
}

void an_offline_target_is_not_waited_for() {
    Machine machine(kCpus, 0b0011);
    Cpu cpu{machine, 0};
    const CoreSet targets{0b1000};
    CHECK(machine.shootdown.run_on(cpu, 0, &targets, 0x5000, 2));
    CHECK_EQ(machine.interrupts[3].load(), 0u);
    CHECK_EQ(machine.flushes[0].load(), 0u);
    CHECK_EQ(machine.flushes[3].load(), 0u);
}

void a_target_that_sends_flushes_itself() {
    Machine machine;
    Cpu cpu{machine, 0};
    const CoreSet targets{0b0001};
    CHECK(machine.shootdown.run_on(cpu, 0, &targets, 0x7000, 4));
    CHECK_EQ(machine.flushes[0].load(), 1u);
    CHECK_EQ(machine.last_pages[0].load(), 4u);
}

void every_online_cpu_has_flushed_when_run_returns() {
    // CPU 3 is not online.
    Machine machine(kCpus, 0b0111);
    std::atomic<bool> stop{false};
    std::vector<std::thread> others;
    for (u32 i = 1; i <= 2; ++i) {
        others.emplace_back([&machine, &stop, i] {
            Cpu cpu{machine, i};
            u32 seen = 0;
            while (!stop) {
                if (machine.interrupts[i] != seen) {
                    seen = machine.interrupts[i];
                    machine.shootdown.answer(cpu, i);
                }
                std::this_thread::yield();
            }
        });
    }
    Cpu cpu{machine, 0};
    const bool done = machine.shootdown.run(cpu, 0, 0xABC000, 5);
    const u32 first = machine.flushes[1];
    const u32 second = machine.flushes[2];
    stop = true;
    for (std::thread& other : others) {
        other.join();
    }
    CHECK(done);
    CHECK_EQ(first, 1u);
    CHECK_EQ(second, 1u);
    CHECK_EQ(machine.flushes[3].load(), 0u);
    for (u32 i = 0; i < 3; ++i) {
        CHECK_EQ(machine.last_virt[i].load(), 0xABC000u);
        CHECK_EQ(machine.last_pages[i].load(), 5u);
    }
    CHECK_EQ(machine.interrupts[0].load(), 0u);
    CHECK_EQ(machine.interrupts[1].load(), 1u);
    CHECK_EQ(machine.interrupts[2].load(), 1u);
    CHECK_EQ(machine.interrupts[3].load(), 0u);
    CHECK(!machine.shootdown.waiting(0).any());
}

void answering_with_nothing_asked_flushes_nothing() {
    Machine machine;
    Cpu cpu{machine, 2};
    machine.shootdown.answer(cpu, 2);
    CHECK_EQ(machine.flushes[2].load(), 0u);
    CHECK_EQ(cpu.irq_depth, 0u);
}

// Every CPU sends at once and none takes an interrupt, as when all of them
// have interrupts off: each must answer the others from inside its own wait.
// The CPUs are numbers first, first + step and so on.
void senders_with_interrupts_off_do_not_deadlock(u32 count, u32 first, u32 step, u32 rounds) {
    Machine machine(kManyCpus, 0);
    std::vector<u32> cpus;
    for (u32 i = 0; i < count; ++i) {
        cpus.push_back(first + i * step);
        machine.online.add(cpus[i]);
    }
    std::atomic<u32> finished{0};
    std::atomic<bool> failed{false};
    std::vector<std::thread> threads;
    for (const u32 self : cpus) {
        threads.emplace_back([&, self] {
            Cpu cpu{machine, self, true};
            for (u32 round = 0; round < rounds && !failed; ++round) {
                const u64 virt = static_cast<u64>(self) << 32 | round;
                if (!machine.shootdown.run(cpu, self, virt, round % 40 + 1)) {
                    failed = true;
                    break;
                }
                for (const u32 other : cpus) {
                    if (other != self && machine.done_of[other][self] != round + 1) {
                        failed = true;
                    }
                }
            }
            ++finished;
            while (finished != count) {
                machine.shootdown.answer(cpu, self);
                std::this_thread::yield();
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    CHECK(!failed);
    CHECK(!machine.out_of_order);
    CHECK(!machine.unbalanced);
    for (u32 receiver = 0; receiver < kManyCpus; ++receiver) {
        for (u32 sender = 0; sender < kManyCpus; ++sender) {
            const bool both =
                receiver != sender && machine.online.has(receiver) && machine.online.has(sender);
            CHECK_EQ(machine.done_of[receiver][sender].load(), both ? rounds : 0u);
        }
    }
}

// Each word of the set is asked, on both sides of its ends, and neither the
// sender nor one that is not online or no target.
void cpus_in_every_word_are_asked() {
    // Every CPU it interrupts answers there and then.
    struct Prompt : Cpu {
        void interrupt(u32 cpu) {
            Cpu::interrupt(cpu);
            Cpu other{machine, cpu};
            machine.shootdown.answer(other, cpu);
        }
    };
    const std::vector<u32> online = {0, 31, 32, 63, 64, 65, 127, 128, kManyCpus - 1};
    for (const u32 self : {0u, 63u, 64u, 128u}) {
        for (const bool all : {true, false}) {
            Machine machine(kManyCpus);
            for (const u32 cpu : online) {
                machine.online.add(cpu);
            }
            CoreSet targets;
            CHECK(targets.reserve(kManyCpus));
            for (const u32 cpu : {32u, 63u, 64u, 100u, 128u}) {
                targets.add(cpu);
            }
            Prompt cpu{{machine, self}};
            CHECK(machine.shootdown.run_on(cpu, self, all ? nullptr : &targets, 0x9000, 7));
            CHECK(!machine.shootdown.waiting(self).any());
            for (u32 other = 0; other < kManyCpus; ++other) {
                const bool asked = machine.online.has(other) && (all || targets.has(other));
                CHECK_EQ(machine.flushes[other].load(), asked ? 1u : 0u);
                CHECK_EQ(machine.interrupts[other].load(), asked && other != self ? 1u : 0u);
                CHECK_EQ(machine.last_virt[other].load(), asked ? 0x9000u : 0u);
            }
        }
    }
}

// The wait ends only once those in the last word have answered too, and those
// that did not are the ones named.
void a_silent_cpu_past_the_first_word_is_waited_for() {
    struct Impatient : Cpu {
        u32 polls = 0;
        void pause() {
            if (polls == 10) {
                Cpu other{machine, 3};
                machine.shootdown.answer(other, 3);
            } else if (polls == 20) {
                (void)machine.online.remove(70);
            }
        }
        bool timed_out() { return ++polls > 100; }
    };
    Machine machine(kManyCpus);
    for (const u32 cpu : {3u, 70u, 130u}) {
        machine.online.add(cpu);
    }
    Impatient cpu{{machine, 0}};
    CHECK(!machine.shootdown.run(cpu, 0, 0x2000, 1));
    CHECK_EQ(cpu.polls, 101u);
    const CoreSet& silent = machine.shootdown.waiting(0);
    CHECK(!silent.has(3));
    CHECK(silent.has(130));
}

void room_for_the_cpus_may_fail() {
    TlbShootdown shootdown;
    {
        const FailingMemory none(0);
        CHECK(!shootdown.reserve(100));
    }
    {
        const FailingMemory requests_only(1);
        CHECK(!shootdown.reserve(100));
    }
    CHECK(shootdown.reserve(100));
}


constexpr u32 kArrivals = 200000;
constexpr u32 kEarlierEntries = 4;

// A table entry a sender changes while another CPU comes online.
struct Arrival {
    TlbShootdown shootdown;
    // Plain words, reached through the built-ins: without optimisation a
    // std::atomic store is carried out as a sequentially consistent one.
    alignas(64) u64 entry = 0;
    alignas(64) CoreSet online{0b01};
    // Entries of the same change, written ahead of the one that is read: each
    // holds the later store back a little longer.
    struct alignas(64) Line {
        u64 value = 0;
    };
    Line earlier[kEarlierEntries]{};
    // The rounds each side has got to.
    alignas(64) std::atomic<u32> ready{0};
    alignas(64) std::atomic<u32> started{0};
    alignas(64) std::atomic<u32> arrived{0};
    alignas(64) std::atomic<u32> checked{0};
    // What the newcomer read from the entry.
    u64 read = 0;
};

// The sender's side, without a locked instruction of its own, which would
// order its memory accesses for it. It does not wait for the answer.
struct Sender {
    const CoreSet& mask;
    bool asked = false;

    u64 irq_save() { return 0; }
    void irq_restore(u64) {}
    const CoreSet& online() { return mask; }
    void flush(u64, u64) {}
    void interrupt(u32) { asked = true; }
    void start_wait() {}
    bool timed_out() { return true; }
    void pause() {}
};

void wait_for(const std::atomic<u32>& counter, u32 value) {
    for (u32 spins = 0; counter.load(std::memory_order_acquire) != value; ++spins) {
        if (spins > 10000) {
            std::this_thread::yield();
        }
    }
}

// Shifts the two sides against each other from round to round.
void stagger(u32 turns) {
    for (u32 i = 0; i < turns; ++i) {
        asm volatile("");
    }
}

// The newcomer enters the mask and then reads the entry; the sender changes
// the entry and then shoots down. One of the two must see what the other
// wrote, or the newcomer keeps the old mapping with nothing to drop it. A
// processor may let a load pass an earlier store, so only a full fence between
// the sender's change and its look at who is online ensures that.
// The newcomer's bit is in the first word of the set or in a later one, which
// the sender reads after the others.
void a_cpu_coming_online_is_asked_or_sees_the_change(u32 newcomer_cpu) {
    // On one processor the two sides never overlap, and the waits would crawl.
    if (std::thread::hardware_concurrency() < 2) {
        return;
    }
    Arrival arrival;
    CHECK(arrival.shootdown.reserve(newcomer_cpu + 1) && arrival.online.reserve(newcomer_cpu + 1));
    std::thread newcomer([&arrival, newcomer_cpu] {
        for (u32 round = 1; round <= kArrivals; ++round) {
            wait_for(arrival.checked, round - 1);
            // Writing the entry here keeps its line away from the sender,
            // whose store to it is then slow to leave.
            __atomic_store_n(&arrival.entry, u64{0}, __ATOMIC_RELAXED);
            for (Arrival::Line& line : arrival.earlier) {
                __atomic_store_n(&line.value, u64{0}, __ATOMIC_RELAXED);
            }
            arrival.online.put(newcomer_cpu, false);
            arrival.ready.store(round, std::memory_order_release);
            wait_for(arrival.started, round);
            stagger(round % 13);
            arrival.online.add(newcomer_cpu);
            arrival.read = __atomic_load_n(&arrival.entry, __ATOMIC_RELAXED);
            arrival.arrived.store(round, std::memory_order_release);
        }
    });
    u32 missed = 0;
    for (u32 round = 1; round <= kArrivals; ++round) {
        wait_for(arrival.ready, round);
        // The mask's line is near the sender, so that its look at it is quick.
        static_cast<void>(arrival.online.has(newcomer_cpu));
        Sender sender{arrival.online};
        arrival.started.store(round, std::memory_order_release);
        stagger(round % 251);
        for (Arrival::Line& line : arrival.earlier) {
            __atomic_store_n(&line.value, u64{1}, __ATOMIC_RELAXED);
        }
        __atomic_store_n(&arrival.entry, u64{1}, __ATOMIC_RELAXED);
        arrival.shootdown.run(sender, 0, 0x3000, 1);
        wait_for(arrival.arrived, round);
        if (!sender.asked && arrival.read == 0) {
            ++missed;
        }
        arrival.checked.store(round, std::memory_order_release);
    }
    newcomer.join();
    CHECK_EQ(missed, 0u);
}

void a_silent_cpu_ends_the_wait() {
    struct Impatient : Cpu {
        u32 polls = 0;
        bool timed_out() { return ++polls > 100; }
    };
    Machine machine(kCpus, 0b0011);
    Impatient cpu{{machine, 0}};
    CHECK(!machine.shootdown.run(cpu, 0, 0x2000, 1));
    CHECK_EQ(machine.shootdown.waiting(0).word(0), 0b0010u);
    CHECK_EQ(cpu.irq_depth, 0u);
}

// A processor that halts for good leaves the mask without answering, and the
// sender waits for the others only.
void a_cpu_that_goes_offline_is_not_waited_for() {
    struct Leaving : Cpu {
        u32 polls = 0;
        // CPU 2 answers at once, CPU 1 goes offline without an answer.
        void pause() {
            if (++polls == 3) {
                Cpu other{machine, 2};
                machine.shootdown.answer(other, 2);
                (void)machine.online.remove(1);
            }
        }
        bool timed_out() { return polls > 100; }
    };
    Machine machine(kCpus, 0b0111);
    Leaving cpu{{machine, 0}};
    CHECK(machine.shootdown.run(cpu, 0, 0x4000, 2));
    CHECK_EQ(cpu.polls, 3u);
    CHECK_EQ(machine.flushes[2].load(), 1u);
    CHECK_EQ(machine.flushes[1].load(), 0u);
}

}

int main() {
    a_lone_cpu_flushes_only_itself();
    only_the_targets_are_asked();
    an_offline_target_is_not_waited_for();
    a_target_that_sends_flushes_itself();
    every_online_cpu_has_flushed_when_run_returns();
    answering_with_nothing_asked_flushes_nothing();
    senders_with_interrupts_off_do_not_deadlock(4, 0, 1, kRounds);
    senders_with_interrupts_off_do_not_deadlock(4, 62, 1, kRounds);
    senders_with_interrupts_off_do_not_deadlock(20, 5, 7, kRounds / 10);
    cpus_in_every_word_are_asked();
    a_silent_cpu_past_the_first_word_is_waited_for();
    room_for_the_cpus_may_fail();
    a_silent_cpu_ends_the_wait();
    a_cpu_that_goes_offline_is_not_waited_for();
    a_cpu_coming_online_is_asked_or_sees_the_change(1);
    a_cpu_coming_online_is_asked_or_sees_the_change(130);
    return check::finish("test_tlb");
}
