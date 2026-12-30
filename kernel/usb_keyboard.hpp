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

#pragma once

#include "../common/types.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"
#include "usb_pipe.hpp"

namespace hombre {

enum class UsbStatus {
    NoController,
    NoKeyboard,
    Failed,
    Ready
};

struct UsbResult {
    UsbStatus status;
    const char* message;
};

// Brings every xHCI controller up and scans its root ports. Every USB boot
// keyboard and mouse found is left delivering reports, and every mass storage
// device is configured for usb_storage_pipes. The message of the
// result is also written to the serial console.
UsbResult usb_keyboard_start(MmioMapper& mmio, PhysAllocator& pages);

// The pipes of the mass storage devices the controllers configured, at most
// `max` of them; returns how many were stored: those on xHCI controllers,
// then those ehci_start found. The xHCI controllers stay pumped by the
// timer, and a pipe also drains its controller while it waits; an EHCI
// pipe drives its transfers itself.
u32 usb_storage_pipes(UsbPipe* out, u32 max);

class Xhci;

// xHCI controller i of those usb_keyboard_start went through, or null when
// there is no such controller or it does not run.
Xhci* usb_xhci_controller(u32 i);

UsbStatus usb_keyboard_status();

// True when a keyboard is ready or an xHCI controller runs, so that a
// keyboard can still be plugged in.
bool usb_keyboard_possible();

// The outcome of usb_keyboard_start, or of the keyboard since: its status
// and the "usb: ..." line that says why. Before a start, the line says so.
UsbResult usb_keyboard_result();

// Recomputes the input status and the pump after a device is attached or
// detached, and releases what a removed device held.
void usb_input_changed();

// Sees the reports in the interrupt before anything else does: false keeps a
// report back. A mouse report is at least 3 bytes long.
struct UsbFilter {
    bool (*key)(u8 (&report)[8]);
    bool (*mouse)(const u8* report, u32 length);
};

// Moves the reports the controller has into the queues the polls read, and
// takes the events of every other controller off its ring. The timer
// interrupt calls it; the controllers' locks keep it apart from the storage
// transfers that run in task context meanwhile.
void usb_pump_from_interrupt(const UsbFilter* filter);

// usb_pump_from_interrupt without the PS/2 controller, for the processor that
// runs a machine stopped by a failure: the reports go only to the filter,
// and what it lets through is dropped.
void usb_failsafe_pump(const UsbFilter* filter);

// For the failsafe, once: frees the controllers' locks the stopped work
// held. True when one was held.
bool usb_failsafe_take_locks();

// For the failsafe, outside the part that pumps the USB controllers:
// empties the report queues no task reads any more, so the PS/2 pump never
// finds them full.
void usb_failsafe_drain();

#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 6
// Leaves the keyboard's controller lock taken.
void usb_fault_test_hold_lock();
#endif

// Queues a keyboard and a mouse report with nothing held. Only a filter may
// call it.
void usb_deliver_release();

// Stops and resets every xHCI and EHCI controller, for a warm restart. The interrupt
// pumps nothing from then on. False when a controller did not stop.
bool usb_quiesce();

// Returns true when a new report arrived. A failed transfer or a device that
// went away marks the keyboard Failed. Returns false when nothing is pending.
bool usb_keyboard_poll(u8 report[8]);

// For the boot processor's timer interrupt: takes the next report as
// usb_keyboard_poll does, unless a poll is taking one at the moment, so
// that the keys reach a program that has the keyboard's chip whatever its
// tasks do. False when none was taken.
bool usb_keyboard_take_from_interrupt(u8 report[8]);

// Reads and discards the reports that are pending.
void usb_keyboard_drain();

// Whether a key report waits to be polled. Safe with interrupts off.
bool usb_key_waiting();

// A keyboard or mouse that is not on USB, the PS/2 ports', joins the USB
// ones. Its reports go through the same queues as theirs, so every poll and
// the status below treat it as one more device. A keyboard makes the status
// Ready, with the line given as the result's message when no USB keyboard
// is. The PS/2 driver calls this once, when its devices are up.
void usb_attach_ps2(bool keyboard, bool mouse, const char* keyboard_line);

// The dev link joins the USB devices as one more keyboard and mouse source.
// A keyboard makes the status Ready, with "devlink: keyboard over the link"
// as the result's message when no USB keyboard is. Only the first call
// counts; it runs in the timer interrupt and prints nothing.
void usb_attach_link();

// Queues a keyboard report for `source`, as an interrupt pump of a device
// does. False when the queue is full, and the report is not queued. Only
// the timer interrupt may call it.
bool usb_queue_key_report_from(u32 source, const u8 report[8]);

// The same for a mouse report.
bool usb_queue_mouse_report_from(u32 source, const u8 report[4]);

// Queues a keyboard report from PS/2.
bool usb_queue_key_report(const u8 report[8]);

// The same for a mouse report.
bool usb_queue_mouse_report(const u8 report[4]);

// Lets go of what `source` holds as it is closed: its keys when `keys` is
// set and its buttons when `buttons` is set, on the merged report the other
// sources keep. False while a ring is full, and the release waits for the
// next call; a part that went through is not repeated. Only the timer
// interrupt may call it.
bool usb_release_source(u32 source, bool keys, bool buttons);

// When the last keyboard or mouse report was queued, in microseconds since
// boot, 0 before the first.
u64 usb_input_last_us();

// Whether the last keyboard report queued had a key or a modifier down.
bool usb_keys_held();

// What the keyboards hold down now, as one boot report; no queued report is
// taken. Only the boot processor's timer interrupt may call it.
void usb_keys_down(u8 report[8]);

// Returns true while a configured USB boot mouse is Ready, or a PS/2 or dev
// link mouse.
bool usb_mouse_present();

// Pops one pending mouse report (up to 4 bytes, zero-padded). A failed transfer or unplugged mouse logs "usb: mouse lost" on
// serial and clears usb_mouse_present() without affecting keyboard status.
bool usb_mouse_poll(u8 report[4]);

// What usb_mouse_poll does besides the pop: pumps the controller when no
// timer does, and logs a mouse lost.
void usb_mouse_service();

// Pops one pending mouse report as usb_mouse_poll does, and nothing else:
// for the timer interrupt, which pumps the controller itself. Only one
// processor at a time may pop.
bool usb_mouse_take(u8 report[4]);

// Whether a mouse report waits that usb_mouse_poll would pop. It takes none
// and touches no controller, so any processor may ask.
bool usb_mouse_waiting();

}
