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

#include "usb_keyboard.hpp"

#include "apic.hpp"
#include "clock.hpp"

#include "../common/format.hpp"
#include "../common/irq_ring.hpp"
#include "../common/random.hpp"
#include "../common/serial.hpp"
#include "../common/spin_lock.hpp"
#include "boot_log.hpp"
#include "ehci.hpp"
#include "fault_test.hpp"
#include "pci.hpp"
#include "percpu.hpp"
#include "ps2.hpp"
#include "xhci.hpp"

namespace hombre {

namespace {

constexpr u32 kMaxControllers = 4;

constinit Xhci controllers[kMaxControllers];
constinit u32 active_controller = 0;
// How many of controllers[] usb_keyboard_start went through; the timer pumps
// those from the moment it is set.
constinit u32 controllers_started = 0;
constinit UsbStatus status = UsbStatus::NoController;
constinit char failure_text[64] = {};

struct KeyReport {
    u8 bytes[8];
};

struct MouseReport {
    u8 bytes[4];
};

// Filled by the interrupt, emptied by the polls, and by the boot
// processor's tick while a program has the keyboard's chip: the lock keeps
// those two takers apart, the tick only trying it.
constinit IrqRing<KeyReport, 16> key_reports{};
constinit IrqSpinLock<> key_takers{};
constinit IrqRing<MouseReport, 32> mouse_reports{};
// When a report was last queued, and whether the last keyboard one held a
// key or a modifier down.
constinit u64 input_last_us = 0;
constinit bool keys_held = false;

void note_key_report(const u8 report[8]) {
    bool held = false;
    for (u32 i = 0; i < 8; ++i) {
        held = held || report[i] != 0;
    }
    __atomic_store_n(&keys_held, held, __ATOMIC_RELAXED);
    __atomic_store_n(&input_last_us, clock_us(), __ATOMIC_RELAXED);
    // When a key goes down or up is a person's doing: the generator takes
    // the time.
    u64 value = 0;
    for (u32 i = 0; i < 8; ++i) {
        value = value << 8 | report[i];
    }
    random::add_event(random::Source::Input, value);
}

void note_mouse_report(const u8 report[4]) {
    __atomic_store_n(&input_last_us, clock_us(), __ATOMIC_RELAXED);
    const u32 value = static_cast<u32>(report[0]) | static_cast<u32>(report[1]) << 8 |
                      static_cast<u32>(report[2]) << 16 | static_cast<u32>(report[3]) << 24;
    random::add_event(random::Source::Input, value);
}

// The controller is the interrupt's from the moment the keyboard is ready.
volatile bool pumping = false;
volatile bool keyboard_lost = false;
// A PS/2 keyboard or mouse is attached beside any USB ones.
constinit bool ps2_keyboard = false;
constinit bool ps2_mouse = false;
constinit const char* last_message = nullptr;

void write_hex4(u32 value) {
    char text[5];
    const usize count = format_u64(text, sizeof(text), value, 16);
    for (usize i = count; i < 4; ++i) {
        serial::write_char('0');
    }
    serial::write(text);
}

void write_version(u16 version) {
    serial::write_dec(version >> 8);
    serial::write_char('.');
    serial::write_dec((version >> 4) & 0xFu);
    serial::write_dec(version & 0xFu);
}

void write_line(const char* message) {
    serial::write(message);
    serial::write_char('\n');
}

UsbResult publish(UsbStatus result, const char* message) {
    status = result;
    last_message = message;
    write_line(message);
    return UsbResult{result, message};
}

void check_mouse_lost() {
    Xhci::HidDevice& mouse = controllers[active_controller].mouse();
    if (mouse.state == Xhci::HidDevice::State::Lost) {
        mouse.state = Xhci::HidDevice::State::Absent;
        write_line("usb: mouse lost");
    }
}

// Builds the "usb: " line of a driver failure in `failure_text`, which then
// stays valid like any returned message.
const char* with_prefix(const char* error) {
    constexpr usize prefix = sizeof("usb: ") - 1;
    usize at = 0;
    for (; at < prefix; ++at) {
        failure_text[at] = "usb: "[at];
    }
    if (error != nullptr) {
        for (usize i = 0; error[i] != '\0' && at + 1 < sizeof(failure_text); ++i) {
            failure_text[at++] = error[i];
        }
    }
    failure_text[at] = '\0';
    return failure_text;
}

}

bool usb_quiesce() {
    pumping = false;
    asm volatile("" : : : "memory");
    bool stopped = true;
    for (Xhci& controller : controllers) {
        stopped = controller.quiesce() && stopped;
    }
    return ehci_quiesce() && stopped;
}

UsbResult usb_keyboard_start(MmioMapper& mmio, PhysAllocator& pages) {
    status = UsbStatus::NoController;
    active_controller = 0;

    if (!clock_init()) {
        return publish(UsbStatus::Failed, "usb: no usable clock");
    }

    PciAddress addresses[kMaxControllers];
    const u32 found = xhci_find(addresses, kMaxControllers);
    if (found == 0) {
        return publish(UsbStatus::NoController, "usb: no controller");
    }
    const u32 count = found < kMaxControllers ? found : kMaxControllers;
    bool controller_ready = false;
    bool keyboard = false;
    bool hub = false;
    const char* scan_failure = nullptr;
    const char* init_failure = nullptr;
    UsbResult keyboard_result{};
    // Every controller is brought up and scanned, for the storage devices on
    // it, even once one has the keyboard.
    for (u32 i = 0; i < count; ++i) {
        const char* error = nullptr;
        if (!controllers[i].init(addresses[i], mmio, pages, error)) {
            const char* reason = error != nullptr ? error : "controller init failed";
            serial::write("usb: ");
            serial::write(reason);
            serial::write_char('\n');
            if (init_failure == nullptr) {
                init_failure = reason;
            }
            // A controller that got as far as running is stopped again, so
            // nothing of it touches memory.
            controllers[i].quiesce();
            continue;
        }
        controller_ready = true;
        const u32 ids = pci_read32(addresses[i], kPciVendorOffset);
        serial::write("usb: xhci ");
        write_hex4(ids & 0xFFFFu);
        serial::write_char(':');
        write_hex4((ids >> 16) & 0xFFFFu);
        serial::write(" version ");
        write_version(controllers[i].version());
        serial::write(", ");
        serial::write_dec(controllers[i].port_count());
        serial::write(" ports, ");
        serial::write_dec(controllers[i].slot_count());
        serial::write(" slots, ");
        serial::write_dec(controllers[i].context_size());
        serial::write("-byte contexts, ");
        serial::write(controllers[i].addressing_64() ? "64-bit\n" : "32-bit\n");

        const char* port_error = nullptr;
        const Xhci::Scan scan = controllers[i].scan(pages, port_error);
        if (scan == Xhci::Scan::Keyboard && !keyboard) {
            keyboard = true;
            active_controller = i;
            keyboard_result = publish(UsbStatus::Ready, "usb: keyboard ready");
            if (controllers[i].mouse_present()) {
                write_line("usb: mouse ready");
            }
            asm volatile("" : : : "memory");
            pumping = true;
            continue;
        }
        if (scan == Xhci::Scan::OnlyHub) {
            hub = true;
        }
        if (scan == Xhci::Scan::Failed && scan_failure == nullptr) {
            scan_failure = port_error;
        }
    }
    __atomic_store_n(&controllers_started, count, __ATOMIC_RELEASE);
    if (keyboard) {
        return keyboard_result;
    }
    if (!controller_ready) {
        return publish(UsbStatus::Failed,
                       init_failure != nullptr ? with_prefix(init_failure)
                                               : "usb: controller init failed");
    }
    if (scan_failure != nullptr) {
        return publish(UsbStatus::Failed, with_prefix(scan_failure));
    }
    if (hub) {
        return publish(UsbStatus::OnlyHub,
                       "usb: only a hub is attached; hubs are not supported");
    }
    return publish(UsbStatus::NoKeyboard, "usb: no keyboard found");
}

u32 usb_storage_pipes(UsbPipe* out, u32 max) {
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    u32 stored = 0;
    for (u32 i = 0; i < started; ++i) {
        Xhci& controller = controllers[i];
        if (!controller.running()) {
            continue;
        }
        for (u32 n = 0; n < controller.storage_count() && stored < max; ++n) {
            if (controller.storage_pipe(n, out[stored])) {
                ++stored;
            }
        }
    }
    // The sticks on EHCI controllers come after those on xHCI ones.
    return stored + ehci_storage_pipes(out + stored, max - stored);
}

Xhci* usb_xhci_controller(u32 i) {
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    if (i >= started || !controllers[i].running()) {
        return nullptr;
    }
    return &controllers[i];
}

UsbStatus usb_keyboard_status() {
    return status;
}

UsbResult usb_keyboard_result() {
    return UsbResult{status, last_message != nullptr ? last_message : "usb: not started"};
}

void usb_deliver_release() {
    key_reports.push(KeyReport{});
    mouse_reports.push(MouseReport{});
    __atomic_store_n(&keys_held, false, __ATOMIC_RELAXED);
}

void usb_attach_ps2(bool keyboard, bool mouse, const char* keyboard_line) {
    ps2_mouse = mouse;
    if (keyboard) {
        ps2_keyboard = true;
        if (status != UsbStatus::Ready) {
            status = UsbStatus::Ready;
            last_message = keyboard_line;
        }
    }
}

bool usb_queue_key_report(const u8 report[8]) {
    boot_log::key_report(report);
    KeyReport item{};
    __builtin_memcpy(item.bytes, report, sizeof item.bytes);
    if (!key_reports.push(item)) {
        return false;
    }
    note_key_report(report);
    return true;
}

bool usb_queue_mouse_report(const u8 report[4]) {
    MouseReport item{};
    __builtin_memcpy(item.bytes, report, sizeof item.bytes);
    if (!mouse_reports.push(item)) {
        return false;
    }
    note_mouse_report(item.bytes);
    return true;
}

u64 usb_input_last_us() {
    return __atomic_load_n(&input_last_us, __ATOMIC_RELAXED);
}

bool usb_keys_held() {
    return __atomic_load_n(&keys_held, __ATOMIC_RELAXED);
}

namespace {

void pump_xhci(const UsbFilter* filter) {
    Xhci& controller = controllers[active_controller];
    for (u32 i = 0; i < xhci::ReportQueue::kCapacity; ++i) {
        KeyReport report{};
        const Xhci::KeyEvent event = controller.poll_keyboard(report.bytes);
        if (event == Xhci::KeyEvent::Lost) {
            keyboard_lost = true;
        }
        if (event != Xhci::KeyEvent::Report) {
            break;
        }
        // A report that finds the queue full is dropped, as the controller's
        // own queue drops one.
        if (filter == nullptr || filter->key(report.bytes)) {
            boot_log::key_report(report.bytes);
            if (key_reports.push(report)) {
                note_key_report(report.bytes);
            }
        }
    }
    for (u32 i = 0; i < xhci::ReportQueue::kCapacity; ++i) {
        u8 raw[xhci::ReportQueue::kMaxReport] = {};
        u32 length = 0;
        if (controller.poll_hid(controller.mouse(), raw, length) != Xhci::KeyEvent::Report) {
            break;
        }
        if (length >= 3 && (filter == nullptr || filter->mouse(raw, length))) {
            MouseReport report{};
            __builtin_memcpy(report.bytes, raw, length < 4 ? length : 4);
            if (mouse_reports.push(report)) {
                note_mouse_report(report.bytes);
            }
        }
    }
}

}

void usb_pump_from_interrupt(const UsbFilter* filter) {
    if (pumping) {
        pump_xhci(filter);
    }
    // The other controllers have no reports to hand on, but their events,
    // storage transfers and port changes, are taken off the ring too.
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    for (u32 i = 0; i < started; ++i) {
        if (!pumping || i != active_controller) {
            controllers[i].pump_events();
        }
    }
    ps2_pump(filter);
}

bool usb_failsafe_take_locks() {
    bool held = false;
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    for (u32 i = 0; i < started && i < kMaxControllers; ++i) {
        held = controllers[i].failsafe_take_locks() || held;
    }
    return held;
}

void usb_failsafe_drain() {
    // No task takes from the queues any more. A taker that stopped holding
    // their lock is gone, so it is not taken; the pops are counted, as the
    // queues' indices may be what failed.
    KeyReport key{};
    for (u32 i = 0; i < 64 && key_reports.pop(key); ++i) {
    }
    MouseReport mouse{};
    for (u32 i = 0; i < 64 && mouse_reports.pop(mouse); ++i) {
    }
}

#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 6
void usb_fault_test_hold_lock() {
    controllers[active_controller].fault_test_hold_lock();
}
#endif

void usb_failsafe_pump(const UsbFilter* filter) {
    usb_failsafe_drain();
#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 6
    fault_test_spot(FaultSpot::Usb);
#endif
    if (pumping) {
        pump_xhci(filter);
    }
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    for (u32 i = 0; i < started; ++i) {
        if (!pumping || i != active_controller) {
            controllers[i].pump_events();
        }
    }
}

bool usb_keyboard_poll(u8 report[8]) {
    if (status != UsbStatus::Ready) {
        return false;
    }
    // Without the timer nothing else pumps.
    if (!apic_active()) {
        usb_pump_from_interrupt(nullptr);
    }
    check_mouse_lost();
    KeyReport next{};
    const u64 saved = key_takers.lock(this_cpu().cpu_id);
    const bool taken = key_reports.pop(next);
    key_takers.unlock(saved);
    if (taken) {
        __builtin_memcpy(report, next.bytes, sizeof next.bytes);
        return true;
    }
    __builtin_memset(report, 0, sizeof next.bytes);
    if (keyboard_lost && !ps2_keyboard) {
        publish(UsbStatus::Failed, "usb: keyboard lost");
    }
    return false;
}

bool usb_keyboard_take_from_interrupt(u8 report[8]) {
    if (status != UsbStatus::Ready) {
        return false;
    }
    KeyReport next{};
    u64 saved = 0;
    if (!key_takers.try_lock(this_cpu().cpu_id, saved)) {
        return false;
    }
    const bool taken = key_reports.pop(next);
    key_takers.unlock(saved);
    if (taken) {
        __builtin_memcpy(report, next.bytes, sizeof next.bytes);
    }
    return taken;
}

void usb_keyboard_drain() {
    u8 report[8] = {};
    while (usb_keyboard_poll(report)) {
    }
    u8 mouse_report[4] = {};
    while (usb_mouse_poll(mouse_report)) {
    }
}

bool usb_key_waiting() {
    return !key_reports.empty();
}

bool usb_mouse_present() {
    check_mouse_lost();
    return ps2_mouse || controllers[active_controller].mouse_present();
}

bool usb_mouse_waiting() {
    return !mouse_reports.empty();
}

bool usb_mouse_poll(u8 report[4]) {
    usb_mouse_service();
    return usb_mouse_take(report);
}

void usb_mouse_service() {
    if (!apic_active()) {
        usb_pump_from_interrupt(nullptr);
    }
    check_mouse_lost();
}

bool usb_mouse_take(u8 report[4]) {
    __builtin_memset(report, 0, 4);
    MouseReport next{};
    if (!mouse_reports.pop(next)) {
        return false;
    }
    __builtin_memcpy(report, next.bytes, sizeof next.bytes);
    return true;
}

}
