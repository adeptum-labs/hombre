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

#include "ehci.hpp"

#include "../common/format.hpp"
#include "../common/serial.hpp"
#include "io_wait.hpp"
#include "nap.hpp"
#include "percpu.hpp"

namespace hombre {

using namespace ehci;

namespace {

constexpr u8 kPciBar0Offset = 0x10;
constexpr u8 kPciClassOffset = 0x08;

// The class code dword holds class, subclass and interface above the
// revision in bits 7:0.
constexpr u32 kEhciClassCode = 0x0C0320;
constexpr u32 kClassCodeShift = 8;

constexpr u32 kRegisterWindow = 0x1000;
constexpr u32 kMaxCapabilities = 16;

constexpr u64 kPageBytes = 4096;
constexpr u64 kFourGiB = 1ull << 32;
constexpr u32 kFrameListEntries = 1024;

// Where the parts of a device sit in its page. Every queue head and qTD
// slot is 32-byte aligned and none crosses the page.
constexpr u32 kEp0QhOffset = 0;
constexpr u32 kInQhOffset = 128;
constexpr u32 kOutQhOffset = 256;
constexpr u32 kDeadQtdOffset = 384;
constexpr u32 kControlQtdOffset = 448;
constexpr u32 kControlQtds = 3;
constexpr u32 kInQtdOffset = 1024;
constexpr u32 kOutQtdOffset = 2048;
constexpr u32 kBulkQtds = 16;
constexpr u32 kBufferOffset = 3072;
constexpr u32 kControlBufferBytes = 512;
constexpr u32 kSetupOffset = 3584;

static_assert(kControlQtdOffset + kControlQtds * sizeof(QtdSlot) <= kInQtdOffset);
static_assert(kInQtdOffset + kBulkQtds * sizeof(QtdSlot) <= kOutQtdOffset);
static_assert(kOutQtdOffset + kBulkQtds * sizeof(QtdSlot) <= kBufferOffset);
static_assert(kBufferOffset + kControlBufferBytes <= kSetupOffset);
static_assert(kSetupOffset + 8 <= kPageBytes);
static_assert(kOutQhOffset + sizeof(QhSlot) <= kDeadQtdOffset);

// Every qTD of a bulk chain but the last carries at least four pages: a
// qTD spans five pages less the offset of its first byte, cut down to a
// whole number of 512-byte packets.
constexpr u32 kMinQtdBytes = 4 * kQtdPageBytes;
constexpr u32 kMaxBulkBytes = (kBulkQtds - 1) * kMinQtdBytes;

constexpr u64 kRegisterTimeoutUs = 1000000;
constexpr u64 kHandoffTimeoutUs = 1000000;
// USB 2.0 7.1.7.3: a port is powered and its connection debounced for
// 100 ms before the first reset; root port power takes up to 20 ms on top.
constexpr u64 kPowerOnUs = 20000;
constexpr u64 kDebounceUs = 100000;
// EHCI 2.3.9: the controller ends a reset within 2 ms of the write, and
// has the port enabled by then.
constexpr u64 kPortResetEndUs = 2000;
// 9.2.6.3: a device takes an address within 2 ms; Linux gives it 10.
constexpr u64 kAddressRecoveryUs = 10000;
// One micro-frame is 125 us; the doorbell is answered within two frames,
// so this is far beyond what a working controller needs.
constexpr u64 kAsyncAdvanceTimeoutUs = 100000;
// 9.2.6.4 gives a device 5 s for a whole request, as Linux waits.
constexpr u64 kControlTimeoutUs = 5000000;
constexpr u64 kStorageDrainUs = 2000000;
constexpr u8 kMaxAddress = 127;

// A device that fails while it is brought up is reset and tried again, with
// more time each try, as Linux does. 7.1.7.5: a root port drives reset for
// at least 50 ms; 7.1.7.5 asks 10 ms of recovery after it, to which Linux
// adds 40. A try waits that long for each control transfer, at most, and
// before all but the first the connection is debounced again.
constexpr u32 kEnumerateTries = 3;
constexpr u64 kTryResetUs[kEnumerateTries] = {50000, 100000, 200000};
constexpr u64 kTryRecoveryUs[kEnumerateTries] = {50000, 100000, 200000};
constexpr u64 kTryControlTimeoutUs[kEnumerateTries] = {1000000, 2000000, 5000000};
// The first look at the device descriptor: 64 bytes as Windows and Linux
// ask, which some devices count on, and 8 on the last try, as Linux's old
// scheme does.
constexpr u16 kTryFirstRead[kEnumerateTries] = {64, 64, 8};
// A transfer that failed in a try is run up to this many times, this far
// apart.
constexpr u32 kStepTries = 3;
constexpr u64 kStepRetryUs = 10000;

// UHCI companions, stopped before the EHCI controller is started: the
// legacy support register in PCI configuration space, whose write-one-to-
// clear bits 15 and 11:8 are cleared and every trap, SMI and interrupt
// enable turned off, as Linux does, and the I/O registers at BAR4.
constexpr u32 kUhciClassCode = 0x0C0300;
constexpr u8 kUhciLegacySupport = 0xC0;
constexpr u32 kUhciLegacyClear = 0x8F00;
constexpr u8 kUhciIoBar = 0x20;
constexpr u16 kUhciCommand = 0x00;
constexpr u16 kUhciInterrupts = 0x04;
constexpr u16 kUhciReset = 1u << 1;
constexpr u32 kPciCommandIoSpace = 1u << 0;
constexpr u64 kUhciResetUs = 10000;
// Intel's own USB 2.0 SMI enables, beside the standard ones: written as
// zero, which turns off every enable and clears no status.
constexpr u16 kIntelVendor = 0x8086;
constexpr u8 kIntelUsb2Smi = 0x70;

constexpr const char* kErrorNoBar = "controller has no memory BAR";
constexpr const char* kErrorBar64 = "controller registers lie above 4 GiB";
constexpr const char* kErrorMap = "cannot map controller registers";
constexpr const char* kErrorHalt = "controller does not halt";
constexpr const char* kErrorReset = "controller does not finish its reset";
constexpr const char* kErrorMemory = "no memory below 4 GiB for controller structures";
constexpr const char* kErrorRun = "controller does not run its schedule";

// Orders the writes to the queue elements before the write that hands them
// to the controller.
void memory_fence() {
    asm volatile("mfence" : : : "memory");
}

u32 read32(const volatile u8* base, u32 offset) {
    return *reinterpret_cast<const volatile u32*>(base + offset);
}

void write32(volatile u8* base, u32 offset, u32 value) {
    *reinterpret_cast<volatile u32*>(base + offset) = value;
}

// Polls a 32-bit register until the bits in `mask` equal `value`, or
// `timeout_us` pass.
bool wait_bits(const volatile u8* base, u32 offset, u32 mask, u32 value,
               u64 timeout_us = kRegisterTimeoutUs) {
    return io_wait([&] { return (read32(base, offset) & mask) == value; }, timeout_us);
}

// The queue elements are shared with the controller, which writes them
// behind the compiler's back.
u32 load(const u32& word) {
    return __atomic_load_n(&word, __ATOMIC_ACQUIRE);
}

void store(u32& word, u32 value) {
    __atomic_store_n(&word, value, __ATOMIC_RELEASE);
}

u32 cpu_number() {
    return this_cpu().cpu_id;
}

constexpr bool fits_below_4g(u64 phys, u64 bytes) {
    return phys + bytes <= kFourGiB;
}

void write_hex4(u32 value) {
    char text[5];
    const usize count = format_u64(text, sizeof(text), value, 16);
    for (usize i = count; i < 4; ++i) {
        serial::write_char('0');
    }
    serial::write(text);
}

void write_decimal(u32 value) {
    char text[12];
    format_u64(text, sizeof(text), value, 10);
    serial::write(text);
}

void write_hex8(u32 value) {
    write_hex4(value >> 16);
    write_hex4(value & 0xFFFFu);
}

void write_port_prefix(u32 number, u32 port) {
    serial::write("usb: ehci ");
    write_decimal(number);
    serial::write(" port ");
    write_decimal(port + 1);
    serial::write(": ");
}

// What the firmware left in the legacy support capability.
struct Handoff {
    bool kept = false;
    u32 support = 0;
    u32 control = 0;
};

// Hands the legacy support capability over: OS ownership on, then a wait for
// the firmware to drop its own, then every SMI enable off. A BIOS bit the
// firmware does not drop in time is cleared here, as Linux does.
void take_legacy_capability(PciAddress address, u8 offset, Handoff& out) {
    const u8 control = static_cast<u8>(offset + 4);
    const u32 support = pci_read32(address, offset);
    const u32 smi = pci_read32(address, control);
    pci_write32(address, offset, support | kLegacyOsOwned);
    if (!io_wait([&] { return (pci_read32(address, offset) & kLegacyBiosOwned) == 0; },
                 kHandoffTimeoutUs)) {
        out.kept = true;
        out.support = support;
        out.control = smi;
        pci_write32(address, offset, pci_read32(address, offset) & ~kLegacyBiosOwned);
    }
    pci_write32(address, control, kLegacyControlClear);
}

Handoff take_from_firmware(PciAddress address, u32 hccparams) {
    Handoff handoff;
    u32 offset = eecp_offset(hccparams);
    for (u32 n = 0; n < kMaxCapabilities && offset != 0 && offset < 0x100; ++n) {
        const u32 header = pci_read32(address, static_cast<u8>(offset));
        if ((header & 0xFFu) == kLegacyCapabilityId) {
            take_legacy_capability(address, static_cast<u8>(offset), handoff);
        }
        offset = next_capability(header);
    }
    return handoff;
}

// Stops a UHCI controller the firmware may still be running: its legacy
// keyboard emulation and SMIs off, then a reset, interrupts off and the
// schedule stopped, as Linux does to every UHCI controller before its own
// driver starts.
void stop_uhci(PciAddress address) {
    const u32 legacy = pci_read32(address, kUhciLegacySupport);
    pci_write32(address, kUhciLegacySupport, (legacy & 0xFFFF0000u) | kUhciLegacyClear);
    const u32 bar = pci_read32(address, kUhciIoBar);
    if ((pci_read32(address, kPciCommandOffset) & kPciCommandIoSpace) == 0 || (bar & 1u) == 0) {
        return;
    }
    const u16 base = static_cast<u16>(bar & 0xFFE0u);
    if (base == 0) {
        return;
    }
    outw(static_cast<u16>(base + kUhciCommand), kUhciReset);
    io_wait([&] { return (inw(static_cast<u16>(base + kUhciCommand)) & kUhciReset) == 0; },
            kUhciResetUs);
    outw(static_cast<u16>(base + kUhciInterrupts), 0);
    outw(static_cast<u16>(base + kUhciCommand), 0);
}

// Stops the UHCI functions of the EHCI controller's PCI device, which on
// Intel chipsets are its companions. Returns how many there were.
u32 stop_companions(PciAddress ehci) {
    u32 stopped = 0;
    for (u32 function = 0; function < 8; ++function) {
        const PciAddress address{ehci.bus, ehci.device, static_cast<u8>(function)};
        if (function == ehci.function ||
            (pci_read32(address, kPciVendorOffset) & 0xFFFFu) == 0xFFFFu ||
            (pci_read32(address, kPciClassOffset) >> kClassCodeShift) != kUhciClassCode) {
            continue;
        }
        stop_uhci(address);
        ++stopped;
    }
    return stopped;
}

UsbXfer pipe_control(void* ctx, u32 generation, const SetupPacket& setup, u8* data,
                     u32& transferred) {
    Ehci::Device& device = *static_cast<Ehci::Device*>(ctx);
    return device.owner->storage_control(device, generation, setup, data, transferred);
}

UsbXfer pipe_bulk(void* ctx, u32 generation, bool in, u64 phys, u32 length, u32& transferred) {
    Ehci::Device& device = *static_cast<Ehci::Device*>(ctx);
    return device.owner->storage_bulk(device, generation, in, phys, length, transferred);
}

bool pipe_clear_halt(void* ctx, u32 generation, u8 endpoint) {
    Ehci::Device& device = *static_cast<Ehci::Device*>(ctx);
    return device.owner->storage_clear_halt(device, generation, endpoint);
}

void pipe_set_bulk_timeout(void* ctx, u32 generation, u64 timeout_us) {
    Ehci::Device& device = *static_cast<Ehci::Device*>(ctx);
    device.owner->set_bulk_timeout(device, generation, timeout_us);
}

struct FindState {
    PciAddress* out;
    u32 capacity;
    u32 found;
};

bool match_controller(void* context, PciAddress address, u16, u16) {
    if ((pci_read32(address, kPciClassOffset) >> kClassCodeShift) != kEhciClassCode) {
        return false;
    }
    FindState& state = *static_cast<FindState*>(context);
    if (state.out != nullptr && state.found < state.capacity) {
        state.out[state.found] = address;
    }
    ++state.found;
    return false;
}

// Fills one qTD for `bytes` at `phys`.
void fill_qtd(QtdSlot& slot, u32 next, u32 alt_next, u32 token, u32 phys) {
    slot = QtdSlot{};
    slot.qtd.next = next;
    slot.qtd.alt_next = alt_next;
    fill_qtd_buffers(slot.qtd, phys);
    slot.qtd.token = token;
}

}

u32 ehci_find(PciAddress* out, u32 capacity) {
    FindState state{out, capacity, 0};
    pci_scan(&match_controller, &state);
    return state.found;
}

bool Ehci::quiesce() {
    if (operational_ == nullptr) {
        return true;
    }
    running_ = false;
    // Run off first: a reset of a running controller is undefined. One that
    // does not halt in time gets the reset anyway, as the last way left to
    // stop it; whether it stopped is read back afterwards.
    write32(operational_, kUsbCmd, read32(operational_, kUsbCmd) & ~(kCmdRun | kCmdAsyncEnable));
    wait_bits(operational_, kUsbSts, kStsHalted, kStsHalted);
    write32(operational_, kUsbCmd, kCmdReset);
    const bool reset = wait_bits(operational_, kUsbCmd, kCmdReset, 0);
    // The reset clears it too; written again so the ports are the
    // companions' whatever the controller did.
    write32(operational_, kConfigFlag, 0);
    return reset && (read32(operational_, kUsbSts) & kStsHalted) != 0 &&
           (read32(operational_, kUsbCmd) & kCmdRun) == 0;
}

bool Ehci::controller_alive() const {
    return running_ && (read32(operational_, kUsbSts) & kStsHalted) == 0;
}

bool Ehci::init(PciAddress address, u32 number, MmioMapper& mmio, PhysAllocator& pages,
                const char*& error) {
    *this = Ehci{};
    error = nullptr;
    address_ = address;
    number_ = number;

    const u32 bar_low = pci_read32(address, kPciBar0Offset);
    u32 bar_high = 0;
    if ((bar_low & 1u) == 0 && ((bar_low >> 1) & 3u) == 2) {
        bar_high = pci_read32(address, static_cast<u8>(kPciBar0Offset + 4));
    }
    const PciBar bar = pci_decode_bar(bar_low, bar_high);
    if (bar.is_io || bar.phys == 0) {
        error = kErrorNoBar;
        return false;
    }
    if (bar.phys >= (1ull << 52)) {
        error = kErrorBar64;
        return false;
    }

    // Memory decoding and bus mastering: the registers are reached through
    // the window and the controller reads its queues from memory.
    const u32 pci_command = pci_read32(address, kPciCommandOffset) & 0xFFFFu;
    pci_write32(address, kPciCommandOffset,
                pci_command | kPciCommandMemorySpace | kPciCommandBusMaster);

    volatile u8* registers = static_cast<volatile u8*>(mmio.map(bar.phys, kRegisterWindow));
    if (registers == nullptr) {
        error = kErrorMap;
        return false;
    }
    const u32 caplength = read32(registers, kCapLength) & 0xFFu;
    const u32 hcsparams = read32(registers, kHcsParams);
    const u32 hccparams = read32(registers, kHccParams);
    ports_ = ehci::port_count(hcsparams);
    port_power_ = (hcsparams & kHcsPortPowerControl) != 0;
    if (caplength + ehci::port_offset(ports_) > kRegisterWindow) {
        error = kErrorMap;
        return false;
    }

    // The firmware's legacy support lives in PCI configuration space; it
    // lets go before the controller is touched. Firmware that does not may
    // still run USB code from SMIs, which could reset the ports or take the
    // device behind this driver's back, so Intel's own SMI enables are shut
    // too.
    const Handoff handoff = take_from_firmware(address, hccparams);
    if (handoff.kept) {
        firmware_kept_ = true;
        legacy_support_ = handoff.support;
        legacy_control_ = handoff.control;
        if ((pci_read32(address, kPciVendorOffset) & 0xFFFFu) == kIntelVendor) {
            intel_smi_ = pci_read32(address, kIntelUsb2Smi);
            pci_write32(address, kIntelUsb2Smi, 0);
        }
    }
    // Firmware that lets go of this controller may go on with the companions,
    // whose legacy emulation takes what is sent to the PS/2 controller.
    companions_stopped_ = stop_companions(address);
    operational_ = registers + caplength;

    write32(operational_, kUsbIntr, 0);
    if ((read32(operational_, kUsbSts) & kStsHalted) == 0) {
        write32(operational_, kUsbCmd,
                read32(operational_, kUsbCmd) & ~(kCmdRun | kCmdAsyncEnable | kCmdPeriodicEnable));
        if (!wait_bits(operational_, kUsbSts, kStsHalted, kStsHalted)) {
            error = kErrorHalt;
            return false;
        }
    }
    write32(operational_, kUsbCmd, kCmdReset);
    if (!wait_bits(operational_, kUsbCmd, kCmdReset, 0)) {
        error = kErrorReset;
        return false;
    }
    write32(operational_, kUsbIntr, 0);
    write32(operational_, kUsbSts, kStsChanges);

    // One page for the schedule head, one for the periodic frame list that
    // stays disabled but holds a valid, empty list all the same.
    const u64 head_page = pages.alloc_pages(1);
    const u64 frame_list = pages.alloc_pages(1);
    if (head_page == 0 || frame_list == 0 || !fits_below_4g(head_page, kPageBytes) ||
        !fits_below_4g(frame_list, kPageBytes)) {
        error = kErrorMemory;
        return false;
    }
    u32* frames = reinterpret_cast<u32*>(pages.to_ptr(frame_list));
    for (u32 i = 0; i < kFrameListEntries; ++i) {
        frames[i] = kLinkTerminate;
    }
    head_phys_ = static_cast<u32>(head_page);
    frame_list_phys_ = static_cast<u32>(frame_list);
    head_ = reinterpret_cast<QhSlot*>(pages.to_ptr(head_page));
    // The head of reclamation: linked to itself, halted so the controller
    // never runs a transfer from it.
    *head_ = QhSlot{};
    head_->qh.horizontal = qh_link(head_phys_);
    head_->qh.characteristics = qh_characteristics(0, 0, 64, false, true);
    head_->qh.capabilities = kQhMultOne;
    head_->qh.next = kLinkTerminate;
    head_->qh.alt_next = kLinkTerminate;
    head_->qh.token = kQtdHalted;

    if ((hccparams & kHccAddressing64) != 0) {
        write32(operational_, kCtrlDsSegment, 0);
    }
    write32(operational_, kPeriodicListBase, static_cast<u32>(frame_list));
    write32(operational_, kAsyncListAddr, head_phys_);
    memory_fence();
    write32(operational_, kUsbCmd, kCmdThreshold8 | kCmdAsyncEnable | kCmdRun);
    if (!wait_bits(operational_, kUsbSts, kStsHalted, 0) ||
        !wait_bits(operational_, kUsbSts, kStsAsyncRunning, kStsAsyncRunning)) {
        error = kErrorRun;
        return false;
    }
    // Every root port is this controller's from here on; the read flushes
    // the write before the ports are looked at.
    write32(operational_, kConfigFlag, 1);
    (void)read32(operational_, kConfigFlag);
    if (port_power_) {
        for (u32 port = 0; port < ports_; ++port) {
            const u32 status = read32(operational_, port_offset(port));
            write32(operational_, port_offset(port), port_write(status, kPortPower, 0));
        }
        sleep_us(kPowerOnUs);
    }
    running_ = true;
    return true;
}

void Ehci::link_queue(Queue& queue) {
    schedule_lock_.lock(cpu_number());
    if (!queue.linked && linked_count_ < kMaxLinked) {
        // New queue heads go right after the head, which points on to the
        // rest; the controller sees the whole ring at every moment.
        store(queue.qh->qh.horizontal, load(head_->qh.horizontal));
        memory_fence();
        store(head_->qh.horizontal, qh_link(queue.qh_phys));
        for (u32 i = linked_count_; i > 0; --i) {
            linked_[i] = linked_[i - 1];
        }
        linked_[0] = &queue;
        ++linked_count_;
        queue.linked = true;
    }
    schedule_lock_.unlock();
}

// The queue head is skipped from here on, but the controller may still hold
// it or be about to follow its horizontal link, which stays as it is.
void Ehci::unlink_queue_locked(Queue& queue) {
    for (u32 i = 0; i < linked_count_; ++i) {
        if (linked_[i] != &queue) {
            continue;
        }
        QhSlot* previous = i == 0 ? head_ : linked_[i - 1]->qh;
        store(previous->qh.horizontal, load(queue.qh->qh.horizontal));
        memory_fence();
        for (u32 n = i; n + 1 < linked_count_; ++n) {
            linked_[n] = linked_[n + 1];
        }
        --linked_count_;
        linked_[linked_count_] = nullptr;
        break;
    }
    queue.linked = false;
}

// Rings the Interrupt on Async Advance doorbell and waits for its answer,
// after which the controller holds no queue head that was out of the
// schedule when the doorbell rang. A controller that stopped holds none.
bool Ehci::async_advance_locked() {
    const u32 status = read32(operational_, kUsbSts);
    if ((status & kStsHalted) != 0 || (status & kStsAsyncRunning) == 0) {
        return true;
    }
    write32(operational_, kUsbSts, kStsAsyncAdvance);
    write32(operational_, kUsbCmd, read32(operational_, kUsbCmd) | kCmdAsyncDoorbell);
    return io_wait(
        [&] {
            const u32 now = read32(operational_, kUsbSts);
            if ((now & kStsAsyncAdvance) != 0) {
                write32(operational_, kUsbSts, kStsAsyncAdvance);
                return true;
            }
            return (now & kStsHalted) != 0;
        },
        kAsyncAdvanceTimeoutUs);
}

// Waits until the controller has let go of a queue head taken out of the
// schedule. The doorbell handshake runs twice, as a controller may still
// write the overlay back after answering the first. An overlay left active
// is read across one more handshake: one that still changes then is being
// worked on, and the queue head is not the host's.
bool Ehci::release_queue_locked(Queue& queue) {
    if (!async_advance_locked() || !async_advance_locked()) {
        return false;
    }
    const Qh& qh = queue.qh->qh;
    const u32 token = load(qh.token);
    if (!qtd_active(token)) {
        return true;
    }
    const u32 current = load(qh.current);
    if (!async_advance_locked()) {
        return false;
    }
    return load(qh.token) == token && load(qh.current) == current;
}

bool Ehci::reset_queue(Queue& queue, bool toggle_reset, bool relink) {
    schedule_lock_.lock(cpu_number());
    unlink_queue_locked(queue);
    const bool released = release_queue_locked(queue);
    schedule_lock_.unlock();
    if (!released) {
        return false;
    }
    // The controller is done with the queue head, so its overlay is the
    // host's to rewrite: idle, nothing halted, no qTD to go to.
    Qh& qh = queue.qh->qh;
    const u32 token = idle_overlay_token(load(qh.token));
    store(qh.current, 0);
    store(qh.next, kLinkTerminate);
    store(qh.alt_next, kLinkTerminate);
    for (u32 i = 0; i < 5; ++i) {
        store(qh.buffer[i], 0);
        store(queue.qh->buffer_high[i], 0);
    }
    store(qh.token, toggle_reset ? 0 : token);
    if (relink) {
        link_queue(queue);
    }
    return true;
}

void Ehci::start_queue(Queue& queue, u32 first) {
    Qh& qh = queue.qh->qh;
    // The overlay is idle but may still name qTDs of the last chain: a short
    // packet leaves it on the dead qTD with bytes left, and its Next pointer
    // on the qTD after the short one. Next goes to Terminate first so no
    // step on the way sends the controller to a stale qTD; the new chain is
    // named last.
    store(qh.next, kLinkTerminate);
    store(qh.alt_next, kLinkTerminate);
    store(qh.token, idle_overlay_token(load(qh.token)));
    memory_fence();
    store(qh.next, qtd_link(first));
    memory_fence();
}

bool Ehci::wait_chain(const Queue& queue, const u32* lengths, u32 count, bool short_ends,
                      u64 timeout_us, ChainStatus& out, const bool* present) {
    u32 tokens[kBulkQtds] = {};
    const bool finished = io_wait(
        [&] {
            for (u32 i = 0; i < count; ++i) {
                tokens[i] = load(queue.qtds[i].qtd.token);
            }
            out = chain_status(tokens, lengths, count, short_ends);
            const bool gone = present != nullptr && !__atomic_load_n(present, __ATOMIC_ACQUIRE);
            return out.state != ChainState::Busy || !controller_alive() || gone;
        },
        timeout_us);
    if (!finished || !controller_alive()) {
        return false;
    }
    return out.state != ChainState::Busy;
}

void Ehci::init_queue(Queue& queue, Device& device, u32 qh_offset, u32 qtd_offset, u32 qtds,
                      u32 characteristics, u16 max_packet) {
    queue = Queue{};
    queue.qh = reinterpret_cast<QhSlot*>(device.page + qh_offset);
    queue.qh_phys = static_cast<u32>(device.page_phys + qh_offset);
    queue.qtds = reinterpret_cast<QtdSlot*>(device.page + qtd_offset);
    queue.qtds_phys = static_cast<u32>(device.page_phys + qtd_offset);
    queue.qtd_count = qtds;
    queue.max_packet = max_packet;
    *queue.qh = QhSlot{};
    Qh& qh = queue.qh->qh;
    qh.horizontal = kLinkTerminate;
    qh.characteristics = characteristics;
    qh.capabilities = kQhMultOne;
    qh.next = kLinkTerminate;
    qh.alt_next = kLinkTerminate;
}

// Runs one control transfer on the device's default endpoint: setup, an
// optional data stage through the device's buffer, status. The data stage
// is one qTD, since the buffer is 512 bytes inside one page, and its
// alternate pointer leads to the status stage so a short IN still ends
// with one. The toggles come from the qTDs.
Ehci::ControlResult Ehci::control_transfer(Device& device, const SetupPacket& setup) {
    const u16 length = setup.length;
    const bool in = (setup.request_type & 0x80u) != 0;
    if (length > kControlBufferBytes) {
        return ControlResult{UsbXfer::Error, 0};
    }
    Queue& queue = device.ep0;
    __builtin_memcpy(device.setup, &setup, sizeof setup);
    const u32 setup_qtd = queue.qtds_phys;
    const u32 data_qtd = queue.qtds_phys + sizeof(QtdSlot);
    const u32 status_qtd = length == 0 ? data_qtd : data_qtd + sizeof(QtdSlot);
    const u32 status_index = length == 0 ? 1 : 2;

    fill_qtd(queue.qtds[0], qtd_link(length == 0 ? status_qtd : data_qtd), kLinkTerminate,
             make_qtd_token(Pid::Setup, 8, false), device.setup_phys);
    if (length != 0) {
        fill_qtd(queue.qtds[1], qtd_link(status_qtd), qtd_link(status_qtd),
                 make_qtd_token(in ? Pid::In : Pid::Out, length, true), device.buffer_phys);
    }
    const Pid status_pid = length == 0 || !in ? Pid::In : Pid::Out;
    fill_qtd(queue.qtds[status_index], kLinkTerminate, kLinkTerminate,
             make_qtd_token(status_pid, 0, true), device.buffer_phys);
    start_queue(queue, setup_qtd);

    const u32 lengths[] = {8, length == 0 ? 0u : length, 0};
    ChainStatus status;
    const u64 timeout_us =
        device.control_timeout_us != 0 ? device.control_timeout_us : kControlTimeoutUs;
    const bool ended =
        wait_chain(queue, lengths, status_index + 1, false, timeout_us, status);
    ControlResult result;
    const u32 received = length == 0 || status.bytes < 8 ? 0 : status.bytes - 8;
    result.received = received > length ? length : received;
    result.token = ended && status.state == ChainState::Halted
                       ? status.token
                       : load(queue.qtds[status.stop].qtd.token);
    result.stage = status.stop == 0 ? 0 : status.stop == status_index ? 2 : 1;
    if (!ended) {
        if (!reset_queue(queue, false, true)) {
            __atomic_store_n(&device.present, false, __ATOMIC_SEQ_CST);
            device.stuck = true;
        }
        result.result = UsbXfer::Timeout;
        return result;
    }
    if (status.state == ChainState::Halted) {
        // The default endpoint takes the next SETUP whatever it answered
        // before; only the host side needs to be put back.
        if (!reset_queue(queue, false, true)) {
            __atomic_store_n(&device.present, false, __ATOMIC_SEQ_CST);
            device.stuck = true;
        }
        result.result = halt_is_stall(status.token) ? UsbXfer::Stall : UsbXfer::Error;
        return result;
    }
    result.result = UsbXfer::Ok;
    return result;
}

bool Ehci::control_step(Device& device, const char* name, const SetupPacket& setup, u32 least,
                        ControlResult& out) {
    for (u32 n = 0; n < kStepTries; ++n) {
        if (n > 0) {
            sleep_us(kStepRetryUs);
        }
        out = control_transfer(device, setup);
        if (out.result == UsbXfer::Ok && out.received >= least) {
            return true;
        }
        if (out.result == UsbXfer::Timeout || !device.present || !controller_alive()) {
            break;
        }
    }
    fail_step(name, nullptr, out, setup.length);
    return false;
}

void Ehci::fail_step(const char* name, const char* why, const ControlResult& result,
                     u16 wanted) {
    failure_ = StepFailure{name, why, result, wanted};
}

// For example
//   usb: ehci 0 port 1: try 1/3 config descriptor: error in data, 0 of 9 bytes,
//   token 80090d48, portsc 00001005, usbsts 0000a000
// on one line.
void Ehci::log_failure(u32 port, u32 attempt) {
    static constexpr const char* kStages[] = {"setup", "data", "status"};
    const StepFailure& f = failure_;
    write_port_prefix(number_, port);
    serial::write("try ");
    write_decimal(attempt + 1);
    serial::write_char('/');
    write_decimal(kEnumerateTries);
    serial::write_char(' ');
    serial::write(f.step != nullptr ? f.step : "setup");
    serial::write(": ");
    if (f.why != nullptr) {
        serial::write(f.why);
    } else {
        switch (f.result.result) {
        case UsbXfer::Ok:
            serial::write("short");
            break;
        case UsbXfer::Stall:
            serial::write("stall");
            break;
        case UsbXfer::Error:
            serial::write("error");
            break;
        case UsbXfer::Timeout:
            serial::write("timeout");
            break;
        case UsbXfer::Stuck:
            serial::write("stuck");
            break;
        }
        if (f.result.result != UsbXfer::Ok) {
            serial::write(" in ");
            serial::write(kStages[f.result.stage < 3 ? f.result.stage : 0]);
        }
    }
    serial::write(", ");
    write_decimal(f.result.received);
    serial::write(" of ");
    write_decimal(f.wanted);
    serial::write(" bytes, token ");
    write_hex8(f.result.token);
    serial::write(", portsc ");
    write_hex8(read32(operational_, port_offset(port)));
    serial::write(", usbsts ");
    write_hex8(read32(operational_, kUsbSts));
    serial::write_char('\n');
    log_interference();
}

void Ehci::log_interference() {
    const u32 command = read32(operational_, kUsbCmd);
    const u32 interrupts = read32(operational_, kUsbIntr);
    const u32 config = read32(operational_, kConfigFlag);
    const u32 periodic = read32(operational_, kPeriodicListBase);
    // ASYNCLISTADDR follows the controller round the ring, so it only has
    // to name a queue head of this driver's: the head or one in a device's
    // page.
    const u32 async = read32(operational_, kAsyncListAddr);
    bool ours = (async & ~0xFFFu) == head_phys_;
    schedule_lock_.lock(cpu_number());
    for (u32 i = 0; i < linked_count_ && !ours; ++i) {
        ours = (async & ~0xFFFu) == (linked_[i]->qh_phys & ~0xFFFu);
    }
    schedule_lock_.unlock();
    const bool runs = (command & (kCmdRun | kCmdAsyncEnable)) == (kCmdRun | kCmdAsyncEnable);
    if (runs && ours && interrupts == 0 && (config & 1u) != 0 &&
        (periodic & ~0xFFFu) == frame_list_phys_) {
        return;
    }
    serial::write("usb: ehci ");
    write_decimal(number_);
    serial::write(": changed by someone else: usbcmd ");
    write_hex8(command);
    serial::write(", usbintr ");
    write_hex8(interrupts);
    serial::write(", configflag ");
    write_hex8(config);
    serial::write(", async ");
    write_hex8(async);
    serial::write(", periodic ");
    write_hex8(periodic);
    serial::write_char('\n');
}

void Ehci::log_firmware() const {
    if (!firmware_kept_) {
        return;
    }
    serial::write("usb: ehci ");
    write_decimal(number_);
    serial::write(": firmware kept it (usblegsup ");
    write_hex8(legacy_support_);
    serial::write(", usblegctlsts ");
    write_hex8(legacy_control_);
    serial::write(", smi ");
    write_hex8(intel_smi_);
    serial::write("); taken, ");
    write_decimal(companions_stopped_);
    serial::write(" companions stopped\n");
}

bool Ehci::prepare_device(Device& device, u32 port, PhysAllocator& pages) {
    device = Device{.owner = this};
    const u64 page = pages.alloc_pages(1);
    if (page == 0) {
        return false;
    }
    if (!fits_below_4g(page, kPageBytes)) {
        pages.free_pages(page, 1);
        return false;
    }
    device.port = port;
    device.page_phys = page;
    device.page = pages.to_ptr(page);
    __builtin_memset(device.page, 0, kPageBytes);
    const u32 base = static_cast<u32>(page);
    // The qTD a short bulk packet leads to: never active, so the queue
    // stops there.
    QtdSlot& dead = *reinterpret_cast<QtdSlot*>(device.page + kDeadQtdOffset);
    dead = QtdSlot{};
    dead.qtd.next = kLinkTerminate;
    dead.qtd.alt_next = kLinkTerminate;
    device.dead_phys = base + kDeadQtdOffset;
    device.setup = device.page + kSetupOffset;
    device.setup_phys = base + kSetupOffset;
    device.buffer = device.page + kBufferOffset;
    device.buffer_phys = base + kBufferOffset;
    // A high speed default endpoint takes 64-byte packets.
    init_queue(device.ep0, device, kEp0QhOffset, kControlQtdOffset, kControlQtds,
               qh_characteristics(0, 0, 64, true, false), 64);
    link_queue(device.ep0);
    __atomic_store_n(&device.present, true, __ATOMIC_SEQ_CST);
    return true;
}

// Takes the device's queue heads out of the schedule and gives its page
// back. A controller that does not confirm it let go keeps the page, which
// it may still read.
bool Ehci::release_device(Device& device, PhysAllocator& pages) {
    if (device.page == nullptr) {
        return true;
    }
    // A stuck device lost a queue head the controller never confirmed it
    // let go of.
    bool released = !device.stuck;
    Queue* const queues[] = {&device.ep0, &device.in, &device.out};
    for (Queue* queue : queues) {
        if (queue->linked && !reset_queue(*queue, true, false)) {
            released = false;
        }
    }
    if (released) {
        pages.free_pages(device.page_phys, 1);
    }
    // The owner stays: a late caller of the old pipe reads it.
    device = Device{.owner = this};
    return released;
}

// Resets a port. True when the reset ended; `after` then says what the
// port is.
bool Ehci::reset_port(u32 port, u64 reset_us, PortAfterReset& after) {
    const u32 offset = port_offset(port);
    // A reset is started with Port Enabled written as zero.
    write32(operational_, offset,
            port_write(read32(operational_, offset), kPortReset, kPortEnabled));
    sleep_us(reset_us);
    write32(operational_, offset, port_write(read32(operational_, offset), 0, kPortReset));
    const bool ended = wait_bits(operational_, offset, kPortReset, 0, kPortResetEndUs);
    // The controller has 2 ms from the write to settle the port, which may
    // be enabled a little after Port Reset reads zero.
    if (ended) {
        wait_bits(operational_, offset, kPortEnabled | kPortConnected,
                  kPortEnabled | kPortConnected, kPortResetEndUs);
    }
    after = port_after_reset(read32(operational_, offset));
    return ended;
}

void Ehci::scan(PhysAllocator& pages) {
    if (!running_) {
        return;
    }
    pages_ = &pages;
    // The connections are debounced once for all ports.
    sleep_us(kDebounceUs);
    for (u32 port = 0; port < ports_; ++port) {
        const u32 offset = port_offset(port);
        const u32 status = read32(operational_, offset);
        // Clears the change bits it read, keeping everything else.
        write32(operational_, offset, port_write(status, status & kPortChanges, 0));
        if ((status & kPortOwner) != 0) {
            continue;
        }
        u32 index = 0;
        bring_up_port(port, status, index);
    }
}

// Resets the port whose status was read as `status` and brings its device
// up. Logs a line for each port with a device on it.
Ehci::Attach Ehci::bring_up_port(u32 port, u32 status, u32& index) {
    const u32 offset = port_offset(port);
    const PortAction action = port_action(status);
    if (action == PortAction::Empty) {
        return Attach::Other;
    }
    if (action == PortAction::Companion) {
        write_port_prefix(number_, port);
        serial::write("low speed device, left to the companion\n");
        write32(operational_, offset, port_write(status, kPortOwner, 0));
        return Attach::Other;
    }
    for (u32 attempt = 0; attempt < kEnumerateTries; ++attempt) {
        if (attempt > 0) {
            // Debounced again before the next reset, as a device that just
            // failed may be dropping off the bus.
            sleep_us(kDebounceUs);
            const u32 now = read32(operational_, offset);
            write32(operational_, offset, port_write(now, now & kPortChanges, 0));
            if ((now & kPortConnected) == 0) {
                write_port_prefix(number_, port);
                serial::write("device gone, portsc ");
                write_hex8(now);
                serial::write_char('\n');
                return Attach::Failed;
            }
        }
        PortAfterReset after = PortAfterReset::Gone;
        if (!reset_port(port, kTryResetUs[attempt], after) || after == PortAfterReset::Stuck) {
            write_port_prefix(number_, port);
            serial::write("reset does not end, portsc ");
            write_hex8(read32(operational_, offset));
            serial::write_char('\n');
            return Attach::Failed;
        }
        if (after == PortAfterReset::Gone) {
            write_port_prefix(number_, port);
            serial::write("device gone during reset, portsc ");
            write_hex8(read32(operational_, offset));
            serial::write_char('\n');
            continue;
        }
        if (after == PortAfterReset::Companion && attempt > 0) {
            // It was high speed on the first try: a chirp that went wrong.
            write_port_prefix(number_, port);
            serial::write("not enabled after reset, portsc ");
            write_hex8(read32(operational_, offset));
            serial::write_char('\n');
            continue;
        }
        if (after == PortAfterReset::Companion) {
            write_port_prefix(number_, port);
            serial::write("full speed device, left to the companion\n");
            write32(operational_, offset,
                    port_write(read32(operational_, offset), kPortOwner, 0));
            return Attach::Other;
        }
        sleep_us(kTryRecoveryUs[attempt]);
        switch (enumerate_port(port, *pages_, index, attempt)) {
        case Try::Storage:
            return Attach::Storage;
        case Try::Other:
            return Attach::Other;
        case Try::Failed:
            log_failure(port, attempt);
            return Attach::Failed;
        case Try::Again:
            log_failure(port, attempt);
            break;
        }
        if (!controller_alive()) {
            return Attach::Failed;
        }
    }
    return Attach::Failed;
}

// The lowest free USB address, or 0 when every one is taken.
u8 Ehci::take_address() {
    for (u32 address = 1; address <= kMaxAddress; ++address) {
        u32& word = addresses_[address >> 5];
        const u32 bit = 1u << (address & 31);
        if ((word & bit) == 0) {
            word |= bit;
            return static_cast<u8>(address);
        }
    }
    return 0;
}

PortSample Ehci::sample_port(u32 port) {
    PortSample sample{};
    if (!running_ || port >= ports_) {
        sample.ours = false;
        return sample;
    }
    const u32 offset = port_offset(port);
    const u32 status = read32(operational_, offset);
    if ((status & kPortChanges) != 0) {
        write32(operational_, offset, port_write(status, status & kPortChanges, 0));
    }
    sample.connected = (status & kPortConnected) != 0;
    sample.changed = (status & kPortConnectChange) != 0;
    sample.overcurrent = (status & kPortOverCurrent) != 0;
    sample.ours = (status & kPortOwner) == 0;
    return sample;
}

Ehci::Attach Ehci::attach_port(u32 port, u32& index) {
    if (!running_ || pages_ == nullptr || port >= ports_ || port >= kMaxPorts) {
        return Attach::Failed;
    }
    const u32 status = read32(operational_, port_offset(port));
    if ((status & kPortOwner) != 0) {
        return Attach::Other;
    }
    if ((status & kPortConnected) == 0) {
        write_port_prefix(number_, port);
        serial::write("device gone before its reset\n");
        return Attach::Failed;
    }
    return bring_up_port(port, status, index);
}

const void* Ehci::port_storage(u32 port) const {
    for (u32 i = 0; i < storage_count_; ++i) {
        if (storage_[i].page != nullptr && !storage_[i].retired && storage_[i].port == port) {
            return &storage_[i];
        }
    }
    return nullptr;
}

void Ehci::retire_storage(u32 port) {
    for (u32 i = 0; i < storage_count_; ++i) {
        Device& device = storage_[i];
        if (device.page == nullptr || device.port != port) {
            continue;
        }
        __atomic_store_n(&device.present, false, __ATOMIC_SEQ_CST);
        storage_gates_[i].revoke();
    }
}

bool Ehci::detach_port(u32 port) {
    retire_storage(port);
    bool released = true;
    for (u32 i = 0; i < storage_count_; ++i) {
        Device& device = storage_[i];
        if (device.page == nullptr || device.port != port) {
            continue;
        }
        if (!io_wait([&] { return storage_gates_[i].idle(); }, kStorageDrainUs)) {
            device.retired = true;
            released = false;
            continue;
        }
        if (pages_ == nullptr) {
            device.retired = true;
            released = false;
            continue;
        }
        released = release_device(device, *pages_) && released;
    }
    if (port < kMaxPorts && port_address_[port] != 0) {
        const u8 address = port_address_[port];
        addresses_[address >> 5] &= ~(1u << (address & 31));
        port_address_[port] = 0;
    }
    return released;
}

void Ehci::reap_storage() {
    if (pages_ == nullptr) {
        return;
    }
    for (u32 i = 0; i < storage_count_; ++i) {
        Device& device = storage_[i];
        if (device.page == nullptr || !device.retired || !storage_gates_[i].idle()) {
            continue;
        }
        release_device(device, *pages_);
    }
}

// Addresses the high speed device on `port` and reads its descriptors. A
// Bulk-Only mass storage device is configured and kept; any other device
// is left unconfigured at its address, with nothing of it in the schedule,
// and its address is not used again until it is unplugged. A step that
// fails is recorded in failure_; Again asks for another port reset.
Ehci::Try Ehci::enumerate_port(u32 port, PhysAllocator& pages, u32& index, u32 attempt) {
    failure_ = StepFailure{};
    u32 entry = kMaxStorage;
    for (u32 i = 0; i < kMaxStorage && entry == kMaxStorage; ++i) {
        if (storage_[i].page == nullptr && storage_gates_[i].idle()) {
            entry = i;
        }
    }
    if (entry == kMaxStorage || port >= kMaxPorts) {
        fail_step("setup", "no room for another device", ControlResult{}, 0);
        return Try::Failed;
    }
    storage_gates_[entry].revoke();
    Device& device = storage_[entry];
    // The device's page goes back on every failure; a device whose queue
    // head the controller kept is not tried again.
    auto fail = [&]() {
        const bool stuck = device.stuck;
        release_device(device, pages);
        return stuck ? Try::Failed : Try::Again;
    };
    if (!prepare_device(device, port, pages)) {
        fail_step("setup", "no memory below 4 GiB for the device", ControlResult{}, 0);
        release_device(device, pages);
        return Try::Failed;
    }
    device.control_timeout_us = kTryControlTimeoutUs[attempt];
    if (entry >= storage_count_) {
        storage_count_ = entry + 1;
    }

    ControlResult first;
    const u16 first_read = kTryFirstRead[attempt];
    if (!control_step(device, "device descriptor", get_descriptor(kDescriptorDevice, 0, first_read),
                      8, first)) {
        return fail();
    }
    const u8 max_packet0 = device.buffer[7];
    if (max_packet0 != 64) {
        if (max_packet0 != 8 && max_packet0 != 16 && max_packet0 != 32) {
            fail_step("device descriptor", "invalid", first, first_read);
            return fail();
        }
        // The queue head is idle, so its static fields may change.
        Qh& qh = device.ep0.qh->qh;
        store(qh.characteristics, qh_characteristics(0, 0, max_packet0, true, false));
        device.ep0.max_packet = max_packet0;
    }

    if (port_address_[port] == 0) {
        port_address_[port] = take_address();
    }
    const u8 address = port_address_[port];
    if (address == 0) {
        fail_step("set address", "no USB address left", ControlResult{}, 0);
        release_device(device, pages);
        return Try::Failed;
    }
    ControlResult result;
    if (!control_step(device, "set address", set_address(address), 0, result)) {
        return fail();
    }
    sleep_us(kAddressRecoveryUs);
    device.address = address;
    Qh& ep0 = device.ep0.qh->qh;
    store(ep0.characteristics, qh_with_address(load(ep0.characteristics), address));

    if (!control_step(device, "full device descriptor", get_descriptor(kDescriptorDevice, 0, 18),
                      18, result)) {
        return fail();
    }
    DeviceDescriptor descriptor;
    if (!parse_device_descriptor(device.buffer, result.received, descriptor)) {
        fail_step("full device descriptor", "invalid", result, 18);
        return fail();
    }
    device.vendor = descriptor.vendor;
    device.product = descriptor.product;

    if (!control_step(device, "config descriptor", get_descriptor(kDescriptorConfiguration, 0, 9),
                      9, result)) {
        return fail();
    }
    const u32 total = static_cast<u32>(device.buffer[2]) |
                      (static_cast<u32>(device.buffer[3]) << 8);
    if (total < 9 || total > kControlBufferBytes) {
        fail_step("config descriptor", "invalid total length", result, 9);
        return fail();
    }
    if (!control_step(device, "full config descriptor",
                      get_descriptor(kDescriptorConfiguration, 0, static_cast<u16>(total)), total,
                      result)) {
        return fail();
    }

    const MassStorageInterface storage = find_mass_storage(device.buffer, result.received);
    if (!storage.found) {
        write_port_prefix(number_, port);
        write_hex4(device.vendor);
        serial::write_char(':');
        write_hex4(device.product);
        serial::write(descriptor.device_class == 9
                          ? " is a hub; devices behind hubs are not supported\n"
                          : " is not a mass storage device\n");
        release_device(device, pages);
        return Try::Other;
    }
    if (!configure_storage(device, storage)) {
        return fail();
    }
    device.control_timeout_us = 0;
    write_port_prefix(number_, port);
    serial::write("mass storage ");
    write_hex4(device.vendor);
    serial::write_char(':');
    write_hex4(device.product);
    if (attempt > 0) {
        serial::write(" on try ");
        write_decimal(attempt + 1);
    }
    serial::write_char('\n');
    index = entry;
    return Try::Storage;
}

// Selects the configuration and the interface setting, asks for the number
// of logical units and puts a queue head for each bulk endpoint in the
// schedule.
bool Ehci::configure_storage(Device& device, const MassStorageInterface& info) {
    ControlResult result;
    if (!control_step(device, "set configuration", set_configuration(info.config_value), 0,
                      result)) {
        return false;
    }
    if (info.alt_setting != 0 &&
        !control_step(device, "set interface",
                      SetupPacket{0x01, 11, info.alt_setting, info.interface_number, 0}, 0,
                      result)) {
        return false;
    }
    // A device with one logical unit may stall GET_MAX_LUN.
    device.max_lun = 0;
    const ControlResult lun = control_transfer(device, get_max_lun(info.interface_number));
    if (lun.result == UsbXfer::Ok && lun.received >= 1) {
        device.max_lun = device.buffer[0] & 0x0Fu;
    }
    if (!device.present) {
        fail_step("get max lun", "controller kept the queue head", lun, 1);
        return false;
    }
    device.interface_number = info.interface_number;
    device.bulk_in = info.bulk_in_ep;
    device.bulk_out = info.bulk_out_ep;
    const u16 in_packet = info.bulk_in_max_packet & 0x7FFu;
    const u16 out_packet = info.bulk_out_max_packet & 0x7FFu;
    if (in_packet == 0 || out_packet == 0) {
        fail_step("config descriptor", "bulk endpoint of no packet size", ControlResult{}, 0);
        return false;
    }
    // The toggles of bulk endpoints live in the overlay, which keeps them
    // from one transfer to the next.
    init_queue(device.in, device, kInQhOffset, kInQtdOffset, kBulkQtds,
               qh_characteristics(device.address, info.bulk_in_ep & 0x0Fu, in_packet, false,
                                  false),
               in_packet);
    init_queue(device.out, device, kOutQhOffset, kOutQtdOffset, kBulkQtds,
               qh_characteristics(device.address, info.bulk_out_ep & 0x0Fu, out_packet, false,
                                  false),
               out_packet);
    link_queue(device.in);
    link_queue(device.out);
    if (!device.in.linked || !device.out.linked) {
        fail_step("bulk queues", "no room in the schedule", ControlResult{}, 0);
        return false;
    }
    return true;
}

bool Ehci::storage_pipe(u32 index, UsbPipe& out) {
    if (index >= storage_count_ || !storage_[index].present || storage_[index].retired) {
        return false;
    }
    Device& device = storage_[index];
    out = UsbPipe{};
    out.ctx = &device;
    out.generation = gate_of(device).generation();
    out.control = &pipe_control;
    out.bulk = &pipe_bulk;
    out.clear_halt = &pipe_clear_halt;
    out.set_bulk_timeout = &pipe_set_bulk_timeout;
    out.dma_limit = kFourGiB;
    out.max_bulk = kMaxBulkBytes;
    out.vendor = device.vendor;
    out.product = device.product;
    out.interface_number = device.interface_number;
    out.bulk_in = device.bulk_in;
    out.bulk_out = device.bulk_out;
    out.max_lun = device.max_lun;
    out.host = "ehci";
    return true;
}

UsbXfer Ehci::storage_control(Device& device, u32 generation, const SetupPacket& setup, u8* data,
                              u32& transferred) {
    transferred = 0;
    const PipeGate::Use use(gate_of(device), generation);
    if (!use.current() || !__atomic_load_n(&device.present, __ATOMIC_ACQUIRE) ||
        !controller_alive() || setup.length > kControlBufferBytes ||
        (setup.length != 0 && data == nullptr)) {
        return UsbXfer::Error;
    }
    const bool in = (setup.request_type & 0x80u) != 0;
    if (!in && setup.length != 0) {
        __builtin_memcpy(device.buffer, data, setup.length);
    }
    const ControlResult result = control_transfer(device, setup);
    if (result.result != UsbXfer::Ok) {
        return result.result;
    }
    transferred = result.received;
    if (in && transferred != 0) {
        __builtin_memcpy(data, device.buffer, transferred);
    }
    return UsbXfer::Ok;
}

UsbXfer Ehci::storage_bulk(Device& device, u32 generation, bool in, u64 phys, u32 length,
                           u32& transferred) {
    transferred = 0;
    const PipeGate::Use use(gate_of(device), generation);
    if (!use.current() || !__atomic_load_n(&device.present, __ATOMIC_ACQUIRE) ||
        !controller_alive()) {
        return UsbXfer::Error;
    }
    Queue& queue = in ? device.in : device.out;
    bool& halted = in ? device.in_halted : device.out_halted;
    if (!queue.linked) {
        return UsbXfer::Error;
    }
    if (halted) {
        return UsbXfer::Stall;
    }
    if (phys >= kFourGiB || length > kFourGiB - phys || length > kMaxBulkBytes) {
        return UsbXfer::Error;
    }
    QtdPlan plans[kBulkQtds] = {};
    usize count = 0;
    if (length == 0) {
        plans[0] = QtdPlan{phys, 0, false};
        count = 1;
    } else {
        // The toggle of a bulk queue head comes from its overlay, so the
        // plans' own toggles are not used.
        count = build_qtd_chain(phys, length, in ? Pid::In : Pid::Out, false, queue.max_packet,
                                plans, kBulkQtds);
    }
    if (count == 0) {
        return UsbXfer::Error;
    }
    u32 lengths[kBulkQtds] = {};
    const Pid pid = in ? Pid::In : Pid::Out;
    for (usize i = 0; i < count; ++i) {
        const bool last = i + 1 == count;
        const u32 next = last ? kLinkTerminate
                              : qtd_link(queue.qtds_phys + static_cast<u32>((i + 1) * sizeof(QtdSlot)));
        // A short packet leads to the dead qTD, which ends the transfer.
        fill_qtd(queue.qtds[i], next, qtd_link(device.dead_phys),
                 make_qtd_token(pid, plans[i].bytes, false), static_cast<u32>(plans[i].phys));
        lengths[i] = plans[i].bytes;
    }
    start_queue(queue, queue.qtds_phys);

    ChainStatus status;
    if (!wait_chain(queue, lengths, static_cast<u32>(count), true, device.bulk_timeout_us, status,
                    &device.present)) {
        if (!reset_queue(queue, false, true)) {
            __atomic_store_n(&device.present, false, __ATOMIC_SEQ_CST);
            device.stuck = true;
            return UsbXfer::Stuck;
        }
        return UsbXfer::Timeout;
    }
    transferred = status.bytes;
    if (status.state == ChainState::Done) {
        return UsbXfer::Ok;
    }
    // A STALL, a babble or a transaction error the controller gave up on
    // retrying: the queue head is halted until clear_halt resets it.
    halted = true;
    return halt_is_stall(status.token) ? UsbXfer::Stall : UsbXfer::Error;
}

bool Ehci::storage_clear_halt(Device& device, u32 generation, u8 endpoint) {
    const PipeGate::Use use(gate_of(device), generation);
    if (!use.current()) {
        return false;
    }
    Queue* queue = nullptr;
    bool* halted = nullptr;
    if (endpoint == device.bulk_in) {
        queue = &device.in;
        halted = &device.in_halted;
    } else if (endpoint == device.bulk_out) {
        queue = &device.out;
        halted = &device.out_halted;
    }
    if (queue == nullptr || !__atomic_load_n(&device.present, __ATOMIC_ACQUIRE) ||
        !controller_alive()) {
        return false;
    }
    // CLEAR_FEATURE(ENDPOINT_HALT) restarts the device's toggle at DATA0;
    // the host side starts there too.
    const bool host = reset_queue(*queue, true, true);
    if (!host) {
        __atomic_store_n(&device.present, false, __ATOMIC_SEQ_CST);
        device.stuck = true;
        return false;
    }
    *halted = false;
    return control_transfer(device, clear_endpoint_halt(endpoint)).result == UsbXfer::Ok;
}

void Ehci::set_bulk_timeout(Device& device, u32 generation, u64 timeout_us) {
    const PipeGate::Use use(gate_of(device), generation);
    if (use.current()) {
        device.bulk_timeout_us = timeout_us;
    }
}

namespace {

constexpr u32 kMaxControllers = 4;

constinit Ehci controllers[kMaxControllers];
constinit u32 controllers_started = 0;

}

void ehci_start(MmioMapper& mmio, PhysAllocator& pages) {
    PciAddress addresses[kMaxControllers];
    const u32 found = ehci_find(addresses, kMaxControllers);
    if (found == 0) {
        return;
    }
    if (!clock_init()) {
        serial::write("usb: ehci needs a usable clock\n");
        return;
    }
    // Every controller is taken from the firmware and reset before any port
    // is looked at, so none goes on running the firmware's schedule while
    // another one brings its devices up.
    const u32 count = found < kMaxControllers ? found : kMaxControllers;
    for (u32 i = 0; i < count; ++i) {
        const u32 ids = pci_read32(addresses[i], kPciVendorOffset);
        serial::write("usb: ehci ");
        write_decimal(i);
        serial::write_char(' ');
        write_hex4(ids & 0xFFFFu);
        serial::write_char(':');
        write_hex4((ids >> 16) & 0xFFFFu);
        const char* error = nullptr;
        if (!controllers[i].init(addresses[i], i, mmio, pages, error)) {
            serial::write(": ");
            serial::write(error != nullptr ? error : "controller init failed");
            serial::write_char('\n');
            controllers[i].log_firmware();
            // A controller that got as far as running is stopped again, so
            // nothing of it touches memory.
            controllers[i].quiesce();
            continue;
        }
        serial::write(", ");
        write_decimal(controllers[i].port_count());
        serial::write(" ports\n");
        controllers[i].log_firmware();
    }
    for (u32 i = 0; i < count; ++i) {
        controllers[i].scan(pages);
    }
    __atomic_store_n(&controllers_started, count, __ATOMIC_RELEASE);
}

bool ehci_quiesce() {
    bool stopped = true;
    for (Ehci& controller : controllers) {
        stopped = controller.quiesce() && stopped;
    }
    return stopped;
}

Ehci* ehci_controller(u32 i) {
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    if (i >= started || !controllers[i].running()) {
        return nullptr;
    }
    return &controllers[i];
}

u32 ehci_storage_pipes(UsbPipe* out, u32 max) {
    const u32 started = __atomic_load_n(&controllers_started, __ATOMIC_ACQUIRE);
    u32 stored = 0;
    for (u32 i = 0; i < started; ++i) {
        Ehci& controller = controllers[i];
        if (!controller.running()) {
            continue;
        }
        for (u32 n = 0; n < controller.storage_count() && stored < max; ++n) {
            if (controller.storage_pipe(n, out[stored])) {
                ++stored;
            }
        }
    }
    return stored;
}

}
