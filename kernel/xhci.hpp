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

#include "../common/spin_lock.hpp"
#include "../common/types.hpp"
#include "../common/usb_pipe_gate.hpp"
#include "../common/usb_port_watch.hpp"
#include "../common/xhci_transfer.hpp"
#include "../common/xhci_trb.hpp"
#include "clock.hpp"
#include "mmio.hpp"
#include "page_alloc.hpp"
#include "pci.hpp"
#include "usb_pipe.hpp"

namespace hombre {

// Finds every PCI function with class 0x0C, subclass 0x03 and programming
// interface 0x30. Writes up to `capacity` of their addresses to `out` and
// returns how many functions there are; `out` may be null to only count.
u32 xhci_find(PciAddress* out, u32 capacity);

// An xHCI controller brought up for polling: interrupts stay off and every
// wait has a deadline. init() takes the controller over from the firmware,
// resets it and leaves it running on empty command and event rings;
// command() and the transfers drive it from there.
//
// One event ring serves every endpoint, so every event goes through one
// place, handle_event(), under the controller's lock: boot HID reports go to
// their queues, Command Completion events to the command that waits, and
// every other Transfer Event to the completion table, keyed by slot and
// endpoint. Whoever holds the lock drains the ring for everyone: the timer
// interrupt's pump, or a command or transfer that waits for its own event.
// A waiter queues its TRBs and rings the doorbell under the lock, then lets
// go of it and polls its table entry, draining the ring itself whenever the
// lock is free. So a transfer completes whether the timer pumps or not, with
// interrupts on or off, and a waiter on one processor never keeps the
// keyboard's reports from the pump on another. Commands are one at a time,
// under a lock of their own, and so are the transfers of one endpoint.
//
// The default constructor is constant, so a file-scope object needs no
// initialisation code.
class Xhci {
public:
    constexpr Xhci() = default;

    // How far a scan of the ports got.
    enum class Scan {
        Input,    // a keyboard or a mouse is configured and delivering reports
        NoInput,  // devices were seen but none is a boot keyboard or mouse
        Failed    // a step failed; `error` says which
    };

    // What polling a HID endpoint found.
    enum class KeyEvent {
        None,   // nothing pending
        Report, // one report was taken
        Lost    // the endpoint failed or the device went away
    };

    struct HidDevice {
        enum class State {
            Absent,
            Ready,
            Lost
        };

        xhci::DeviceRoute route{};
        u8 slot = 0;
        u8 dci = 0;
        u8 protocol = 0;
        u16 report_bytes = 0;
        // The device's pages, held once by its first HID entry and freed
        // with it when its slot goes.
        u64 output_phys = 0;
        u64 input_phys = 0;
        u64 ep0_phys = 0;
        u64 data_phys = 0;
        u64 ring_phys = 0;
        xhci::ProducerRing ring{};
        // kTransfers buffers of kBufferStride bytes, one per queued transfer,
        // so reports keep arriving while the kernel is busy elsewhere.
        static constexpr u32 kTransfers = 8;
        static constexpr u32 kBufferStride = 64;
        u64 report_phys = 0;
        u8* report = nullptr;
        xhci::ReportQueue queue{};
        State state = State::Absent;
        bool lost_reported = false;
    };

    // A USB mass storage device configured for its Bulk-Only interface.
    struct StorageDevice {
        struct Bulk {
            u8 address = 0;
            u8 dci = 0;
            u16 max_packet = 0;
            u8 burst = 0;
            // The endpoint halted on an error and is not reset yet.
            bool halted = false;
            u64 ring_phys = 0;
            xhci::ProducerRing ring{};
        };

        Xhci* owner = nullptr;
        xhci::DeviceRoute route{};
        u8 slot = 0;
        u8 speed = 0;
        u8 interface_number = 0;
        u8 max_lun = 0;
        u16 vendor = 0;
        u16 product = 0;
        Bulk in{};
        Bulk out{};
        u64 input_phys = 0;
        u8* input = nullptr;
        u64 ep0_phys = 0;
        xhci::ProducerRing ep0{};
        u64 data_phys = 0;
        u8* data = nullptr;
        u64 output_phys = 0;
        // The entry holds a device, from its configuration until
        // detach_route lets go of it.
        bool in_use = false;
        // Cleared when the port reports the device gone.
        bool present = false;
        // Let go of, but a command was still on it: it is kept for a later
        // detach_route to free, and no longer stands for its port.
        bool retired = false;
        u64 bulk_timeout_us = kUsbBulkTimeoutUs;
    };

    // A USB 2 hub configured at boot or plugged in later. Its control
    // endpoint stays for the port status polling and port reset requests.
    struct HubDevice {
        xhci::DeviceRoute route{};
        u8 slot = 0;
        u8 speed = 0;
        u8 ports = 0;
        u8 think_time = 0;
        u8 power_on_2ms = 0;
        u64 output_phys = 0;
        u64 input_phys = 0;
        u64 ep0_phys = 0;
        u64 data_phys = 0;
        xhci::ProducerRing ep0{};
        u8* data = nullptr;
        bool in_use = false;
        // The last request to the hub failed.
        bool silent = false;
    };

    // What attach_port found on a port.
    enum class Attach {
        Storage,  // a mass storage device, configured
        Input,    // a keyboard or mouse, configured and its transfers queued
        Hub,      // a hub, configured with the devices behind it
        Other,    // any other device, left alone
        Failed    // a step failed; `error` says which
    };

    static constexpr u32 kMaxStorage = 8;
    static constexpr u32 kMaxHid = 8;
    static constexpr u32 kMaxHubs = 8;

    // Brings the controller up. On failure returns false and points `error`
    // at a static description; on success `error` is null.
    bool init(PciAddress address, MmioMapper& mmio, PhysAllocator& pages, const char*& error);

    // True once init() succeeded.
    bool running() const { return running_; }

    // Stops the controller and resets it, so that it reads and writes no
    // memory from then on, for a warm restart: the next kernel's init takes
    // it from there. Does nothing for a controller init never mapped. Waits
    // at most a second for each of the two steps; a controller that does not
    // halt is reset all the same. False when it is still not halted after
    // the reset, so it may go on reading and writing memory.
    bool quiesce();

    // The number of ports HCSPARAMS1 reports.
    u32 port_count() const { return ports_; }

    // The number of slots enabled in CONFIG: the controller's maximum,
    // capped at 64.
    u32 slot_count() const { return slots_; }

    // Bytes per device context: 32, or 64 when the controller asks for it.
    u32 context_size() const { return context_size_; }

    // The controller's HCIVERSION register, in BCD.
    u16 version() const { return version_; }

    // Whether HCCPARAMS1 says the controller addresses 64 bits of memory.
    bool addressing_64() const { return ac64_; }

    // The operational register window (USBCMD, and the port register sets
    // at 0x400), the runtime window and the doorbell array.
    volatile u8* operational() const { return operational_; }
    volatile u8* runtime() const { return runtime_; }
    volatile u32* doorbells() const { return doorbells_; }

    // The device context base address array. Entry 0 points at the
    // scratchpad pointer array when the controller uses scratchpads.
    u64* dcbaa() const { return dcbaa_; }
    u64 dcbaa_phys() const { return dcbaa_phys_; }

    // Queues `trb` on the command ring, rings doorbell 0 and waits up to one
    // second for the Command Completion event that names the queued TRB.
    // Returns false when the ring is full or the event does not arrive;
    // `completion` is only valid on true and its completion code is left to
    // the caller. Not from an interrupt handler.
    bool command(xhci::Trb trb, xhci::Trb& completion);

    // Scans every port: each connected device is reset if it sits on a USB 2
    // port, addressed, and asked for its descriptors. Every boot keyboard and
    // mouse interface is configured and left delivering reports; mass storage
    // devices with a Bulk-Only interface are configured for it, and hubs are
    // configured with the devices behind them brought up below their ports.
    // Every other device has its slot disabled again. `error` describes a
    // Failed scan and is null otherwise.
    Scan scan(PhysAllocator& pages, const char*& error);

    // Pops every pending event from the event ring and routes it, unless
    // someone else holds the lock and does so already. For the timer
    // interrupt as much as for task context.
    void pump_events();

    // Pumps pending events and pops one queued report for entry `index`.
    // `protocol` is the protocol of the entry the event or report came from,
    // or 0 when there was none.
    KeyEvent poll_hid(u32 index, u8* report, u32& length, u8& protocol);

    // For the failsafe, whose CPU alone runs from now on: the locks the
    // stopped work held are freed, so the keyboard reaches it again. True
    // when one was held.
    bool failsafe_take_locks() {
        const bool held = lock_.held() || command_lock_.held();
        lock_.break_lock();
        command_lock_.unlock();
        return held;
    }

#if defined(HOMBRE_FAULT_TEST) && HOMBRE_FAULT_TEST == 6
    // Takes the lock and keeps it, as work the failure stopped would.
    void fault_test_hold_lock() { (void)lock_.lock(0); }
#endif

    // The mass storage devices scan() and attach_port configured, and the
    // pipe of one. Entries from 0 to storage_count() - 1 may be free. A
    // device behind a hub is named by its route, as for attach_port.
    u32 storage_count() const { return storage_count_; }
    bool storage_pipe(u32 index, UsbPipe& out);

    // For the hot plug of devices after boot, from task context. Ports count
    // from 1; a route names a device on a root port or behind a hub.
    //
    // sample_port reads a root port's status and clears its Connect Status
    // Change and Over-current Change, under the lock the event pump takes.
    // A connect change the pump saw and cleared counts, as does a storage
    // device on the port that the pump saw go.
    PortSample sample_port(u32 port);
    // Reads a port of a configured hub with GET_STATUS and clears its
    // Connect Status Change. False when the hub is gone or does not answer.
    bool sample_hub_port(const xhci::DeviceRoute& hub, u8 port, PortSample& sample);
    // Resets the root port, unless it is a USB 3 one, and brings its device
    // up as scan() does: a boot keyboard or mouse is configured and its
    // transfers start, a mass storage device is configured, a hub is
    // configured with its devices, and any other device has its slot
    // disabled again. Takes up to about a second on a device that does not
    // answer.
    Attach attach_port(u32 port, u32& index, const char*& error);
    // Resets `port` of a configured hub and brings the device behind it up
    // as attach_port does for a root port.
    Attach attach_hub_port(const xhci::DeviceRoute& hub, u8 port, u32& index,
                           const char*& error);
    // The context of the pipe of the storage device at the route, or null.
    const void* storage_on_route(const xhci::DeviceRoute& route) const;
    const void* port_storage(u32 port) const;
    // The storage entry at `index`, or null when that entry is free.
    const StorageDevice* storage_entry(u32 index) const;
    // Lets go of the devices at the route and everything below a hub there:
    // their slots are disabled and, once the controller confirmed them,
    // their pages are given back. False when the controller did not confirm
    // one, and its pages are kept. The pipe's user must be done with
    // storage, see usb_storage_detach.
    bool detach_route(const xhci::DeviceRoute& route);
    void set_bulk_timeout(StorageDevice& device, u32 generation, u64 timeout_us);
    // Frees the entries kept because a call was still on them, once it has
    // returned.
    void reap_storage();
    // Fails the pipes of the storage devices at and below the route from now
    // on, and ends the wait of a transfer in flight. Before usb_storage_detach.
    void retire_storage(const xhci::DeviceRoute& route);
    bool detach_port(u32 port);
    // True when a HID entry lives at the route.
    bool hid_on_route(const xhci::DeviceRoute& route) const;
    // True when a HID entry lives on the root port itself.
    bool hid_on_port(u32 port) const;
    // True when any device the driver configured lives at the route.
    bool device_on_route(const xhci::DeviceRoute& route) const;
    // The configured hubs and the one at a route, or null.
    const HubDevice* hub(u32 index) const;
    const HubDevice* hub_on_route(const xhci::DeviceRoute& route) const;

    // What the pipe of a storage device runs; see UsbPipe.
    UsbXfer storage_control(StorageDevice& device, u32 generation, const SetupPacket& setup, u8* data,
                            u32& transferred);
    UsbXfer storage_bulk(StorageDevice& device, u32 generation, bool in, u64 phys, u32 length,
                         u32& transferred);
    bool storage_clear_halt(StorageDevice& device, u32 generation, u8 endpoint);

    // The HID entries of this controller. Entries from 0 to hid_count() - 1
    // may be absent; a lost entry is still counted.
    u32 hid_count() const;
    // The protocol of entry i when it holds a device, Lost or Ready, else 0.
    u8 hid_protocol(u32 i) const;
    HidDevice& hid(u32 i) { return hid_[i]; }
    const HidDevice& hid(u32 i) const { return hid_[i]; }
    bool has_keyboard() const;
    bool has_mouse() const;

private:
    struct ControlResult {
        bool ok;
        u32 received;
    };

    u8 bring_up_port(u32 port, bool debounce);
    void set_usb3(u32 first, u32 count);
    bool is_usb3(u32 port) const;
    Scan enumerate_device(const xhci::DeviceRoute& route, u8 speed, PhysAllocator& pages,
                          const char*& error, bool storage_only, u32* storage_index,
                          u8* hub_ports);
    Attach complete_attach(const xhci::DeviceRoute& route, Scan result, u32 found,
                           u8 hub_ports, u32& index, const char*& error);
    HubDevice* hub_on_route_mut(const xhci::DeviceRoute& route);
    ControlResult hub_transfer(HubDevice& hub, const SetupPacket& setup);
    bool hub_feature(HubDevice& hub, bool set, u8 port, u16 feature);
    bool hub_get_status(HubDevice& hub, u8 port, xhci::HubPortStatus& out);
    bool hub_reset_port(HubDevice& hub, u8 port, bool debounce, u8& speed);
    // The slot and pages of a device that was let go of.
    struct Released {
        u8 slot = 0;
        u8 depth = 0;
        u32 page_count = 0;
        u64 pages[6] = {};
    };
    PipeGate& gate_of(const StorageDevice& device) { return storage_gates_[&device - storage_]; }
    // Lets go of an entry no call is on, and says what its slot held.
    Released take_storage(StorageDevice& device);
    bool stop_bulk(StorageDevice& device, StorageDevice::Bulk& endpoint);
    bool configure_storage(StorageDevice& device, const MassStorageInterface& info);
    bool configure_bulk(StorageDevice& device, u32 drop, u32 add);
    bool reset_bulk(StorageDevice& device, StorageDevice::Bulk& endpoint);
    u32 endpoint_state(const StorageDevice& device, u8 dci) const;
    bool disable_slot(u8 slot);
    ControlResult control_transfer(u8 slot, xhci::ProducerRing& ring, u64 data_phys,
                                   const SetupPacket& setup);
    void recover_ep0(u8 slot, xhci::ProducerRing& ring);

    // Takes the next event the controller posted and moves the event ring
    // dequeue pointer past it. Returns false when no event is pending. Only
    // with the lock held.
    bool poll_event(xhci::Trb& out);
    void drain_locked();
    void drain_if_free();
    void handle_event(const xhci::Trb& event);
    void handle_hid_transfer(HidDevice& device, const xhci::Trb& event);
    void handle_port_change(u32 port);
    bool take_port_change(u32 port);
    bool take_port_connect(u32 port);
    // Queues the endpoint's report transfers and rings its doorbell, with
    // lock_ held.
    bool start_hid_transfers(HidDevice& device);
    // Waits until the TD armed for the endpoint is over or `timeout_us`
    // pass. On a timeout the entry is disarmed and false returned.
    // With `present`, also gives up once it is false.
    bool wait_transfer(u8 slot, u8 dci, u64 timeout_us, xhci::TransferCompletion& out,
                       const bool* present = nullptr);

    volatile u8* operational_ = nullptr;
    volatile u8* runtime_ = nullptr;
    volatile u32* doorbells_ = nullptr;
    xhci::Trb* command_trbs_ = nullptr;
    u64 command_phys_ = 0;
    xhci::ProducerRing command_ring_{};
    xhci::EventRing event_ring_{};
    u64 event_phys_ = 0;
    u64* dcbaa_ = nullptr;
    u64 dcbaa_phys_ = 0;
    u32 slots_ = 0;
    u32 ports_ = 0;
    u16 version_ = 0;
    u32 context_size_ = 32;
    u32 usb3_ports_[8] = {};
    bool ac64_ = false;
    bool running_ = false;
    HidDevice hid_[kMaxHid]{};

    IrqSpinLock<> lock_{};
    SpinLock command_lock_{};
    xhci::CompletionTable completions_{};
    u64 command_wait_ = 0;
    xhci::Trb command_result_{};
    bool command_done_ = false;
    // Ports whose Port Status Change event came and was not yet looked at.
    u32 port_changes_[8] = {};
    // Ports whose Connect Status Change the event pump cleared by hand.
    u32 port_connects_[8] = {};
    StorageDevice storage_[kMaxStorage]{};
    // Kept apart from the entries, which are cleared and taken again while a
    // late caller may still come with the old pipe.
    PipeGate storage_gates_[kMaxStorage]{};
    HubDevice hubs_[kMaxHubs]{};
    Deadline hub_deadline_{};
    // Where the bulk rings come from, as scan() was given.
    PhysAllocator* ring_pages_ = nullptr;
    u32 storage_count_ = 0;
};

}
