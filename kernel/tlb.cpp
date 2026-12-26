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

#include "tlb.hpp"

#include "../common/paging.hpp"
#include "../common/per_core.hpp"
#include "../common/serial.hpp"
#include "apic.hpp"
#include "clock.hpp"
#include "page_alloc.hpp"
#include "panic.hpp"
#include "percpu.hpp"
#include "smp.hpp"

namespace hombre {

namespace {

constexpr u64 kPageBytes = 4096;
// Above this many pages, dropping every translation is cheaper than one
// invlpg a page. The kernel maps nothing as global, which a CR3 load keeps.
constexpr u64 kFullFlushPages = 32;
// Long enough for a processor that the machine's host holds up for a while.
constexpr u64 kAnswerWaitUs = 1000000;

constinit TlbShootdown shootdown;

class LocalCpu {
public:
    u64 irq_save() { return hombre::irq_save(); }
    void irq_restore(u64 saved) { hombre::irq_restore(saved); }
    const CoreSet& online() { return smp_online_cpus(); }

    void flush(u64 virt, u64 pages) {
        if (pages > kFullFlushPages) {
            flush_all();
            return;
        }
        for (u64 i = 0; i < pages; ++i) {
            asm volatile("invlpg (%0)" : : "r"(virt + i * kPageBytes) : "memory");
        }
    }

    void interrupt(u32 cpu_id) {
        if (const PerCpu* cpu = smp_cpu(cpu_id); cpu != nullptr) {
            apic_send_ipi(cpu->apic_id, kIpiTlbVector);
        }
    }

    void start_wait() { end_ = local_deadline_in_us(kAnswerWaitUs); }
    bool timed_out() { return expired(end_); }
    void pause() { asm volatile("pause"); }

    static void flush_all() {
        u64 cr3;
        asm volatile("mov %%cr3, %0" : "=r"(cr3));
        asm volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
    }

private:
    LocalDeadline end_{};
};

// On the CPUs in cpus, or on all of them with nullptr.
void shoot_down(const CoreSet* cpus, u64 virt, u64 pages) {
    if (pages == 0) {
        return;
    }
    LocalCpu cpu;
    const u32 self = this_cpu().cpu_id;
    if (!shootdown.run_on(cpu, self, cpus, virt, pages)) {
        panic_begin();
        serial::write("tlb: no answer from cpu");
        shootdown.waiting(self).for_each([](u32 silent) {
            serial::write(" ");
            serial::write_dec(silent);
        });
        serial::write("\n");
        panic();
    }
}

// The self-test maps one 2 MiB page at a window of its own, PML4 index 387,
// first to one run of memory and then to another.
constexpr u64 kTestWindow = 0xFFFFC18000000000ull;
constexpr u64 kTestPages = paging_detail::large_page_size / kPageBytes;
constexpr u64 kFirstMark = 0x1111111111111111ull;
constexpr u64 kSecondMark = 0x2222222222222222ull;
constexpr u32 kStressRounds = 200;
// With more CPUs than this fewer rounds do: every one of them interrupts all
// the others in each.
constexpr u32 kStressCpus = 32;
constexpr u64 kCallWaitUs = 1000000;

// What each CPU read through the window.
constinit PerCore<u64> seen;

void read_window(void*) {
    seen[this_cpu().cpu_id] = *reinterpret_cast<const volatile u64*>(kTestWindow);
}

// Sends shootdowns with interrupts off, so that CPUs doing this together get
// on only by answering each other while they wait.
void send_many(void*) {
    const u32 cpus = smp_cpu_count();
    const u32 rounds =
        cpus > kStressCpus ? kStressRounds * kStressCpus / cpus + 1 : kStressRounds;
    for (u32 i = 0; i < rounds; ++i) {
        const u64 saved = irq_save();
        tlb_shootdown(kTestWindow, 1);
        irq_restore(saved);
    }
}

// Runs fn on every online CPU, the calling boot CPU last, and waits for all.
bool run_everywhere(void (*fn)(void*)) {
    for (u32 cpu_id = 1; cpu_id < smp_cpu_count(); ++cpu_id) {
        if (smp_cpu(cpu_id) != nullptr && !smp_start_call(cpu_id, fn, nullptr)) {
            return false;
        }
    }
    fn(nullptr);
    return smp_wait_calls(kCallWaitUs);
}

bool every_cpu_reads(u64 mark) {
    seen.clear();
    if (!run_everywhere(&read_window)) {
        return false;
    }
    for (u32 cpu_id = 0; cpu_id < smp_cpu_count(); ++cpu_id) {
        if (smp_cpu(cpu_id) != nullptr && seen[cpu_id] != mark) {
            serial::write("smp: tlb test: cpu ");
            serial::write_dec(cpu_id);
            serial::write(" read the old page\n");
            return false;
        }
    }
    return true;
}

u64 alloc_table_page(void* ctx) {
    return static_cast<PhysAllocator*>(ctx)->alloc_pages(1);
}

u64* table_page_ptr(void* ctx, u64 phys) {
    return reinterpret_cast<u64*>(static_cast<PhysAllocator*>(ctx)->to_ptr(phys));
}

// Maps the window to `first`, then moves it to `second` and back, with the
// invlpg and the full flush one each, the latter with interrupts off.
bool remap_and_check(PhysAllocator& pages, u64 first, u64 second) {
    u64 cr3;
    asm volatile("mov %%cr3, %0" : "=r"(cr3));
    const PageAllocator table_pages{&alloc_table_page, &table_page_ptr, &pages};
    const u64 root = cr3 & paging_detail::table_addr_mask;
    PageTables tables = PageTables::adopt(table_pages, root);
    if (!tables.map_2m(kTestWindow, first, paging_detail::large_page_size,
                       Present | NoExecute)) {
        return false;
    }
    u64* entry = paging_detail::find_pd_slot(table_pages, root, kTestWindow);
    const u64 first_entry = *entry;
    const u64 second_entry = (first_entry & ~paging_detail::large_addr_mask) | second;

    bool ok = every_cpu_reads(kFirstMark);
    if (ok) {
        __atomic_store_n(entry, second_entry, __ATOMIC_RELEASE);
        tlb_shootdown(kTestWindow, 1);
        ok = every_cpu_reads(kSecondMark);
    }
    if (ok) {
        const u64 saved = irq_save();
        __atomic_store_n(entry, first_entry, __ATOMIC_RELEASE);
        tlb_shootdown(kTestWindow, kTestPages);
        irq_restore(saved);
        ok = every_cpu_reads(kFirstMark);
    }
    ok = ok && run_everywhere(&send_many);
    __atomic_store_n(entry, u64{0}, __ATOMIC_RELEASE);
    tlb_shootdown(kTestWindow, kTestPages);
    return ok;
}

}

bool tlb_reserve(u32 count) {
    return shootdown.reserve(count) && seen.reserve(count);
}

void tlb_shootdown_cpus(const CoreSet& cpus, u64 virt, u64 pages) {
    shoot_down(&cpus, virt, pages);
}

void tlb_shootdown(u64 virt, u64 pages) {
    shoot_down(nullptr, virt, pages);
}

void tlb_answer() {
    LocalCpu cpu;
    shootdown.answer(cpu, this_cpu().cpu_id);
}

void tlb_self_test(PhysAllocator& pages, u64 direct_map_base) {
    const u64 first = pages.alloc_pages_aligned(kTestPages, kTestPages);
    const u64 second = pages.alloc_pages_aligned(kTestPages, kTestPages);
    if (first == 0 || second == 0) {
        serial::write("smp: tlb test: no memory\n");
    } else {
        *reinterpret_cast<volatile u64*>(direct_map_base + first) = kFirstMark;
        *reinterpret_cast<volatile u64*>(direct_map_base + second) = kSecondMark;
        serial::write(remap_and_check(pages, first, second) ? "smp: tlb test ok\n"
                                                            : "smp: tlb test failed\n");
    }
    // A run that was not allocated is address 0, which free_pages ignores.
    pages.free_pages(first, kTestPages);
    pages.free_pages(second, kTestPages);
}

}
