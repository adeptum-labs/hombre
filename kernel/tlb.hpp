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

#include "../common/core_set.hpp"
#include "../common/per_core.hpp"
#include "../common/types.hpp"

namespace hombre {

class PhysAllocator;

// The requests CPUs make of each other to drop translations. Each sender has a
// place of its own, so senders take no lock and cannot hold each other up: one
// that waits for its answers carries out the others' requests meanwhile.
//
// The CPUs asked, and those online, may take several words to hold, which are
// read and written one after another. That is as good as one look at them
// all, since each CPU is a matter of its own bit:
// - A CPU that comes online sets its bit and then drops its translations. The
//   sender changed the tables before it reads the first of the words, so
//   where it does not see the bit, the CPU started from the new tables.
// - A CPU asked finds its bit only once the request is written, since each
//   word is stored with release after it.
// - While a request waits its bits are only cleared, and an online CPU's bit
//   is cleared once, when it halts for good. A word that has none left to
//   wait for therefore stays so while the next is read.
//
// Ops is the calling CPU's side of it:
//   u64 irq_save(); void irq_restore(u64);  its interrupt flag
//   const CoreSet& online();                the online CPUs
//   void flush(u64 virt, u64 pages);        drops its own translations
//   void interrupt(u32 cpu);                makes cpu call answer
//   void start_wait(); bool timed_out();    bounds the wait for the answers
//   void pause();                           one turn of that wait
class TlbShootdown {
public:
    // Makes room for the CPUs below count; without it there is CPU 0 alone.
    // False when there is no memory. Before any other CPU is online.
    bool reserve(u32 count) {
        if (!requests_.reserve(count)) {
            return false;
        }
        for (u32 cpu = 0; cpu < requests_.size(); ++cpu) {
            if (!requests_[cpu].pending.reserve(count)) {
                return false;
            }
        }
        return true;
    }

    // Flushes the pages from virt on CPU self and on every other online CPU,
    // and returns true once all of them have, but for one that goes offline
    // meanwhile: that one uses no translation again. The caller may have
    // interrupts off, and is no interrupt handler: self has one request at a
    // time. False when the wait timed out; waiting(self) names the silent.
    //
    // Only the CPUs in targets flush, self among them only when it is a
    // target: for tables that only those CPUs use. nullptr stands for all.
    template <typename Ops>
    bool run_on(Ops& ops, u32 self, const CoreSet* targets, u64 virt, u64 pages) {
        // The change to the tables is visible to all before the set of online
        // CPUs is read, which a processor could otherwise do first: a CPU that
        // comes online unseen by this call therefore starts from the new
        // tables.
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        const CoreSet& online = ops.online();
        if (targets == nullptr || targets->has(self)) {
            ops.flush(virt, pages);
        }
        Request& request = requests_[self];
        bool asked = false;
        for (u32 w = 0; w < request.pending.words(); ++w) {
            u64 others = online.word(w) & (targets != nullptr ? targets->word(w) : ~u64{0});
            if (w == self / CoreSet::kWordBits) {
                others &= ~(u64{1} << self % CoreSet::kWordBits);
            }
            if (others == 0) {
                continue;
            }
            if (!asked) {
                asked = true;
                request.virt = virt;
                request.pages = pages;
            }
            request.pending.set_word(w, others);
            CoreSet::for_each_in(w, others, [&](u32 cpu) { ops.interrupt(cpu); });
        }
        if (!asked) {
            return true;
        }
        ops.start_wait();
        while (unanswered(ops, self)) {
            answer(ops, self);
            if (ops.timed_out()) {
                return !unanswered(ops, self);
            }
            ops.pause();
        }
        return true;
    }

    // Every online CPU flushes.
    template <typename Ops>
    bool run(Ops& ops, u32 self, u64 virt, u64 pages) {
        return run_on(ops, self, nullptr, virt, pages);
    }

    // Carries out every request that waits for CPU self. For the shootdown
    // interrupt, and for a sender that waits.
    template <typename Ops>
    void answer(Ops& ops, u32 self) {
        // An interrupt in the middle would answer a request and leave this
        // call to acknowledge the sender's next one without flushing it.
        const u64 saved = ops.irq_save();
        for (u32 sender = 0; sender < requests_.size(); ++sender) {
            Request& request = requests_[sender];
            if (request.pending.has(self)) {
                ops.flush(request.virt, request.pages);
                (void)request.pending.remove(self);
            }
        }
        ops.irq_restore(saved);
    }

    // The CPUs that have yet to answer sender's request.
    const CoreSet& waiting(u32 sender) const { return requests_[sender].pending; }

private:
    struct alignas(64) Request {
        u64 virt = 0;
        u64 pages = 0;
        CoreSet pending;
    };

    // Whether a CPU that is still online has yet to answer sender's request.
    template <typename Ops>
    bool unanswered(Ops& ops, u32 sender) const {
        const CoreSet& pending = requests_[sender].pending;
        for (u32 w = 0; w < pending.words(); ++w) {
            if (const u64 bits = pending.word(w); bits != 0 && (bits & ops.online().word(w)) != 0) {
                return true;
            }
        }
        return false;
    }

    PerCore<Request> requests_;
};

// Makes room for the requests of the CPUs below count. False when there is no
// memory. Before any other CPU is online.
bool tlb_reserve(u32 count);

// Drops the translations of the pages from virt on, on every online CPU, and
// returns when all have: the rule above says when. Hold no spin lock, and do
// not call from an interrupt handler; interrupts may be on or off. A CPU that
// does not answer ends in a panic.
void tlb_shootdown(u64 virt, u64 pages);

// As tlb_shootdown, for the CPUs in cpus only: for tables no other CPU
// uses, such as a program's private window. The library lock may be held:
// a CPU waiting for it answers through relax.
void tlb_shootdown_cpus(const CoreSet& cpus, u64 virt, u64 pages);

// What the shootdown interrupt does.
void tlb_answer();

// Checks at boot, after the other CPUs are online, that a remapping followed
// by a shootdown reaches every one of them, and that they can all send at
// once. Logs the outcome.
void tlb_self_test(PhysAllocator& pages, u64 direct_map_base);

}
