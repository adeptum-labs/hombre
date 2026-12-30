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
#include "devlink_input.hpp"

#include "../common/format.hpp"
#include "../common/hid_merge.hpp"
#include "../common/irq_ring.hpp"
#include "../common/poll_gate.hpp"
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
constexpr u32 kSourcesPerController = 8;
static_assert(kSourcesPerController == Xhci::kMaxHid);
static_assert(kMaxControllers * kSourcesPerController <= 32);
static_assert(1 + kMaxControllers * kSourcesPerController <= hid::kMergeSources);

constinit Xhci controllers[kMaxControllers];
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
constinit hid::KeyboardMerge keyboard_merge{};
constinit hid::MouseMerge mouse_merge{};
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
constinit PollGate ps2_gate{};
// A PS/2 keyboard or mouse is attached beside any USB ones.
constinit bool ps2_keyboard = false;
constinit bool ps2_mouse = false;
// The dev link plays a keyboard and a mouse beside the USB ones.
constinit bool link_present = false;
constinit bool input_keyboard = false;
// Sources with a keyboard or mouse entry at the last input change.
constinit u32 keyboard_sources = 0;
constinit u32 mouse_sources = 0;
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
    const char* scan_failure = nullptr;
    const char* init_failure = nullptr;
    // Every controller is brought up and scanned, for the storage devices on
    // it, before input is reported.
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
        if (scan == Xhci::Scan::Failed && scan_failure == nullptr) {
            scan_failure = port_error;
        }
    }
    __atomic_store_n(&controllers_started, count, __ATOMIC_RELEASE);
    bool usb_keyboard = false;
    bool usb_mouse = false;
    u32 new_keyboards = 0;
    u32 new_mice = 0;
    for (u32 i = 0; i < count; ++i) {
        Xhci& controller = controllers[i];
        usb_keyboard = usb_keyboard || controller.has_keyboard();
        usb_mouse = usb_mouse || controller.has_mouse();
        for (u32 e = 0; e < Xhci::kMaxHid; ++e) {
            const u8 protocol = controller.hid_protocol(e);
            const u32 bit = 1u << (i * kSourcesPerController + e);
            if (protocol == xhci::kKeyboardProtocol) {
                new_keyboards |= bit;
            } else if (protocol == xhci::kMouseProtocol) {
                new_mice |= bit;
            }
        }
    }
    keyboard_sources = new_keyboards;
    mouse_sources = new_mice;
    input_keyboard = usb_keyboard;
    asm volatile("" : : : "memory");
    pumping = usb_keyboard || usb_mouse;
    UsbResult keyboard_result{};
    if (usb_keyboard) {
        keyboard_result = publish(UsbStatus::Ready, "usb: keyboard ready");
    }
    if (usb_mouse) {
        write_line("usb: mouse ready");
    }
    if (usb_keyboard) {
        return keyboard_result;
    }
    if (usb_mouse) {
        return publish(UsbStatus::NoKeyboard, "usb: no keyboard found");
    }
    if (!controller_ready) {
        return publish(UsbStatus::Failed,
                       init_failure != nullptr ? with_prefix(init_failure)
                                               : "usb: controller init failed");
    }
    if (scan_failure != nullptr) {
        return publish(UsbStatus::Failed, with_prefix(scan_failure));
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

bool usb_keyboard_possible() {
    if (status == UsbStatus::Ready) {
        return true;
    }
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    for (u32 i = 0; i < started; ++i) {
        if (controllers[i].running()) {
            return true;
        }
    }
    return false;
}

UsbResult usb_keyboard_result() {
    return UsbResult{status, last_message != nullptr ? last_message : "usb: not started"};
}

void usb_deliver_release() {
    keyboard_merge.clear();
    mouse_merge.clear();
    key_reports.push(KeyReport{});
    mouse_reports.push(MouseReport{});
    __atomic_store_n(&keys_held, false, __ATOMIC_RELAXED);
}

void usb_attach_ps2(bool keyboard, bool mouse, const char* keyboard_line) {
    ps2_mouse = mouse;
    if (keyboard) {
        ps2_keyboard = true;
        input_keyboard = true;
        if (status != UsbStatus::Ready) {
            status = UsbStatus::Ready;
            last_message = keyboard_line;
        }
    }
}

// The link counts as a keyboard from its first input on. A hotplug scan in a
// task may have stored "no keyboard" just after the link attached, so the
// pump sets this right again whenever it is out of step.
static void assert_link_keyboard() {
    input_keyboard = true;
    if (status != UsbStatus::Ready) {
        status = UsbStatus::Ready;
        last_message = "devlink: keyboard over the link";
    }
}

void usb_attach_link() {
    if (__atomic_load_n(&link_present, __ATOMIC_ACQUIRE)) {
        return;
    }
    __atomic_store_n(&link_present, true, __ATOMIC_RELEASE);
    assert_link_keyboard();
}

bool usb_queue_key_report_from(u32 source, const u8 report[8]) {
    boot_log::key_report(report);
    u8 merged[8] = {};
    keyboard_merge.update(source, report, merged);
    KeyReport item{};
    __builtin_memcpy(item.bytes, merged, sizeof item.bytes);
    if (!key_reports.push(item)) {
        return false;
    }
    note_key_report(merged);
    return true;
}

bool usb_queue_key_report(const u8 report[8]) {
    return usb_queue_key_report_from(hid::kPs2Source, report);
}

bool usb_queue_mouse_report_from(u32 source, const u8 report[4]) {
    u8 merged[4] = {};
    mouse_merge.update(source, report, merged);
    MouseReport item{};
    __builtin_memcpy(item.bytes, merged, sizeof item.bytes);
    if (!mouse_reports.push(item)) {
        return false;
    }
    note_mouse_report(item.bytes);
    return true;
}

bool usb_queue_mouse_report(const u8 report[4]) {
    return usb_queue_mouse_report_from(hid::kPs2Source, report);
}

bool usb_release_source(u32 source, bool keys, bool buttons) {
    if (keys && keyboard_merge.holds(source)) {
        hid::KeyboardMerge copy = keyboard_merge;
        KeyReport report{};
        copy.forget(source, report.bytes);
        if (!key_reports.push(report)) {
            return false;
        }
        keyboard_merge.forget(source, report.bytes);
        note_key_report(report.bytes);
    }
    if (buttons && mouse_merge.holds(source)) {
        hid::MouseMerge copy = mouse_merge;
        MouseReport report{};
        copy.forget(source, report.bytes);
        if (!mouse_reports.push(report)) {
            return false;
        }
        mouse_merge.forget(source, report.bytes);
        note_mouse_report(report.bytes);
    }
    return true;
}

u64 usb_input_last_us() {
    return __atomic_load_n(&input_last_us, __ATOMIC_RELAXED);
}

bool usb_keys_held() {
    return __atomic_load_n(&keys_held, __ATOMIC_RELAXED);
}

void usb_keys_down(u8 report[8]) {
    keyboard_merge.held(report);
}

namespace {

// What a lost keyboard held comes up, while the other keyboards keep theirs.
void release_keys_of(u32 source) {
    KeyReport report{};
    keyboard_merge.forget(source, report.bytes);
    if (key_reports.push(report)) {
        note_key_report(report.bytes);
    }
}

// A lost mouse is met on every pump until it is noted as gone, so only its
// first release is queued.
void release_buttons_of(u32 source) {
    MouseReport report{};
    if (mouse_merge.forget(source, report.bytes) && mouse_reports.push(report)) {
        note_mouse_report(report.bytes);
    }
}

void pump_xhci(const UsbFilter* filter) {
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    for (u32 c = 0; c < started && c < kMaxControllers; ++c) {
        Xhci& controller = controllers[c];
        const u32 entries = controller.hid_count();
        for (u32 e = 0; e < entries; ++e) {
            const u32 source = 1 + c * kSourcesPerController + e;
            for (u32 n = 0; n < xhci::ReportQueue::kCapacity; ++n) {
                u8 raw[xhci::ReportQueue::kMaxReport] = {};
                u32 length = 0;
                u8 protocol = 0;
                const Xhci::KeyEvent event = controller.poll_hid(e, raw, length, protocol);
                if (event == Xhci::KeyEvent::Lost) {
                    if (protocol == xhci::kKeyboardProtocol) {
                        release_keys_of(source);
                    } else if (protocol == xhci::kMouseProtocol) {
                        release_buttons_of(source);
                        (void)serial::write_line_from_interrupt("usb: mouse lost");
                    }
                    break;
                }
                if (event != Xhci::KeyEvent::Report) {
                    break;
                }
                if (protocol == xhci::kKeyboardProtocol) {
                    // A report that finds the queue full is dropped, as the
                    // controller's own queue drops one.
                    if (filter == nullptr || filter->key(raw)) {
                        boot_log::key_report(raw);
                        u8 merged[8] = {};
                        keyboard_merge.update(source, raw, merged);
                        KeyReport report{};
                        __builtin_memcpy(report.bytes, merged, sizeof report.bytes);
                        if (key_reports.push(report)) {
                            note_key_report(merged);
                        }
                    }
                } else if (protocol == xhci::kMouseProtocol) {
                    if (length < 3 || (filter != nullptr && !filter->mouse(raw, length))) {
                        continue;
                    }
                    MouseReport incoming{};
                    __builtin_memcpy(incoming.bytes, raw, length < 4 ? length : 4);
                    u8 merged[4] = {};
                    mouse_merge.update(source, incoming.bytes, merged);
                    MouseReport report{};
                    __builtin_memcpy(report.bytes, merged, sizeof report.bytes);
                    if (mouse_reports.push(report)) {
                        note_mouse_report(report.bytes);
                    }
                }
            }
        }
    }
}

}

void usb_input_changed() {
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    bool usb_keyboard = false;
    bool any_ready = false;
    u32 new_keyboards = 0;
    u32 new_mice = 0;
    for (u32 c = 0; c < started && c < kMaxControllers; ++c) {
        Xhci& controller = controllers[c];
        const bool has_keyboard = controller.has_keyboard();
        usb_keyboard = usb_keyboard || has_keyboard;
        any_ready = any_ready || has_keyboard || controller.has_mouse();
        for (u32 e = 0; e < Xhci::kMaxHid; ++e) {
            const u8 protocol = controller.hid_protocol(e);
            const u32 bit = 1u << (c * kSourcesPerController + e);
            if (protocol == xhci::kKeyboardProtocol) {
                new_keyboards |= bit;
            } else if (protocol == xhci::kMouseProtocol) {
                new_mice |= bit;
            }
        }
    }
    // The merges and the report queues belong to the timer's pump.
    const u64 flags = irq_save();
    const u32 gone_keyboards = keyboard_sources & ~new_keyboards;
    const u32 gone_mice = mouse_sources & ~new_mice;
    for (u32 bit = 0; bit < kMaxControllers * kSourcesPerController; ++bit) {
        if ((gone_keyboards & (1u << bit)) != 0) {
            release_keys_of(bit + 1);
        }
        if ((gone_mice & (1u << bit)) != 0) {
            release_buttons_of(bit + 1);
        }
    }
    irq_restore(flags);
    keyboard_sources = new_keyboards;
    mouse_sources = new_mice;
    const bool keyboard = ps2_keyboard || __atomic_load_n(&link_present, __ATOMIC_ACQUIRE) ||
                          usb_keyboard;
    const bool was_keyboard = input_keyboard;
    input_keyboard = keyboard;
    asm volatile("" : : : "memory");
    pumping = any_ready;
    if (keyboard) {
        if (!was_keyboard || status != UsbStatus::Ready) {
            publish(UsbStatus::Ready, "usb: keyboard ready");
        } else {
            status = UsbStatus::Ready;
        }
    } else if (was_keyboard || status == UsbStatus::Ready) {
        publish(UsbStatus::NoKeyboard, "usb: keyboard removed");
    } else {
        status = UsbStatus::NoKeyboard;
    }
}

void usb_pump_from_interrupt(const UsbFilter* filter) {
    if (pumping) {
        pump_xhci(filter);
    }
    // Controllers with no HID entry still have events, storage transfers and
    // port changes to take off the ring.
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    for (u32 i = 0; i < started && i < kMaxControllers; ++i) {
        controllers[i].pump_events();
    }
    const u64 now = clock_us();
    if (ps2_gate.due(now) && ps2_pump(filter)) {
        ps2_gate.note_activity(now);
    }
    devlink_input_pump(filter, now);
    if (__atomic_load_n(&link_present, __ATOMIC_ACQUIRE) &&
        (!input_keyboard || status != UsbStatus::Ready)) {
        assert_link_keyboard();
    }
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
    controllers[0].fault_test_hold_lock();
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
    for (u32 i = 0; i < started && i < kMaxControllers; ++i) {
        controllers[i].pump_events();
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
    KeyReport next{};
    const u64 saved = key_takers.lock(this_cpu().cpu_id);
    const bool taken = key_reports.pop(next);
    key_takers.unlock(saved);
    if (taken) {
        __builtin_memcpy(report, next.bytes, sizeof next.bytes);
        return true;
    }
    __builtin_memset(report, 0, sizeof next.bytes);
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
    if (ps2_mouse || __atomic_load_n(&link_present, __ATOMIC_ACQUIRE)) {
        return true;
    }
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    for (u32 i = 0; i < started && i < kMaxControllers; ++i) {
        if (controllers[i].has_mouse()) {
            return true;
        }
    }
    return false;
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
