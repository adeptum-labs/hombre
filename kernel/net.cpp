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

#include "net.hpp"

#include "../common/net/net_settings.hpp"
#include "../common/net/net_stack.hpp"
#include "../common/net/port.hpp"
#include "../common/net/sockets.hpp"
#include "../common/serial.hpp"
#include "bcm57xx.hpp"
#include "boot_store.hpp"
#include "clock.hpp"
#include "monitor.hpp"
#include "nx.hpp"
#include "panic.hpp"
#include "percpu.hpp"
#include "virtio_net.hpp"

namespace hombre {

namespace {

constexpr u64 kPageBytes = 4096;

constinit VirtioNet virtio_card;
constinit Bcm57xx bcm_card;

// The stack's lock: 0 when free, else the holder's CPU number plus one. A
// tick that finds it held skips its round; a task waits for it.
constinit u32 lock_owner = 0;
constinit bool running = false;
constinit bool has_card = false;
// The interrupt flag of the task that holds the lock.
constinit u64 held_flags = 0;
constinit u64 last_activity_us = 0;
constinit u64 seen_rx_frames = 0;
constinit u64 seen_tx_frames = 0;
constinit u32 seen_address = 0;
constinit bool has_rdrand = false;

// The mailbox and the published state are written and read only on the boot
// CPU with interrupts off: by the tick, where the network and the monitor run
// one after the other, so they need no lock.
constinit bool request_waiting = false;
constinit net::IfaceSettings requested{};
constinit MonitorNetwork published{};

// Settings in force that the boot stick does not hold yet, handed from the
// tick to the disk poll, which may run on another CPU. The count is odd while
// the tick writes, so a reader that sees it odd or changed tries again later.
constinit u32 unsaved_seq = 0;
constinit net::IfaceSettings unsaved{};
constinit u32 saved_seq = 0;
// The file's text as read, so that lines this kernel does not know are kept.
constinit settings::Text stored_text{};

constinit u64 random_state = 0;

void hand_over_for_saving(const net::IfaceSettings& settings) {
    __atomic_store_n(&unsaved_seq, unsaved_seq + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    unsaved = settings;
    __atomic_store_n(&unsaved_seq, unsaved_seq + 1, __ATOMIC_RELEASE);
}

bool try_lock() {
    u32 free = 0;
    return __atomic_compare_exchange_n(&lock_owner, &free, this_cpu().cpu_id + 1, false,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

void unlock() {
    __atomic_store_n(&lock_owner, 0u, __ATOMIC_RELEASE);
}

bool core_locked() {
    return __atomic_load_n(&lock_owner, __ATOMIC_RELAXED) == this_cpu().cpu_id + 1;
}

// The processor's own random number, or 0 when it has none to give now.
u32 hardware_random() {
    for (u32 attempt = 0; has_rdrand && attempt < 10; ++attempt) {
        u32 value = 0;
        u8 ready = 0;
        asm volatile("rdrand %0; setc %1" : "=r"(value), "=qm"(ready) : : "cc");
        if (ready != 0) {
            return value;
        }
    }
    return 0;
}

// xorshift64* mixed with the processor's generator, for DHCP and DNS ids, port
// numbers and TCP sequence numbers. Not for keys.
u32 random32() {
    random_state ^= random_state >> 12;
    random_state ^= random_state << 25;
    random_state ^= random_state >> 27;
    return static_cast<u32>((random_state * 2685821657736338717ull) >> 32) ^ hardware_random();
}

void stack_failed(const char* message, const char* file, int line) {
    panic_begin();
    serial::write("net: ");
    serial::write(message);
    serial::write(" at ");
    serial::write(file);
    serial::write(":");
    serial::write_dec(static_cast<u32>(line));
    serial::write("\n");
    panic();
}

// The first wired card that a driver takes: QEMU's virtio-net, then the
// Broadcom controller of real machines.
bool start_wired_card(PhysAllocator& pages, MmioMapper& mmio, net::NetDevice& out) {
    PciAddress address{};
    if (virtio_net_find(address) && virtio_card.init(address, mmio, pages)) {
        out = virtio_card.device();
        return true;
    }
    if (bcm57xx_find(address) && bcm_card.init(address, mmio, pages)) {
        out = bcm_card.device();
        return true;
    }
    return false;
}

void publish() {
    net::IfaceStatus status[net::kIfaceCount];
    net::stack_status(status);
    published.wired = status[static_cast<u32>(net::Iface::Wired)];
    published.wired_settings = net::stack_settings(net::Iface::Wired);
}

u64 interrupts_off() {
    u64 flags;
    asm volatile("pushfq; popq %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

void interrupts_back(u64 flags) {
    asm volatile("pushq %0; popfq" : : "r"(flags) : "memory", "cc");
}

}

namespace {

// Notes when frames or socket events last moved, and tells the sockets when
// the wired address changes. On the boot CPU with the lock held.
void note_activity() {
    const net::IfaceStatus& wired = published.wired;
    if (wired.rx_frames != seen_rx_frames || wired.tx_frames != seen_tx_frames ||
        net::sock::changes_waiting()) {
        seen_rx_frames = wired.rx_frames;
        seen_tx_frames = wired.tx_frames;
        __atomic_store_n(&last_activity_us, clock_us(), __ATOMIC_RELAXED);
    }
    if (wired.address != seen_address) {
        seen_address = wired.address;
        net::sock::note_address_change();
    }
}

void start_sockets(PhysAllocator& pages) {
    const u64 count = (net::sock::kPoolBytes + kPageBytes - 1) / kPageBytes;
    const u64 phys = pages.alloc_pages(count);
    if (phys == 0 ||
        !net::sock::init(pages.to_ptr(phys), net::sock::kPoolBytes,
                         net::sock::StackLock{&net_stack_enter, &net_stack_leave, nullptr})) {
        serial::write("net: no memory for sockets\n");
    }
}

}

void net_start(const BootInfo& info, PhysAllocator& pages, MmioMapper& mmio) {
    net::NetDevice device{};
    has_card = start_wired_card(pages, mmio, device);
    if (!has_card) {
        serial::write("net: no wired card\n");
    }

    const u64 heap_pages = (net::kLwipHeapBytes + kPageBytes - 1) / kPageBytes;
    const u64 heap_phys = pages.alloc_pages(heap_pages);
    if (heap_phys == 0) {
        serial::write("net: no memory for the stack\n");
        virtio_card.quiesce();
        bcm_card.quiesce();
        return;
    }

    u32 eax = 0;
    u32 ebx = 0;
    u32 ecx = 0;
    u32 edx = 0;
    nx::cpuid(1, eax, ebx, ecx, edx);
    has_rdrand = (ecx & (1u << 30)) != 0;
    random_state = __builtin_ia32_rdtsc() ^ (clock_us() << 32);
    for (u32 i = 0; has_card && i < net::kMacBytes; ++i) {
        random_state = random_state * 31 + device.mac[i];
    }
    random_state |= 1;
    net::set_port_hooks(net::PortHooks{&clock_us, &random32, &stack_failed, &core_locked,
                                       &monitor_log});

    net::NetSettings settings{};
    if (has_card) {
        boot_store_open(info, pages, stored_text);
        net::load_settings(stored_text, settings);
    }

    // The stack logs through the interrupt's queue, so the tick stays out
    // while the first lines go into it.
    bool started = false;
    const u64 flags = interrupts_off();
    if (try_lock()) {
        if (net::stack_init(pages.to_ptr(heap_phys), net::kLwipHeapBytes) &&
            (!has_card || net::stack_attach(net::Iface::Wired, device, settings.wired))) {
            if (has_card) {
                publish();
            }
            started = true;
            __atomic_store_n(&running, true, __ATOMIC_RELEASE);
        }
        unlock();
    }
    interrupts_back(flags);
    if (!started) {
        return;
    }
    if (!has_card) {
        serial::write("net: loopback only\n");
    }
    start_sockets(pages);
}

// The wait is short: the lock is held only by the boot CPU's tick or by
// another task inside one socket call, each with interrupts off and never
// sleeping, so it lasts at most one poll of the stack.
bool net_stack_enter(void*) {
    const u64 flags = interrupts_off();
    while (__atomic_load_n(&running, __ATOMIC_ACQUIRE)) {
        if (try_lock()) {
            held_flags = flags;
            return true;
        }
        __builtin_ia32_pause();
    }
    interrupts_back(flags);
    return false;
}

void net_stack_leave(void*) {
    const u64 flags = held_flags;
    unlock();
    interrupts_back(flags);
}

u64 net_last_activity_us() {
    return __atomic_load_n(&last_activity_us, __ATOMIC_RELAXED);
}

void net_tick() {
    if (!__atomic_load_n(&running, __ATOMIC_ACQUIRE) || !try_lock()) {
        return;
    }
    if (request_waiting) {
        request_waiting = false;
        if (has_card) {
            net::stack_configure(net::Iface::Wired, requested);
            hand_over_for_saving(net::stack_settings(net::Iface::Wired));
        }
    }
    net::stack_poll();
    if (has_card) {
        publish();
    }
    note_activity();
    unlock();
}

void net_poll_save() {
    const u32 seq = __atomic_load_n(&unsaved_seq, __ATOMIC_ACQUIRE);
    if (seq == saved_seq || (seq & 1) != 0) {
        return;
    }
    const net::NetSettings settings{unsaved};
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&unsaved_seq, __ATOMIC_RELAXED) != seq) {
        return;
    }
    saved_seq = seq;
    if (boot_store_state() == BootStoreState::Stick &&
        net::store_settings(settings, stored_text)) {
        boot_store_save(stored_text);
    }
}

bool net_quiesce() {
    __atomic_store_n(&running, false, __ATOMIC_RELEASE);
    // A holder on a stopped CPU never lets go, so the lock is simply taken.
    __atomic_store_n(&lock_owner, this_cpu().cpu_id + 1, __ATOMIC_RELEASE);
    const bool virtio_stopped = virtio_card.quiesce();
    return bcm_card.quiesce() && virtio_stopped;
}

void net_snapshot(MonitorNetwork& out) {
    out = published;
    out.saved_on_stick = boot_store_state() == BootStoreState::Stick;
    out.save_failures = boot_store_failures();
}

void net_request(const MonitorRequest& request) {
    if (request.iface != static_cast<u8>(net::Iface::Wired)) {
        return;
    }
    requested = request.net;
    request_waiting = true;
}

}
