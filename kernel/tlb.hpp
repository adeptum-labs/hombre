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

// Keeping the translation caches of all CPUs true to the page tables.
//
// The rule: any change that removes or narrows a present mapping (unmaps it,
// moves it to other memory, or takes away write or execute access) is followed
// by tlb_shootdown for the range, and only after that is the virtual address
// or the physical page used again. Every online CPU takes part, also one that
// never touched the range, since a CPU may fill its cache with any present
// mapping on its own. A mapping added where none was present needs no call:
// the CPU caches nothing for an entry that is not present.
//
// Only changes made while the boot CPU is still the only one may flush by
// themselves.

#pragma once

#include "../common/types.hpp"

namespace hombre {

class PhysAllocator;

// The requests CPUs make of each other to drop translations. Each sender has a
// place of its own, so senders take no lock and cannot hold each other up: one
// that waits for its answers carries out the others' requests meanwhile.
//
// Ops is the calling CPU's side of it:
//   u64 irq_save(); void irq_restore(u64);  its interrupt flag
//   u64 online();                           the online CPUs as of now, a bit
//                                           each
//   void flush(u64 virt, u64 pages);        drops its own translations
//   void interrupt(u32 cpu);                makes cpu call answer
//   void start_wait(); bool timed_out();    bounds the wait for the answers
//   void pause();                           one turn of that wait
template <u32 Cpus>
class TlbShootdown {
public:
    static_assert(Cpus <= 64, "a CPU is a bit of a u64");

    // Flushes the pages from virt on CPU self and on every other online CPU,
    // and returns true once all of them have, but for one that goes offline
    // meanwhile: that one uses no translation again. The caller may have
    // interrupts off, and is no interrupt handler: self has one request at a
    // time. False when the wait timed out; waiting(self) names the silent.
    //
    // Only the CPUs in targets flush, self among them only when it is a
    // target: for tables that only those CPUs use.
    template <typename Ops>
    bool run_on(Ops& ops, u32 self, u64 targets, u64 virt, u64 pages) {
        // The change to the tables is visible to all before the mask of online
        // CPUs is read, which a processor could otherwise do first: a CPU that
        // comes online unseen by this call therefore starts from the new
        // tables.
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        const u64 online = ops.online();
        const u64 own = u64{1} << self;
        if ((targets & own) != 0) {
            ops.flush(virt, pages);
        }
        const u64 others = online & targets & ~own;
        if (others == 0) {
            return true;
        }
        Request& request = requests_[self];
        request.virt = virt;
        request.pages = pages;
        __atomic_store_n(&request.pending, others, __ATOMIC_RELEASE);
        for (u32 cpu = 0; cpu < Cpus; ++cpu) {
            if ((others >> cpu & 1) != 0) {
                ops.interrupt(cpu);
            }
        }
        ops.start_wait();
        while ((waiting(self) & ops.online()) != 0) {
            answer(ops, self);
            if (ops.timed_out()) {
                return (waiting(self) & ops.online()) == 0;
            }
            ops.pause();
        }
        return true;
    }

    // Every online CPU flushes.
    template <typename Ops>
    bool run(Ops& ops, u32 self, u64 virt, u64 pages) {
        return run_on(ops, self, ~u64{0}, virt, pages);
    }

    // Carries out every request that waits for CPU self. For the shootdown
    // interrupt, and for a sender that waits.
    template <typename Ops>
    void answer(Ops& ops, u32 self) {
        // An interrupt in the middle would answer a request and leave this
        // call to acknowledge the sender's next one without flushing it.
        const u64 saved = ops.irq_save();
        const u64 bit = u64{1} << self;
        for (Request& request : requests_) {
            if ((__atomic_load_n(&request.pending, __ATOMIC_ACQUIRE) & bit) != 0) {
                ops.flush(request.virt, request.pages);
                __atomic_fetch_and(&request.pending, ~bit, __ATOMIC_RELEASE);
            }
        }
        ops.irq_restore(saved);
    }

    // The CPUs that have yet to answer sender's request.
    u64 waiting(u32 sender) const {
        return __atomic_load_n(&requests_[sender].pending, __ATOMIC_ACQUIRE);
    }

private:
    struct alignas(64) Request {
        u64 virt = 0;
        u64 pages = 0;
        u64 pending = 0;
    };

    Request requests_[Cpus]{};
};

// Drops the translations of the pages from virt on, on every online CPU, and
// returns when all have: the rule above says when. Hold no spin lock, and do
// not call from an interrupt handler; interrupts may be on or off. A CPU that
// does not answer ends in a panic.
void tlb_shootdown(u64 virt, u64 pages);

// As tlb_shootdown, for the CPUs in cpus only: for tables no other CPU
// uses, such as a program's private window. The library lock may be held:
// a CPU waiting for it answers through relax.
void tlb_shootdown_cpus(u64 cpus, u64 virt, u64 pages);

// What the shootdown interrupt does.
void tlb_answer();

// Checks at boot, after the other CPUs are online, that a remapping followed
// by a shootdown reaches every one of them, and that they can all send at
// once. Logs the outcome.
void tlb_self_test(PhysAllocator& pages, u64 direct_map_base);

}
