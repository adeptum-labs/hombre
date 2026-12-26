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

#include "../common/ehci_regs.hpp"
#include "../common/spin_lock.hpp"
#include "../common/types.hpp"
#include "../common/usb_pipe_gate.hpp"
#include "../common/usb_port_watch.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"
#include "pci.hpp"
#include "usb_pipe.hpp"

namespace hombre {

// Finds every PCI function with class 0x0C, subclass 0x03 and programming
// interface 0x20. Writes up to `capacity` of their addresses to `out` and
// returns how many functions there are; `out` may be null to only count.
u32 ehci_find(PciAddress* out, u32 capacity);

// An EHCI (USB 2.0) controller driven for the high speed mass storage
// devices on its root ports, and nothing else.
//
// Nothing here is interrupt driven. Interrupts stay off in USBINTR, the
// periodic schedule stays off, and every transfer is driven to its end by
// the task that submits it: it links its qTDs into the queue head of the
// endpoint, which sits in the asynchronous schedule from configuration on,
// and polls their tokens until they retire or a deadline passes. So the
// timer interrupt's pump never touches an EHCI controller, and nothing a
// controller does needs an interrupt handler.
//
// Full and low speed devices on the root ports belong to the companion
// controllers (UHCI or OHCI), which this driver does not drive: such a
// port is handed over through PORT_OWNER. Keyboards and mice on EHCI are
// not supported for that reason and because no periodic schedule runs;
// boot HID devices stay with the xHCI driver. Hubs are not supported
// either: a device behind one is never seen.
//
// Firmware that does not let go of a controller when asked is made to: its
// ownership bit is cleared and its SMIs turned off, the standard ones and
// Intel's own. The UHCI companions on the same PCI device are always
// stopped, legacy emulation and all, as Linux does before its drivers start.
//
// A device that fails while it is brought up is reset and tried again, up
// to three times with longer delays, and each failed try logs one line with
// the step, the transfer's result and the registers that say why.
//
// Every queue head and qTD lies below 4 GiB, and in a slot large enough for
// the 64-bit layout, whose upper halves stay zero (CTRLDSSEGMENT is 0).
//
// The calls on one pipe never overlap, so a transfer needs no lock of its
// own: each endpoint has its own queue head and qTDs. What the endpoints
// share is the asynchronous schedule, whose links change when a queue head
// is taken out to be reset after a timeout, an error or a halt. That goes
// under `schedule_lock_`, together with the Interrupt on Async Advance
// handshake that says the controller let go of the queue head. It is a
// plain spin lock rather than one that masks interrupts: the handshake can
// take a few milliseconds, and no interrupt handler ever takes it.
//
// The default constructor is constant, so a file-scope object needs no
// initialisation code.
class Ehci {
public:
    constexpr Ehci() = default;

    // One queue head and the qTDs it runs.
    struct Queue {
        ehci::QhSlot* qh = nullptr;
        u32 qh_phys = 0;
        ehci::QtdSlot* qtds = nullptr;
        u32 qtds_phys = 0;
        u32 qtd_count = 0;
        u16 max_packet = 0;
        bool linked = false;
    };

    // A device on a root port, from its first descriptor read on: the page
    // that holds its queue heads, qTDs and control buffer, and the queues
    // of its default and bulk endpoints.
    struct Device {
        Ehci* owner = nullptr;
        u32 port = 0;
        u8 address = 0;
        u64 page_phys = 0;
        u8* page = nullptr;
        u32 dead_phys = 0;
        u8* setup = nullptr;
        u32 setup_phys = 0;
        u8* buffer = nullptr;
        u32 buffer_phys = 0;
        Queue ep0{};
        Queue in{};
        Queue out{};
        u8 bulk_in = 0;
        u8 bulk_out = 0;
        // The endpoint halted on an error and is not reset yet.
        bool in_halted = false;
        bool out_halted = false;
        u8 interface_number = 0;
        u8 max_lun = 0;
        u16 vendor = 0;
        u16 product = 0;
        // Cleared once the device or the controller failed for good, or
        // the device was pulled out.
        bool present = false;
        // Let go of, but a call was still on it: it is kept for a later
        // detach or reap to free, and no longer stands for its port.
        bool retired = false;
        // A queue head was taken out of the schedule and the controller
        // never confirmed it let go: the page must be left alone.
        bool stuck = false;
        u64 bulk_timeout_us = kUsbBulkTimeoutUs;
        // How long a control transfer may take; shorter while the device
        // is brought up, so a silent one is soon reset again.
        u64 control_timeout_us = 0;
    };

    // What attach_port found on a port.
    enum class Attach {
        Storage,  // a mass storage device, configured
        Other,    // a hub or any other device, or one for the companion
        Failed    // a step failed; the reason is logged
    };

    static constexpr u32 kMaxStorage = 8;

    // Takes the controller over from the firmware, resets it and leaves it
    // running an empty asynchronous schedule with the root ports routed to
    // it. On failure returns false and points `error` at a static
    // description; on success `error` is null. `number` names the
    // controller in the log. Logs nothing itself; see log_firmware.
    bool init(PciAddress address, u32 number, MmioMapper& mmio, PhysAllocator& pages,
              const char*& error);

    // Logs a line when the firmware did not let go of the controller when
    // init asked it to: the legacy support registers as the firmware left
    // them, and what init did about it.
    void log_firmware() const;

    // True once init() succeeded.
    bool running() const { return running_; }

    // Stops the controller, resets it and gives the root ports back to the
    // companions, so that it reads and writes no memory from then on, for a
    // warm restart. Does nothing for a controller init never mapped. Waits
    // at most a second for each of the two steps; a controller that does not
    // halt is reset all the same. False when it is still not halted after
    // the reset, so it may go on reading and writing memory.
    bool quiesce();

    u32 port_count() const { return ports_; }

    // Brings each root port up: low and full speed devices go to the
    // companion controllers, high speed ones are addressed and asked for
    // their descriptors, and mass storage devices with a Bulk-Only
    // interface are configured for it. Logs a line for each port with a
    // device on it.
    void scan(PhysAllocator& pages);

    // The mass storage devices scan() and attach_port configured, and the
    // pipe of one. Entries from 0 to storage_count() - 1 may be free.
    u32 storage_count() const { return storage_count_; }
    bool storage_pipe(u32 index, UsbPipe& out);

    // For the hot plug of mass storage devices after boot, from task
    // context. Ports count from 0, as here everywhere.
    //
    // sample_port reads the port's status and clears its change bits. A
    // port a companion controller owns is not ours.
    PortSample sample_port(u32 port);
    // Resets the port and brings its device up as scan() does, with the
    // same log lines. A full or low speed device is handed to the
    // companion. Takes about 110 ms; a device that fails is reset and
    // tried again, up to three times, which can take up to about 9 s on
    // one that never answers.
    Attach attach_port(u32 port, u32& index);
    // The context of the pipe of the storage device on the port, or null.
    const void* port_storage(u32 port) const;
    // Lets go of the device on the port: the queue heads of a storage device
    // leave the schedule and, once the controller confirmed it let go of
    // them, its page is given back, and its USB address is free again.
    // False when the page is kept. The pipe's user must be done with it,
    // see usb_storage_detach.
    bool detach_port(u32 port);
    // Fails the pipe of the storage device on the port from now on, and
    // ends the wait of a transfer in flight. Before usb_storage_detach.
    void retire_storage(u32 port);
    // Frees the entries kept because a call was still on them, once it has
    // returned.
    void reap_storage();

    // What the pipe of a storage device runs; see UsbPipe.
    UsbXfer storage_control(Device& device, u32 generation, const SetupPacket& setup, u8* data,
                            u32& transferred);
    UsbXfer storage_bulk(Device& device, u32 generation, bool in, u64 phys, u32 length,
                         u32& transferred);
    bool storage_clear_halt(Device& device, u32 generation, u8 endpoint);
    void set_bulk_timeout(Device& device, u32 generation, u64 timeout_us);

private:
    struct ControlResult {
        UsbXfer result = UsbXfer::Error;
        u32 received = 0;
        // The token of the qTD the transfer ended on, or was still on at a
        // timeout, and which stage that was: 0 setup, 1 data, 2 status.
        u32 token = 0;
        u32 stage = 0;
    };

    // The step that failed while a device was brought up, for the log.
    struct StepFailure {
        const char* step = nullptr;
        // Set when the transfer went through but what came back is unusable.
        const char* why = nullptr;
        ControlResult result{};
        u16 wanted = 0;
    };

    // How one try at bringing a device up ended.
    enum class Try : u8 { Storage, Other, Again, Failed };

    bool reset_port(u32 port, u64 reset_us, ehci::PortAfterReset& after);
    Attach bring_up_port(u32 port, u32 status, u32& index);
    Try enumerate_port(u32 port, PhysAllocator& pages, u32& index, u32 attempt);
    // Runs the control transfer, again on an error, a STALL or fewer than
    // `least` bytes, up to three times; a timeout is not tried again. On
    // failure records it under `name` in failure_ and returns false.
    bool control_step(Device& device, const char* name, const SetupPacket& setup, u32 least,
                      ControlResult& out);
    void fail_step(const char* name, const char* why, const ControlResult& result, u16 wanted);
    // One line on why try `attempt` on the port failed, from failure_.
    void log_failure(u32 port, u32 attempt);
    // Logs a line when the registers this driver alone sets hold something
    // else, which means the firmware still drives the controller.
    void log_interference();
    u8 take_address();
    bool configure_storage(Device& device, const MassStorageInterface& info);
    bool prepare_device(Device& device, u32 port, PhysAllocator& pages);
    bool release_device(Device& device, PhysAllocator& pages);
    PipeGate& gate_of(const Device& device) { return storage_gates_[&device - storage_]; }
    void init_queue(Queue& queue, Device& device, u32 qh_offset, u32 qtd_offset, u32 qtds,
                    u32 characteristics, u16 max_packet);
    ControlResult control_transfer(Device& device, const SetupPacket& setup);
    // Hands the chain at `first` to the idle queue head.
    void start_queue(Queue& queue, u32 first);
    // Polls the chain's tokens until it ends or `timeout_us` pass. False on
    // a timeout or a controller that stopped. With `present`, also gives up
    // once it is false.
    bool wait_chain(const Queue& queue, const u32* lengths, u32 count, bool short_ends,
                    u64 timeout_us, ehci::ChainStatus& out, const bool* present = nullptr);
    // Takes the queue head out of the schedule, waits for the controller to
    // let go of it, clears its overlay and, unless `relink` is false, puts it
    // back. `toggle_reset` also restarts the data toggle. False when the
    // controller did not confirm it let go; the queue's memory must then be
    // left alone.
    bool reset_queue(Queue& queue, bool toggle_reset, bool relink);
    void link_queue(Queue& queue);
    void unlink_queue_locked(Queue& queue);
    bool release_queue_locked(Queue& queue);
    bool async_advance_locked();
    bool controller_alive() const;

    volatile u8* operational_ = nullptr;
    PciAddress address_{};
    u32 number_ = 0;
    u32 ports_ = 0;
    bool port_power_ = false;
    bool running_ = false;
    ehci::QhSlot* head_ = nullptr;
    u32 head_phys_ = 0;
    u32 frame_list_phys_ = 0;
    // The firmware kept the controller past the handoff: USBLEGSUP,
    // USBLEGCTLSTS and, on Intel, the vendor SMI register as it left them,
    // and how many UHCI companions were stopped for it.
    bool firmware_kept_ = false;
    u32 legacy_support_ = 0;
    u32 legacy_control_ = 0;
    u32 intel_smi_ = 0;
    u32 companions_stopped_ = 0;
    StepFailure failure_{};
    // The queue heads after head_ in the schedule, in their order.
    static constexpr u32 kMaxLinked = 3 * kMaxStorage + 1;
    Queue* linked_[kMaxLinked] = {};
    u32 linked_count_ = 0;
    SpinLock schedule_lock_{};
    // The USB addresses in use, bit n for address n, and the address of the
    // device on each port, 0 for none.
    u32 addresses_[4] = {};
    static constexpr u32 kMaxPorts = 16;
    u8 port_address_[kMaxPorts] = {};
    PhysAllocator* pages_ = nullptr;
    Device storage_[kMaxStorage]{};
    // Kept apart from the entries, which are cleared and taken again while a
    // late caller may still come with the old pipe.
    PipeGate storage_gates_[kMaxStorage]{};
    u32 storage_count_ = 0;
};

// Brings every EHCI controller up, at most four, and scans its root ports
// for mass storage devices. Logs a "usb: ehci N ..." line for each.
void ehci_start(MmioMapper& mmio, PhysAllocator& pages);

// Stops and resets every controller ehci_start brought up. False when one
// of them did not stop.
bool ehci_quiesce();

// The pipes of the mass storage devices on EHCI controllers, at most `max`
// of them; returns how many were stored.
u32 ehci_storage_pipes(UsbPipe* out, u32 max);

// Controller i of those ehci_start brought up, or null when there is no
// such controller or it does not run.
Ehci* ehci_controller(u32 i);

}
