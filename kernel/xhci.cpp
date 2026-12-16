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

#include "xhci.hpp"

#include "../common/format.hpp"
#include "../common/serial.hpp"
#include "clock.hpp"
#include "io_wait.hpp"
#include "nap.hpp"
#include "percpu.hpp"

namespace hombre {

namespace {

constexpr u8 kPciBar0Offset = 0x10;
constexpr u8 kPciClassOffset = 0x08;

// The class code dword holds class, subclass and interface above the
// revision in bits 7:0.
constexpr u32 kXhciClassCode = 0x0C0330;
constexpr u32 kClassCodeShift = 8;

// Capability registers, at the start of BAR0.
constexpr u32 kCapLength = 0x00;
constexpr u32 kHcsParams1 = 0x04;
constexpr u32 kHcsParams2 = 0x08;
constexpr u32 kHccParams1 = 0x10;
constexpr u32 kDbOff = 0x14;
constexpr u32 kRtOff = 0x18;

// Operational registers, at CAPLENGTH. The port register sets follow at
// 0x400, one 0x10-byte set per port.
constexpr u32 kUsbCmd = 0x00;
constexpr u32 kUsbSts = 0x04;
constexpr u32 kCrcr = 0x18;
constexpr u32 kDcbaap = 0x30;
constexpr u32 kConfig = 0x38;
constexpr u32 kPortRegisters = 0x400;
constexpr u32 kPortRegisterBytes = 0x10;

// Interrupter 0, at RTSOFF.
constexpr u32 kInterrupter0 = 0x20;
constexpr u32 kErstsz = 0x08;
constexpr u32 kErstba = 0x10;
constexpr u32 kErdp = 0x18;
constexpr u32 kInterrupterBytes = 0x20;

constexpr u32 kUsbCmdRun = 1u << 0;
constexpr u32 kUsbCmdReset = 1u << 1;
constexpr u32 kUsbStsHalted = 1u << 0;
constexpr u32 kUsbStsNotReady = 1u << 11;
constexpr u32 kCrcrCycle = 1u << 0;
constexpr u32 kErdpEhb = 1u << 3;

constexpr u32 kHccParamsAc64 = 1u << 0;
constexpr u32 kHccParamsContext64 = 1u << 2;
constexpr u32 kHccParamsExtendedShift = 16;

constexpr u32 kMaxSlots = 64;
constexpr u32 kMaxExtendedCapabilities = 64;
constexpr u32 kLegacyCapability = 1;
constexpr u32 kSupportedProtocolCapability = 2;
constexpr u32 kExtCapIdMask = 0xFFu;
constexpr u32 kProtocolDword2 = 0x08;
constexpr u32 kProtocolRevisionShift = 24;
constexpr u32 kProtocolPortOffsetMask = 0xFFu;
constexpr u32 kProtocolPortCountShift = 8;
constexpr u32 kMaxPorts = 256;
constexpr u32 kLegacyBiosOwned = 1u << 16;
constexpr u32 kLegacyOsOwned = 1u << 24;
constexpr u32 kLegacySmiKeep = (0x7u << 1) | (0xFFu << 5) | (0x7u << 17);
constexpr u32 kLegacySmiStatus = 0x7u << 29;

// Panther Point and its successors keep the root port routing in PCI
// configuration space until the OS claims it.
constexpr u8 kUsb3RoutingOffset = 0xDC;
constexpr u8 kUsb3PssenOffset = 0xD8;
constexpr u8 kXusb2RoutingOffset = 0xD4;
constexpr u8 kXusb2prOffset = 0xD0;
constexpr u32 kIntelVendor = 0x8086;
constexpr u32 kIntelXhciDevices[] = {0x1E31u, 0x8C31u, 0x9C31u, 0x9CB1u};

// PORTSC. PED and the change bits are write-one-to-clear; a write keeps only
// PP and the bits it means to set. CSC through CEC are bits 17 to 23.
constexpr u32 kPortConnected = 1u << 0;
constexpr u32 kPortEnabled = 1u << 1;
constexpr u32 kPortOverCurrent = 1u << 3;
constexpr u32 kPortReset = 1u << 4;
constexpr u32 kPortPower = 1u << 9;
constexpr u32 kPortSpeedShift = 10;
constexpr u32 kPortSpeedMask = 0xFu;
constexpr u32 kPortConnectChange = 1u << 17;
constexpr u32 kPortOverCurrentChange = 1u << 20;
constexpr u32 kPortResetChange = 1u << 21;
constexpr u32 kPortChanges = 0x7Fu << 17;

constexpr u32 kControlBufferBytes = 512;

constexpr u8 kEndpointControl = 4;
constexpr u8 kEndpointInterruptIn = 7;

// The first map covers the capability registers; a larger window is mapped
// only when the other registers or the extended capabilities lie beyond it.
constexpr u32 kCapabilityWindow = 0x1000;
constexpr u32 kExtendedCapabilityWindow = 0x1000;

constexpr u64 kPageBytes = 4096;
constexpr u32 kRingTrbs = static_cast<u32>(kPageBytes / sizeof(xhci::Trb));

constexpr u64 kReadyTimeoutUs = 1000000;
constexpr u64 kHandoffTimeoutUs = 1000000;
constexpr u64 kCommandTimeoutUs = 1000000;
constexpr u64 kPortDetectTimeoutUs = 500000;
constexpr u64 kPortResetTimeoutUs = 500000;
constexpr u64 kPortDebounceUs = 100000;
constexpr u64 kResetRecoveryUs = 10000;
constexpr u64 kAddressRecoveryUs = 2000;
constexpr u64 kResetSettleUs = 1000;
constexpr u64 kControlTimeoutUs = 500000;
// How long a detach waits for the calls on a storage device to come back.
constexpr u64 kStorageDrainUs = 2000000;
// A root port and four hub ports below it make five tiers; deeper devices
// are not enumerated.
constexpr u8 kMaxRouteDepth = 4;
constexpr u64 kHubPowerMinUs = 100000;
constexpr u64 kHubPowerScaleUs = 2000;
// All the time the boot gives a hub and the hubs behind it.
constexpr u64 kHubBringUpUs = 10000000;
constexpr u8 kHubRequestDescriptor = 6;
constexpr u16 kHubDescriptorValue = 0x2900;
constexpr u8 kHubRequestSetFeature = 3;
constexpr u8 kHubRequestClearFeature = 1;
constexpr u8 kHubRequestGetStatus = 0;
constexpr u8 kHubRequestTypeOut = 0x23;
constexpr u8 kHubRequestTypeIn = 0xA3;
constexpr u8 kHubRequestTypeDescriptor = 0xA0;
constexpr u16 kHubPortReset = 4;
constexpr u16 kHubPortPower = 8;
constexpr u16 kHubPortConnectionChange = 16;
constexpr u16 kHubPortResetChange = 20;
// The endpoint state field of an endpoint context, and its Running value.
constexpr u32 kEndpointStateMask = 7;
constexpr u32 kEndpointRunning = 1;
// The average TRB length xHCI suggests for bulk endpoints.
constexpr u16 kBulkAverageTrb = 3072;
constexpr u64 kFourGiB = 1ull << 32;

constexpr const char* kErrorNoBar = "controller has no memory BAR";
constexpr const char* kErrorMap = "cannot map controller registers";
constexpr const char* kErrorReady = "controller does not become ready";
constexpr const char* kErrorHalt = "controller does not halt";
constexpr const char* kErrorMemory = "no memory for controller structures";
constexpr const char* kErrorBelow4G = "controller needs memory below 4 GiB";
constexpr const char* kErrorNoop = "no-op command failed";
constexpr const char* kErrorDeviceMemory = "no memory for the device";
constexpr const char* kErrorEnableSlot = "enable slot command failed";
constexpr const char* kErrorAddressDevice = "address device command failed";
constexpr const char* kErrorEvaluateContext = "evaluate context command failed";
constexpr const char* kErrorDeviceDescriptor = "device descriptor read failed";
constexpr const char* kErrorConfigurationDescriptor = "configuration descriptor read failed";
constexpr const char* kErrorConfigurationInvalid = "configuration descriptor is invalid";
constexpr const char* kErrorSetConfiguration = "set configuration failed";
constexpr const char* kErrorConfigureEndpoint = "configure endpoint command failed";
constexpr const char* kErrorHubDescriptor = "hub descriptor read failed";
constexpr const char* kErrorHubNoRoom = "no room for another hub";
constexpr const char* kErrorStorageSetup = "mass storage setup failed";
constexpr const char* kErrorPortDown = "port does not come up";
constexpr const char* kErrorNoRoom = "no room for another mass storage device";
constexpr u32 kNoStorage = ~0u;

struct EventRingSegment {
    u64 base;
    u32 size;
    u32 reserved;
};

static_assert(sizeof(EventRingSegment) == 16);

void cpu_pause() {
    asm volatile("pause");
}

// Orders the ring writes before the doorbell write to device memory.
void memory_fence() {
    asm volatile("mfence" : : : "memory");
}

// Keeps the compiler from reusing a slot value across polls.
void compiler_barrier() {
    asm volatile("" : : : "memory");
}

u32 read32(const volatile u8* base, u32 offset) {
    return *reinterpret_cast<const volatile u32*>(base + offset);
}

void write32(volatile u8* base, u32 offset, u32 value) {
    *reinterpret_cast<volatile u32*>(base + offset) = value;
}

// 64-bit registers are written as two dwords because a controller need not
// accept one 64-bit store. The low half goes first.
void write64(volatile u8* base, u32 offset, u64 value) {
    write32(base, offset, static_cast<u32>(value));
    write32(base, offset + 4, static_cast<u32>(value >> 32));
}

// Polls a 32-bit register until the bits in `mask` equal `value`, or one
// second passes.
bool wait_bits(const volatile u8* base, u32 offset, u32 mask, u32 value) {
    return io_wait([&] { return (read32(base, offset) & mask) == value; }, kReadyTimeoutUs);
}

constexpr bool fits_below_4g(u64 phys, u64 bytes) {
    return phys + bytes <= kFourGiB;
}

constexpr u32 port_offset(u32 port) {
    return kPortRegisters + kPortRegisterBytes * (port - 1);
}

xhci::DeviceRoute root_route(u32 port) {
    xhci::DeviceRoute route{};
    route.root_port = static_cast<u8>(port);
    return route;
}

bool on_root(const xhci::DeviceRoute& route, u32 port) {
    return static_cast<u32>(route.root_port) == port;
}

// Takes the legacy capability at `offset`: OS ownership on, BIOS ownership
// off, then SMI generation off. A BIOS bit the firmware does not drop in
// time is cleared here, as Linux does.
void take_legacy_capability(volatile u8* registers, u32 offset) {
    write32(registers, offset, read32(registers, offset) | kLegacyOsOwned);
    if (!io_wait([&] { return (read32(registers, offset) & kLegacyBiosOwned) == 0; },
                 kHandoffTimeoutUs)) {
        write32(registers, offset, read32(registers, offset) & ~kLegacyBiosOwned);
    }
    const u32 control = read32(registers, offset + 4) & kLegacySmiKeep;
    write32(registers, offset + 4, control | kLegacySmiStatus);
}

// Claims the root port routing of the Intel chipsets that keep the ports
// hidden behind PCI configuration registers until an OS asks for them.
void route_intel_ports(PciAddress address) {
    const u32 ids = pci_read32(address, kPciVendorOffset);
    if ((ids & 0xFFFFu) != kIntelVendor) {
        return;
    }
    const u32 device = ids >> 16;
    bool routed = false;
    for (u32 i = 0; i < sizeof(kIntelXhciDevices) / sizeof(kIntelXhciDevices[0]); ++i) {
        routed = routed || device == kIntelXhciDevices[i];
    }
    if (!routed) {
        return;
    }
    pci_write32(address, kUsb3PssenOffset, pci_read32(address, kUsb3RoutingOffset));
    pci_write32(address, kXusb2prOffset, pci_read32(address, kXusb2RoutingOffset));
}

// One endpoint to add to an input context.
struct EndpointSetup {
    u8 dci;
    u8 type;
    u16 max_packet;
    u8 interval;
    u64 dequeue;
    u16 average_trb;
    u16 max_esit;
};

u32* context_dwords(u8* input, u8 dci, u32 context_size) {
    return reinterpret_cast<u32*>(input + xhci::input_context_offset(dci, context_size));
}

// Builds the input context a command hands to the controller: the input
// control context, the slot context and the context of one endpoint.
void build_input_context(u8* input, u32 context_size, const xhci::DeviceRoute& route, u8 speed,
                         u32 entries, u32 add_flags, const EndpointSetup& endpoint) {
    __builtin_memset(input, 0, kPageBytes);
    reinterpret_cast<u32*>(input)[1] = add_flags;
    xhci::fill_slot_context(reinterpret_cast<u32*>(input + context_size), route, speed,
                            static_cast<u8>(entries));
    xhci::EndpointConfig config;
    config.type = endpoint.type;
    config.max_packet = endpoint.max_packet;
    config.interval = endpoint.interval;
    config.dequeue = endpoint.dequeue;
    config.average_trb = endpoint.average_trb;
    config.max_esit = endpoint.max_esit;
    xhci::fill_endpoint_context(context_dwords(input, endpoint.dci, context_size), config);
}

// Builds the input context that adds the slot and every endpoint in
// `endpoints`, with the slot's Context Entries set to the highest DCI.
void build_hid_input_context(u8* input, u32 context_size, const xhci::DeviceRoute& route,
                             u8 speed, const EndpointSetup* endpoints, u32 count, u8 entries) {
    __builtin_memset(input, 0, kPageBytes);
    u32 add = 1u;
    for (u32 i = 0; i < count; ++i) {
        add |= 1u << endpoints[i].dci;
    }
    reinterpret_cast<u32*>(input)[1] = add;
    xhci::fill_slot_context(reinterpret_cast<u32*>(input + context_size), route, speed, entries);
    for (u32 i = 0; i < count; ++i) {
        xhci::EndpointConfig config;
        config.type = endpoints[i].type;
        config.max_packet = endpoints[i].max_packet;
        config.interval = endpoints[i].interval;
        config.dequeue = endpoints[i].dequeue;
        config.average_trb = endpoints[i].average_trb;
        config.max_esit = endpoints[i].max_esit;
        xhci::fill_endpoint_context(context_dwords(input, endpoints[i].dci, context_size),
                                    config);
    }
}

u32 cpu_number() {
    return this_cpu().cpu_id;
}

// Queues a transfer into each of the device's report buffers.
bool queue_reports(Xhci::HidDevice& hid) {
    static_assert(Xhci::HidDevice::kTransfers * Xhci::HidDevice::kBufferStride <= kPageBytes);
    static_assert(xhci::kMaxInterruptTransferBytes <= Xhci::HidDevice::kBufferStride);
    for (u32 i = 0; i < Xhci::HidDevice::kTransfers; ++i) {
        const u64 buffer = hid.report_phys + i * Xhci::HidDevice::kBufferStride;
        if (!hid.ring.push(xhci::make_normal(buffer, hid.report_bytes))) {
            return false;
        }
    }
    return true;
}

UsbXfer pipe_control(void* ctx, u32 generation, const SetupPacket& setup, u8* data,
                     u32& transferred) {
    Xhci::StorageDevice& device = *static_cast<Xhci::StorageDevice*>(ctx);
    return device.owner->storage_control(device, generation, setup, data, transferred);
}

UsbXfer pipe_bulk(void* ctx, u32 generation, bool in, u64 phys, u32 length, u32& transferred) {
    Xhci::StorageDevice& device = *static_cast<Xhci::StorageDevice*>(ctx);
    return device.owner->storage_bulk(device, generation, in, phys, length, transferred);
}

bool pipe_clear_halt(void* ctx, u32 generation, u8 endpoint) {
    Xhci::StorageDevice& device = *static_cast<Xhci::StorageDevice*>(ctx);
    return device.owner->storage_clear_halt(device, generation, endpoint);
}

void pipe_set_bulk_timeout(void* ctx, u32 generation, u64 timeout_us) {
    Xhci::StorageDevice& device = *static_cast<Xhci::StorageDevice*>(ctx);
    device.owner->set_bulk_timeout(device, generation, timeout_us);
}

void write_hex4(u32 value) {
    char text[5];
    const usize count = format_u64(text, sizeof(text), value, 16);
    for (usize i = count; i < 4; ++i) {
        serial::write_char('0');
    }
    serial::write(text);
}

void write_route_path(const xhci::DeviceRoute& route) {
    serial::write_dec(static_cast<u32>(route.root_port));
    for (u32 i = 0; i < static_cast<u32>(route.depth); ++i) {
        serial::write_char('.');
        serial::write_dec((route.route >> (4 * i)) & 0xFu);
    }
}

void write_port_error(const xhci::DeviceRoute& route, const char* text) {
    serial::write("usb: port ");
    write_route_path(route);
    serial::write(": ");
    serial::write(text);
    serial::write_char('\n');
}

void write_device_line(const xhci::DeviceRoute& route, u8 speed, u16 vendor, u16 product,
                       const xhci::ConfigSummary& summary) {
    serial::write("usb: port ");
    write_route_path(route);
    serial::write_char(' ');
    serial::write(xhci::speed_name(speed));
    serial::write_char(' ');
    write_hex4(vendor);
    serial::write_char(':');
    write_hex4(product);
    serial::write(" interfaces ");
    serial::write_dec(summary.interfaces);
    serial::write(" (keyboard ");
    serial::write_dec(summary.boot_keyboards);
    serial::write(", mouse ");
    serial::write_dec(summary.boot_mice);
    serial::write(", hid ");
    serial::write_dec(summary.other_hid);
    serial::write(", storage ");
    serial::write_dec(summary.storage);
    serial::write(", hub ");
    serial::write_dec(summary.hubs);
    serial::write(")\n");
}

void write_hub_line(const xhci::DeviceRoute& route, u8 ports, u8 speed) {
    serial::write("usb: hub on port ");
    write_route_path(route);
    serial::write(" with ");
    serial::write_dec(ports);
    serial::write(" ports (");
    if (speed == 3) {
        serial::write("high-speed, single TT");
    } else {
        serial::write(xhci::speed_name(speed));
    }
    serial::write(")\n");
}

SetupPacket hub_port_request(u8 request, u16 feature, u8 port) {
    return SetupPacket{kHubRequestTypeOut, request, feature, port, 0};
}

struct FindState {
    PciAddress* out;
    u32 capacity;
    u32 found;
};

bool match_controller(void* context, PciAddress address, u16, u16) {
    if ((pci_read32(address, kPciClassOffset) >> kClassCodeShift) != kXhciClassCode) {
        return false;
    }
    FindState& state = *static_cast<FindState*>(context);
    if (state.out != nullptr && state.found < state.capacity) {
        state.out[state.found] = address;
    }
    ++state.found;
    return false;
}

}

u32 xhci_find(PciAddress* out, u32 capacity) {
    FindState state{out, capacity, 0};
    pci_scan(&match_controller, &state);
    return state.found;
}

bool Xhci::quiesce() {
    if (operational_ == nullptr) {
        return true;
    }
    // Run off first: a reset of a running controller is undefined. One that
    // does not halt in time gets the reset anyway, as the last way left to
    // stop it; whether it stopped is read back afterwards.
    write32(operational_, kUsbCmd, read32(operational_, kUsbCmd) & ~kUsbCmdRun);
    wait_bits(operational_, kUsbSts, kUsbStsHalted, kUsbStsHalted);
    write32(operational_, kUsbCmd, kUsbCmdReset);
    const bool reset = wait_bits(operational_, kUsbCmd, kUsbCmdReset, 0);
    running_ = false;
    return reset && (read32(operational_, kUsbSts) & kUsbStsHalted) != 0 &&
           (read32(operational_, kUsbCmd) & kUsbCmdRun) == 0;
}

bool Xhci::init(PciAddress address, MmioMapper& mmio, PhysAllocator& pages,
                const char*& error) {
    *this = Xhci{};
    error = nullptr;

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

    // Memory decoding and bus mastering: the registers are reached through
    // the window and the controller reads its rings from memory.
    const u32 pci_command = pci_read32(address, kPciCommandOffset) & 0xFFFFu;
    pci_write32(address, kPciCommandOffset,
                pci_command | kPciCommandMemorySpace | kPciCommandBusMaster);
    route_intel_ports(address);

    volatile u8* registers =
        static_cast<volatile u8*>(mmio.map(bar.phys, kCapabilityWindow));
    if (registers == nullptr) {
        error = kErrorMap;
        return false;
    }

    const u32 caplength = read32(registers, kCapLength) & 0xFFu;
    // Read with CAPLENGTH: not every controller answers a 16-bit read.
    version_ = static_cast<u16>(read32(registers, kCapLength) >> 16);
    const u32 hcsparams1 = read32(registers, kHcsParams1);
    const u32 hcsparams2 = read32(registers, kHcsParams2);
    const u32 hccparams1 = read32(registers, kHccParams1);
    const u32 dboff = read32(registers, kDbOff);
    const u32 rtsoff = read32(registers, kRtOff);
    const u32 max_ports = (hcsparams1 >> 24) & 0xFFu;
    const u32 max_slots = hcsparams1 & 0xFFu;
    const u32 extended = (hccparams1 >> kHccParamsExtendedShift) & 0xFFFFu;
    const bool ac64 = (hccparams1 & kHccParamsAc64) != 0;
    ports_ = max_ports;
    ac64_ = ac64;
    slots_ = max_slots < kMaxSlots ? max_slots : kMaxSlots;
    context_size_ = (hccparams1 & kHccParamsContext64) != 0 ? 64 : 32;

    u64 window = kCapabilityWindow;
    const u64 port_end = static_cast<u64>(caplength) + kPortRegisters +
                         kPortRegisterBytes * max_ports;
    const u64 runtime_end =
        static_cast<u64>(rtsoff) + kInterrupter0 + kInterrupterBytes;
    const u64 doorbell_end = static_cast<u64>(dboff) + 4ull * (max_slots + 1);
    if (port_end > window) {
        window = port_end;
    }
    if (runtime_end > window) {
        window = runtime_end;
    }
    if (doorbell_end > window) {
        window = doorbell_end;
    }
    if (extended != 0) {
        const u64 extended_end =
            (static_cast<u64>(extended) << 2) + kExtendedCapabilityWindow;
        if (extended_end > window) {
            window = extended_end;
        }
    }
    if (window > kCapabilityWindow) {
        registers = static_cast<volatile u8*>(mmio.map(bar.phys, window));
        if (registers == nullptr) {
            error = kErrorMap;
            return false;
        }
    }

    operational_ = registers + caplength;
    runtime_ = registers + rtsoff;
    doorbells_ = reinterpret_cast<volatile u32*>(registers + dboff);

    // The extended capability list names the legacy handoff and which ports
    // follow the USB 3 protocol. Each Next field is relative to its entry.
    u32 capability = extended << 2;
    for (u32 n = 0; n < kMaxExtendedCapabilities && capability != 0; ++n) {
        if (static_cast<u64>(capability) + sizeof(u32) > window) {
            break;
        }
        const u32 header = read32(registers, capability);
        const u32 id = header & kExtCapIdMask;
        if (id == kLegacyCapability) {
            take_legacy_capability(registers, capability);
        } else if (id == kSupportedProtocolCapability &&
                   static_cast<u64>(capability) + kProtocolDword2 + sizeof(u32) <=
                       window) {
            const u32 revision = header >> kProtocolRevisionShift;
            const u32 protocols = read32(registers, capability + kProtocolDword2);
            if (revision == 3) {
                set_usb3(protocols & kProtocolPortOffsetMask,
                         (protocols >> kProtocolPortCountShift) & 0xFFu);
            }
        }
        capability = xhci::next_extended_capability(capability, header);
    }
    if (!wait_bits(operational_, kUsbSts, kUsbStsNotReady, 0)) {
        error = kErrorReady;
        return false;
    }

    write32(operational_, kUsbCmd, 0);
    if (!wait_bits(operational_, kUsbSts, kUsbStsHalted, kUsbStsHalted)) {
        error = kErrorHalt;
        return false;
    }

    write32(operational_, kUsbCmd, kUsbCmdReset);
    if (!wait_bits(operational_, kUsbCmd, kUsbCmdReset, 0) ||
        !wait_bits(operational_, kUsbSts, kUsbStsNotReady, 0)) {
        error = kErrorReady;
        return false;
    }
    sleep_us(kResetSettleUs);
    write32(operational_, kConfig, slots_);

    const u32 scratchpads = xhci::scratchpad_count(hcsparams2);
    dcbaa_phys_ = pages.alloc_pages(1);
    command_phys_ = pages.alloc_pages(1);
    event_phys_ = pages.alloc_pages(1);
    const u64 segment_phys = pages.alloc_pages(1);
    if (dcbaa_phys_ == 0 || command_phys_ == 0 || event_phys_ == 0 ||
        segment_phys == 0) {
        error = kErrorMemory;
        return false;
    }
    u64* dcbaa = reinterpret_cast<u64*>(pages.to_ptr(dcbaa_phys_));
    dcbaa_ = dcbaa;
    xhci::Trb* command_trbs =
        reinterpret_cast<xhci::Trb*>(pages.to_ptr(command_phys_));
    xhci::Trb* event_trbs = reinterpret_cast<xhci::Trb*>(pages.to_ptr(event_phys_));
    EventRingSegment* segment =
        reinterpret_cast<EventRingSegment*>(pages.to_ptr(segment_phys));

    if (scratchpads != 0) {
        const u64 pointers_per_page = kPageBytes / sizeof(u64);
        const u64 array_pages =
            (scratchpads + pointers_per_page - 1) / pointers_per_page;
        const u64 array_phys = pages.alloc_pages(array_pages);
        if (array_phys == 0) {
            error = kErrorMemory;
            return false;
        }
        if (!ac64 && !fits_below_4g(array_phys, array_pages * kPageBytes)) {
            error = kErrorBelow4G;
            return false;
        }
        u64* array = reinterpret_cast<u64*>(pages.to_ptr(array_phys));
        for (u32 i = 0; i < scratchpads; ++i) {
            const u64 buffer_phys = pages.alloc_pages(1);
            if (buffer_phys == 0) {
                error = kErrorMemory;
                return false;
            }
            if (!ac64 && !fits_below_4g(buffer_phys, kPageBytes)) {
                error = kErrorBelow4G;
                return false;
            }
            array[i] = buffer_phys;
        }
        dcbaa[0] = array_phys;
    }

    if (!ac64 && (!fits_below_4g(dcbaa_phys_, kPageBytes) ||
                  !fits_below_4g(command_phys_, kPageBytes) ||
                  !fits_below_4g(event_phys_, kPageBytes) ||
                  !fits_below_4g(segment_phys, kPageBytes))) {
        error = kErrorBelow4G;
        return false;
    }

    // The completion table is host memory only; the controller never reads
    // it, so it may lie anywhere.
    const u64 table_bytes = xhci::CompletionTable::bytes_for(slots_);
    const u64 table_phys = pages.alloc_pages((table_bytes + kPageBytes - 1) / kPageBytes);
    if (table_phys == 0) {
        error = kErrorMemory;
        return false;
    }
    completions_.init(reinterpret_cast<xhci::CompletionTable::Entry*>(pages.to_ptr(table_phys)),
                      slots_);

    *segment = EventRingSegment{event_phys_, kRingTrbs, 0};
    command_trbs_ = command_trbs;
    command_ring_.init(command_trbs, kRingTrbs, command_phys_);
    event_ring_.init(event_trbs, kRingTrbs);

    write64(operational_, kDcbaap, dcbaa_phys_);
    write64(operational_, kCrcr, command_phys_ | kCrcrCycle);
    // Writing ERSTBA starts the event ring, so its size and dequeue pointer
    // go first.
    write32(runtime_, kInterrupter0 + kErstsz, 1);
    write64(runtime_, kInterrupter0 + kErdp, event_phys_ | kErdpEhb);
    write64(runtime_, kInterrupter0 + kErstba, segment_phys);

    memory_fence();
    write32(operational_, kUsbCmd, kUsbCmdRun);
    if (!wait_bits(operational_, kUsbSts, kUsbStsHalted, 0)) {
        error = kErrorReady;
        return false;
    }

    xhci::Trb completion{};
    if (!command(xhci::make_noop_command(), completion) ||
        xhci::completion_code(completion) != 1) {
        error = kErrorNoop;
        return false;
    }
    running_ = true;
    return true;
}

bool Xhci::command(xhci::Trb trb, xhci::Trb& completion) {
    if (command_trbs_ == nullptr) {
        return false;
    }
    const u32 cpu = cpu_number();
    command_lock_.lock(cpu);
    u64 saved = lock_.lock(cpu);
    const u64 index = command_ring_.enqueue_index();
    if (!command_ring_.push(trb)) {
        lock_.unlock(saved);
        command_lock_.unlock();
        return false;
    }
    command_wait_ = command_phys_ + index * sizeof(xhci::Trb);
    __atomic_store_n(&command_done_, false, __ATOMIC_RELEASE);
    memory_fence();
    doorbells_[0] = 0;
    lock_.unlock(saved);

    bool done = io_wait(
        [&] {
            drain_if_free();
            return __atomic_load_n(&command_done_, __ATOMIC_ACQUIRE);
        },
        kCommandTimeoutUs);
    saved = lock_.lock(cpu);
    if (!done) {
        drain_locked();
        done = __atomic_load_n(&command_done_, __ATOMIC_ACQUIRE);
    }
    // A command that never completes leaves the ring as it is: aborting it
    // through CRCR is left to a later version, as before.
    command_wait_ = 0;
    if (done) {
        completion = command_result_;
    }
    lock_.unlock(saved);
    command_lock_.unlock();
    return done;
}

bool Xhci::poll_event(xhci::Trb& out) {
    if (runtime_ == nullptr) {
        return false;
    }
    compiler_barrier();
    if (!event_ring_.pop(out)) {
        return false;
    }
    const u64 dequeue =
        event_phys_ + static_cast<u64>(event_ring_.dequeue_index()) * sizeof(xhci::Trb);
    write64(runtime_, kInterrupter0 + kErdp, dequeue | kErdpEhb);
    return true;
}

void Xhci::drain_locked() {
    xhci::Trb event{};
    while (poll_event(event)) {
        handle_event(event);
    }
}

void Xhci::drain_if_free() {
    u64 saved = 0;
    if (lock_.try_lock(cpu_number(), saved)) {
        drain_locked();
        lock_.unlock(saved);
    }
}

void Xhci::handle_event(const xhci::Trb& event) {
    const u32 type = xhci::event_type(event);
    if (type == xhci::kTrbCommandCompletionEvent) {
        if (command_wait_ != 0 && event.parameter == command_wait_) {
            command_result_ = event;
            command_wait_ = 0;
            __atomic_store_n(&command_done_, true, __ATOMIC_RELEASE);
        }
        return;
    }
    if (type == xhci::kTrbPortStatusChangeEvent) {
        handle_port_change(xhci::port_id(event));
        return;
    }
    if (type != xhci::kTrbTransferEvent) {
        return;
    }
    const u8 slot = xhci::event_slot(event);
    const u8 endpoint = xhci::event_endpoint(event);
    for (HidDevice& device : hid_) {
        if (device.state == HidDevice::State::Ready && slot == device.slot &&
            endpoint == device.dci) {
            handle_hid_transfer(device, event);
            return;
        }
    }
    // Anything nobody waits for, such as the event of a TD a timeout
    // gave up on, is dropped here.
    completions_.record(event);
}

void Xhci::handle_hid_transfer(HidDevice& device, const xhci::Trb& event) {
    const u32 code = xhci::completion_code(event);
    if (code != xhci::kCompletionSuccess && code != xhci::kCompletionShortPacket) {
        device.state = HidDevice::State::Lost;
        return;
    }
    const u32 requested = device.report_bytes;
    const u32 residue = event.status & 0xFFFFFFu;
    u32 length = residue < requested ? requested - residue : 1u;
    if (length < 1u) {
        length = 1u;
    }
    if (length > xhci::ReportQueue::kMaxReport) {
        length = xhci::ReportQueue::kMaxReport;
    }
    // The buffer is the one the completed TRB was given, so an event
    // missed or out of order cannot shift the stream.
    u64 buffer_phys = 0;
    u32 index = 0;
    if (!device.ring.buffer_of(event.parameter, buffer_phys) ||
        !xhci::report_buffer_index(buffer_phys, device.report_phys, HidDevice::kBufferStride,
                                   HidDevice::kTransfers, index)) {
        return;
    }
    const u32 offset = index * HidDevice::kBufferStride;
    u8* const buffer = device.report + offset;
    device.queue.push(buffer, length);
    __builtin_memset(buffer, 0, device.report_bytes);
    if (!device.ring.push(
            xhci::make_normal(device.report_phys + offset, device.report_bytes))) {
        device.state = HidDevice::State::Lost;
        return;
    }
    memory_fence();
    doorbells_[device.slot] = device.dci;
}

void Xhci::handle_port_change(u32 port) {
    if (port == 0 || port > kMaxPorts) {
        return;
    }
    const u32 bit = port - 1;
    const u32 mask = 1u << (bit & 31);
    __atomic_fetch_or(&port_changes_[bit >> 5], mask, __ATOMIC_RELAXED);
    bool hid_port = false;
    for (const HidDevice& device : hid_) {
        hid_port = hid_port ||
                   (device.state == HidDevice::State::Ready && on_root(device.route, port));
    }
    bool storage_port = false;
    for (u32 i = 0; i < storage_count_; ++i) {
        storage_port = storage_port ||
                       (storage_[i].present && on_root(storage_[i].route, port));
    }
    bool hub_port = false;
    for (const HubDevice& hub : hubs_) {
        hub_port = hub_port || (hub.in_use && on_root(hub.route, port));
    }
    if (!hid_port && !storage_port && !hub_port) {
        return;
    }
    const u32 offset = port_offset(port);
    const u32 status = read32(operational_, offset);
    if ((status & kPortConnectChange) != 0) {
        __atomic_fetch_or(&port_connects_[bit >> 5], mask, __ATOMIC_RELAXED);
    }
    write32(operational_, offset, status & (kPortPower | kPortChanges));
    if ((status & kPortConnected) != 0) {
        return;
    }
    for (HidDevice& device : hid_) {
        if (device.state == HidDevice::State::Ready && on_root(device.route, port)) {
            device.state = HidDevice::State::Lost;
        }
    }
    for (u32 i = 0; i < storage_count_; ++i) {
        if (storage_[i].in_use && on_root(storage_[i].route, port)) {
            storage_[i].present = false;
        }
    }
}

bool Xhci::take_port_change(u32 port) {
    if (port == 0 || port > kMaxPorts) {
        return false;
    }
    const u32 bit = port - 1;
    const u32 mask = 1u << (bit & 31);
    return (__atomic_fetch_and(&port_changes_[bit >> 5], ~mask, __ATOMIC_RELAXED) & mask) != 0;
}

bool Xhci::take_port_connect(u32 port) {
    if (port == 0 || port > kMaxPorts) {
        return false;
    }
    const u32 bit = port - 1;
    const u32 mask = 1u << (bit & 31);
    return (__atomic_fetch_and(&port_connects_[bit >> 5], ~mask, __ATOMIC_RELAXED) & mask) != 0;
}

bool Xhci::wait_transfer(u8 slot, u8 dci, u64 timeout_us, xhci::TransferCompletion& out,
                         const bool* present) {
    bool done = false;
    (void)io_wait(
        [&] {
            drain_if_free();
            done = completions_.take(slot, dci, out);
            return done || (present != nullptr && !__atomic_load_n(present, __ATOMIC_ACQUIRE));
        },
        timeout_us);
    if (done) {
        return true;
    }
    const u64 saved = lock_.lock(cpu_number());
    drain_locked();
    const bool finished = completions_.take(slot, dci, out);
    if (!finished) {
        completions_.disarm(slot, dci);
    }
    lock_.unlock(saved);
    return finished;
}

// Clears EP0 after a failed transfer: a halted endpoint is reset, a running
// one stopped, and either way its dequeue pointer moves to the ring's next
// free slot, past whatever was queued.
void Xhci::recover_ep0(u8 slot, xhci::ProducerRing& ring) {
    xhci::Trb completion{};
    if (!command(xhci::make_reset_endpoint(slot, 1), completion)) {
        return;
    }
    if (xhci::completion_code(completion) != xhci::kCompletionSuccess &&
        !command(xhci::make_stop_endpoint(slot, 1), completion)) {
        return;
    }
    const u64 saved = lock_.lock(cpu_number());
    const u64 dequeue = ring.physical_of(ring.enqueue_index()) | (ring.cycle() ? 1u : 0u);
    lock_.unlock(saved);
    command(xhci::make_set_tr_dequeue_pointer(dequeue, slot, 1), completion);
}

// Runs one control transfer on the slot's EP0 ring and waits for the event
// of its status TRB. The status stage is an IN transaction unless an IN data
// stage came before it. The result carries the bytes the data stage moved:
// all of them, unless the controller reported a short packet.
Xhci::ControlResult Xhci::control_transfer(u8 slot, xhci::ProducerRing& ring, u64 data_phys,
                                           const SetupPacket& setup) {
    const u16 length = setup.length;
    const bool in = (setup.request_type & 0x80u) != 0;
    const u32 transfer_type = length == 0 ? 0u : (in ? 3u : 2u);
    u64 saved = lock_.lock(cpu_number());
    const u32 first = static_cast<u32>(ring.enqueue_index());
    const bool queued =
        ring.push(xhci::make_setup_stage(setup.request_type, setup.request, setup.value,
                                         setup.index, length, transfer_type)) &&
        (length == 0 || ring.push(xhci::make_data_stage(data_phys, length, in))) &&
        ring.push(xhci::make_status_stage(length == 0 || !in));
    const u32 count = length == 0 ? 2u : 3u;
    if (!queued ||
        !completions_.arm(slot, 1, ring.base_physical(), ring.trb_count(), first, count, false)) {
        lock_.unlock(saved);
        return ControlResult{false, 0};
    }
    memory_fence();
    doorbells_[slot] = 1;
    lock_.unlock(saved);

    xhci::TransferCompletion done;
    if (!wait_transfer(slot, 1, kControlTimeoutUs, done)) {
        recover_ep0(slot, ring);
        return ControlResult{false, 0};
    }
    if (done.code != xhci::kCompletionSuccess && done.code != xhci::kCompletionShortPacket) {
        recover_ep0(slot, ring);
        return ControlResult{false, 0};
    }
    u32 received = length;
    if (length != 0 && done.code == xhci::kCompletionShortPacket && done.offset == 1) {
        received = done.residue < length ? length - done.residue : 0;
    }
    return ControlResult{true, received};
}

// Frees the slot of a device nobody uses. False when the controller did not
// confirm it, and so may still use the slot's memory.
bool Xhci::disable_slot(u8 slot) {
    xhci::Trb completion{};
    if (!command(xhci::make_disable_slot(slot), completion) ||
        xhci::completion_code(completion) != xhci::kCompletionSuccess) {
        return false;
    }
    dcbaa_[slot] = 0;
    return true;
}

void Xhci::set_usb3(u32 first, u32 count) {
    for (u32 i = 0; i < count; ++i) {
        const u32 port = first + i;
        if (port == 0 || port > kMaxPorts) {
            break;
        }
        const u32 bit = port - 1;
        usb3_ports_[bit >> 5] |= 1u << (bit & 31);
    }
}

bool Xhci::is_usb3(u32 port) const {
    if (port == 0 || port > kMaxPorts) {
        return false;
    }
    const u32 bit = port - 1;
    return ((usb3_ports_[bit >> 5] >> (bit & 31)) & 1u) != 0;
}

// Brings a connected port up and returns its speed id, or 0 when it does not
// come up. USB 2 ports are reset; USB 3 links train on their own.
u8 Xhci::bring_up_port(u32 port, bool debounce) {
    const u32 offset = port_offset(port);
    u32 status = read32(operational_, offset);
    if ((status & kPortConnected) == 0) {
        return 0;
    }
    if (is_usb3(port)) {
        write32(operational_, offset, status & (kPortPower | kPortChanges));
        if ((status & kPortEnabled) == 0) {
            return 0;
        }
    } else {
        if (debounce) {
            sleep_us(kPortDebounceUs);
        }
        write32(operational_, offset, (status & kPortPower) | kPortReset);
        const bool ended = io_wait(
            [&] {
                status = read32(operational_, offset);
                return (status & (kPortEnabled | kPortResetChange)) ==
                       (kPortEnabled | kPortResetChange);
            },
            kPortResetTimeoutUs);
        if (!ended) {
            write32(operational_, offset, status & (kPortPower | kPortChanges));
            return 0;
        }
        write32(operational_, offset, status & (kPortPower | kPortChanges));
        sleep_us(kResetRecoveryUs);
    }
    return static_cast<u8>((status >> kPortSpeedShift) & kPortSpeedMask);
}

// Brings the device at `route` up far enough to tell what it is. Boot HID
// interfaces are left configured, their transfers queued by the caller; a
// Bulk-Only mass storage device is left configured with its bulk endpoints;
// a hub is configured and its connected ports brought up below its route.
// Any other device, and one that fails on the way, has its slot disabled and
// its pages returned.
Xhci::Scan Xhci::enumerate_device(const xhci::DeviceRoute& route, u8 speed,
                                  PhysAllocator& pages, const char*& error,
                                  bool storage_only, u32* storage_index, u8* hub_ports) {
    if (hub_ports != nullptr) {
        *hub_ports = 0;
    }
    const u64 output_phys = pages.alloc_pages(1);
    const u64 input_phys = pages.alloc_pages(1);
    const u64 ep0_phys = pages.alloc_pages(1);
    const u64 data_phys = pages.alloc_pages(1);
    u8 slot = 0;
    u64 hid_pages[2 * kMaxHid] = {};
    u32 hid_page_count = 0;
    // Gives the device's pages back once the controller let go of the slot.
    // A slot the controller does not confirm disabled keeps its pages, which
    // it may still write.
    auto release = [&](Scan result) {
        if (slot != 0 && !disable_slot(slot)) {
            return result;
        }
        const u64 all[] = {output_phys, input_phys, ep0_phys, data_phys};
        for (u64 phys : all) {
            if (phys != 0) {
                pages.free_pages(phys, 1);
            }
        }
        for (u32 i = 0; i < hid_page_count; ++i) {
            pages.free_pages(hid_pages[i], 1);
        }
        return result;
    };
    auto fail = [&](const char* reason) {
        error = reason;
        write_port_error(route, reason);
        return release(Scan::Failed);
    };
    if (output_phys == 0 || input_phys == 0 || ep0_phys == 0 || data_phys == 0) {
        return fail(kErrorDeviceMemory);
    }
    u8* input = pages.to_ptr(input_phys);
    u8* data = pages.to_ptr(data_phys);

    xhci::Trb completion{};
    if (!command(xhci::make_enable_slot(), completion) ||
        xhci::completion_code(completion) != 1) {
        return fail(kErrorEnableSlot);
    }
    const u8 enabled = xhci::event_slot(completion);
    if (enabled == 0 || enabled > slots_) {
        return fail(kErrorEnableSlot);
    }
    slot = enabled;

    const u16 ep0_max_packet = speed == 1 ? 8 : xhci::default_ep0_max_packet(speed);
    const EndpointSetup ep0{1, kEndpointControl, ep0_max_packet, 0, ep0_phys, 8, 0};
    build_input_context(input, context_size_, route, speed, 1, 1u | (1u << 1), ep0);
    dcbaa_[slot] = output_phys;
    if (!command(xhci::make_address_device(input_phys, slot, false), completion) ||
        xhci::completion_code(completion) != 1) {
        return fail(kErrorAddressDevice);
    }
    sleep_us(kAddressRecoveryUs);

    xhci::ProducerRing ep0_ring;
    ep0_ring.init(reinterpret_cast<xhci::Trb*>(pages.to_ptr(ep0_phys)), kRingTrbs, ep0_phys);

    const ControlResult device = control_transfer(
        slot, ep0_ring, data_phys, get_descriptor(kDescriptorDevice, 0, 8));
    if (!device.ok || device.received < 8) {
        return fail(kErrorDeviceDescriptor);
    }
    if (speed == 1 && data[7] != ep0_max_packet) {
        const u64 dequeue = ep0_ring.physical_of(ep0_ring.enqueue_index());
        const EndpointSetup updated{1, kEndpointControl, data[7], 0, dequeue, 8, 0};
        build_input_context(input, context_size_, route, speed, 1, 1u << 1, updated);
        if (!command(xhci::make_evaluate_context(input_phys, slot), completion) ||
            xhci::completion_code(completion) != 1) {
            return fail(kErrorEvaluateContext);
        }
    }

    const ControlResult full_device = control_transfer(
        slot, ep0_ring, data_phys, get_descriptor(kDescriptorDevice, 0, 18));
    DeviceDescriptor descriptor;
    if (!full_device.ok || !parse_device_descriptor(data, full_device.received, descriptor)) {
        return fail(kErrorDeviceDescriptor);
    }

    const ControlResult header = control_transfer(
        slot, ep0_ring, data_phys, get_descriptor(kDescriptorConfiguration, 0, 9));
    if (!header.ok || header.received < 9) {
        return fail(kErrorConfigurationDescriptor);
    }
    const u32 total = static_cast<u32>(data[2]) | (static_cast<u32>(data[3]) << 8);
    if (total < 9) {
        return fail(kErrorConfigurationInvalid);
    }
    const u32 config_bytes = total < kPageBytes ? total : static_cast<u32>(kPageBytes);
    const ControlResult config = control_transfer(
        slot, ep0_ring, data_phys,
        get_descriptor(kDescriptorConfiguration, 0, static_cast<u16>(config_bytes)));
    if (!config.ok || config.received < config_bytes) {
        return fail(kErrorConfigurationDescriptor);
    }
    const xhci::ConfigSummary summary = xhci::summarize_configuration(data, config.received);
    write_device_line(route, speed, descriptor.vendor, descriptor.product, summary);

    if (descriptor.device_class == 9) {
        const u8 config_value = data[5];
        const ControlResult configured = control_transfer(
            slot, ep0_ring, data_phys, set_configuration(config_value));
        if (!configured.ok) {
            return fail(kErrorSetConfiguration);
        }
        const ControlResult descriptor_result = control_transfer(
            slot, ep0_ring, data_phys,
            SetupPacket{kHubRequestTypeDescriptor, kHubRequestDescriptor, kHubDescriptorValue, 0,
                        9});
        xhci::HubDescriptor hub_desc{};
        if (!descriptor_result.ok ||
            !xhci::parse_hub_descriptor(data, descriptor_result.received, hub_desc)) {
            return fail(kErrorHubDescriptor);
        }
        const u8 think_time = static_cast<u8>((hub_desc.characteristics >> 5) & 3u);
        __builtin_memset(input, 0, kPageBytes);
        reinterpret_cast<u32*>(input)[1] = 1u;
        u32* slot_ctx = reinterpret_cast<u32*>(input + context_size_);
        xhci::fill_slot_context(slot_ctx, route, speed, 1);
        xhci::fill_hub_fields(slot_ctx, hub_desc.ports, think_time);
        if (!command(xhci::make_configure_endpoint(input_phys, slot), completion) ||
            xhci::completion_code(completion) != 1) {
            return fail(kErrorConfigureEndpoint);
        }
        HubDevice hub{};
        hub.route = route;
        hub.slot = slot;
        hub.speed = speed;
        hub.ports = hub_desc.ports;
        hub.think_time = think_time;
        hub.power_on_2ms = hub_desc.power_on_2ms;
        hub.output_phys = output_phys;
        hub.input_phys = input_phys;
        hub.ep0_phys = ep0_phys;
        hub.data_phys = data_phys;
        hub.ep0 = ep0_ring;
        hub.data = data;
        u32 hub_index = kMaxHubs;
        {
            const u64 saved = lock_.lock(cpu_number());
            for (u32 i = 0; i < kMaxHubs; ++i) {
                if (!hubs_[i].in_use) {
                    hub_index = i;
                    break;
                }
            }
            if (hub_index != kMaxHubs) {
                hub.in_use = true;
                hubs_[hub_index] = hub;
            }
            lock_.unlock(saved);
        }
        if (hub_index == kMaxHubs) {
            return fail(kErrorHubNoRoom);
        }
        HubDevice& live = hubs_[hub_index];
        const u32 port_count = hub_desc.ports;
        if (route.depth == 0) {
            hub_deadline_ = deadline_in_us(kHubBringUpUs);
        }
        for (u32 p = 1; p <= port_count && !live.silent; ++p) {
            (void)hub_feature(live, true, static_cast<u8>(p), kHubPortPower);
        }
        const u64 power_us = static_cast<u64>(hub_desc.power_on_2ms) * kHubPowerScaleUs;
        sleep_us(power_us < kHubPowerMinUs ? kHubPowerMinUs : power_us);
        // A hub plugged in after boot leaves its ports to the hot plug watch,
        // which brings the devices up one at a time, as on root ports.
        if (hub_ports == nullptr) {
            for (u32 p = 1; p <= port_count && !live.silent && !expired(hub_deadline_); ++p) {
                xhci::HubPortStatus status{};
                if (!hub_get_status(live, static_cast<u8>(p), status) || !status.connected) {
                    continue;
                }
                u8 child_speed = 0;
                if (!hub_reset_port(live, static_cast<u8>(p), true, child_speed)) {
                    continue;
                }
                const xhci::DeviceRoute child =
                    xhci::route_below(route, slot, speed, static_cast<u8>(p));
                if (child.depth > kMaxRouteDepth) {
                    write_port_error(child, "too deep");
                    continue;
                }
                const char* child_error = nullptr;
                (void)enumerate_device(child, child_speed, pages, child_error, false, nullptr,
                                       nullptr);
            }
        }
        write_hub_line(route, hub_desc.ports, speed);
        if (hub_ports != nullptr) {
            *hub_ports = hub_desc.ports;
        }
        return Scan::NoInput;
    }

    if (!storage_only) {
        xhci::BootHid hids[kMaxHid] = {};
        const u32 found = xhci::find_boot_hids(data, config.received, hids, kMaxHid);
        u32 free_slots[kMaxHid] = {};
        u32 free_count = 0;
        {
            const u64 saved = lock_.lock(cpu_number());
            for (u32 i = 0; i < kMaxHid; ++i) {
                if (hid_[i].state == HidDevice::State::Absent) {
                    free_slots[free_count++] = i;
                }
            }
            lock_.unlock(saved);
        }
        if (found != 0 && free_count != 0) {
            const ControlResult configured = control_transfer(
                slot, ep0_ring, data_phys, set_configuration(hids[0].configuration_value));
            if (!configured.ok) {
                return fail(kErrorSetConfiguration);
            }
            struct Assignment {
                xhci::BootHid info;
                u64 ring_phys;
                u64 report_phys;
                u16 report_bytes;
                u8 dci;
            };
            EndpointSetup endpoints[kMaxHid] = {};
            Assignment chosen[kMaxHid] = {};
            u32 active = 0;
            u8 highest_dci = 0;
            for (u32 i = 0; i < found && active < free_count; ++i) {
                const ControlResult boot_protocol = control_transfer(
                    slot, ep0_ring, data_phys,
                    SetupPacket{0x21, 0x0B, 0, hids[i].interface_number, 0});
                if (!boot_protocol.ok) {
                    continue;
                }
                // A boot HID device may stall SET_IDLE; EP0 is recovered by
                // the failed transfer.
                control_transfer(slot, ep0_ring, data_phys,
                                 SetupPacket{0x21, 0x0A, 0, hids[i].interface_number, 0});
                const u16 endpoint_max = hids[i].max_packet & 0x7FFu;
                const u16 min_report = hids[i].protocol == xhci::kKeyboardProtocol ? 8 : 3;
                if (endpoint_max < min_report) {
                    continue;
                }
                const u64 ring_phys = pages.alloc_pages(1);
                if (ring_phys == 0) {
                    return fail(kErrorDeviceMemory);
                }
                hid_pages[hid_page_count++] = ring_phys;
                const u64 report_phys = pages.alloc_pages(1);
                if (report_phys == 0) {
                    return fail(kErrorDeviceMemory);
                }
                hid_pages[hid_page_count++] = report_phys;
                const u8 dci = static_cast<u8>(2 * (hids[i].endpoint_address & 0x0Fu) + 1);
                endpoints[active] = EndpointSetup{
                    dci, kEndpointInterruptIn, endpoint_max,
                    xhci::endpoint_interval(speed, hids[i].interval), ring_phys, endpoint_max,
                    endpoint_max};
                chosen[active] = Assignment{
                    hids[i], ring_phys, report_phys,
                    xhci::interrupt_transfer_length(hids[i].max_packet), dci};
                if (dci > highest_dci) {
                    highest_dci = dci;
                }
                ++active;
            }
            if (active == 0) {
                return release(Scan::NoInput);
            }
            build_hid_input_context(input, context_size_, route, speed, endpoints, active,
                                    highest_dci);
            if (!command(xhci::make_configure_endpoint(input_phys, slot), completion) ||
                xhci::completion_code(completion) != 1) {
                return fail(kErrorConfigureEndpoint);
            }
            const u64 saved = lock_.lock(cpu_number());
            for (u32 i = 0; i < active; ++i) {
                HidDevice& entry = hid_[free_slots[i]];
                entry = HidDevice{};
                entry.route = route;
                entry.slot = slot;
                entry.dci = chosen[i].dci;
                entry.protocol = chosen[i].info.protocol;
                entry.report_bytes = chosen[i].report_bytes;
                if (i == 0) {
                    entry.output_phys = output_phys;
                    entry.input_phys = input_phys;
                    entry.ep0_phys = ep0_phys;
                    entry.data_phys = data_phys;
                }
                entry.ring_phys = chosen[i].ring_phys;
                entry.ring.init(
                    reinterpret_cast<xhci::Trb*>(pages.to_ptr(chosen[i].ring_phys)), kRingTrbs,
                    chosen[i].ring_phys);
                entry.report = pages.to_ptr(chosen[i].report_phys);
                entry.report_phys = chosen[i].report_phys;
                entry.queue.clear();
                // The transfers are queued only once every port is enumerated:
                // one a key or a move completed meanwhile would end in another
                // device's event loop, unseen.
                entry.state = HidDevice::State::Ready;
            }
            lock_.unlock(saved);
            return Scan::Input;
        }
    }

    const MassStorageInterface storage = find_mass_storage(data, config.received);
    u32 entry = kNoStorage;
    for (u32 i = 0; i < kMaxStorage && entry == kNoStorage && storage.found; ++i) {
        if (!storage_[i].in_use && storage_gates_[i].idle()) {
            entry = i;
        }
    }
    if (!storage.found || entry == kNoStorage) {
        if (storage.found) {
            error = kErrorNoRoom;
            write_port_error(route, error);
            return release(Scan::Failed);
        }
        return release(Scan::NoInput);
    }
    StorageDevice& found = storage_[entry];
    // The pump looks at the entries from the interrupt: it sees the entry
    // either free or taken, never half written.
    u64 saved = lock_.lock(cpu_number());
    found = StorageDevice{.owner = this};
    found.in_use = true;
    if (entry >= storage_count_) {
        storage_count_ = entry + 1;
    }
    lock_.unlock(saved);
    found.route = route;
    found.slot = slot;
    found.speed = speed;
    found.input_phys = input_phys;
    found.input = input;
    found.ep0_phys = ep0_phys;
    found.ep0 = ep0_ring;
    found.data_phys = data_phys;
    found.data = data;
    found.output_phys = output_phys;
    if (!configure_storage(found, storage)) {
        const u64 rings[] = {found.in.ring_phys, found.out.ring_phys};
        saved = lock_.lock(cpu_number());
        found = StorageDevice{};
        lock_.unlock(saved);
        error = kErrorStorageSetup;
        write_port_error(route, error);
        if (!disable_slot(slot)) {
            return Scan::Failed;
        }
        slot = 0;
        for (u64 ring : rings) {
            if (ring != 0) {
                pages.free_pages(ring, 1);
            }
        }
        return release(Scan::Failed);
    }
    if (storage_index != nullptr) {
        *storage_index = entry;
    }
    return Scan::NoInput;
}

// Selects the configuration and the interface setting, asks for the number
// of logical units and adds both bulk endpoints, each on a ring of its own
// page.
bool Xhci::configure_storage(StorageDevice& device, const MassStorageInterface& info) {
    if (!control_transfer(device.slot, device.ep0, device.data_phys,
                          set_configuration(info.config_value))
             .ok) {
        return false;
    }
    if (info.alt_setting != 0 &&
        !control_transfer(device.slot, device.ep0, device.data_phys,
                          SetupPacket{0x01, 11, info.alt_setting, info.interface_number, 0})
             .ok) {
        return false;
    }
    // A device with one logical unit may stall GET_MAX_LUN.
    device.max_lun = 0;
    const ControlResult lun = control_transfer(device.slot, device.ep0, device.data_phys,
                                               get_max_lun(info.interface_number));
    if (lun.ok && lun.received >= 1) {
        device.max_lun = device.data[0] & 0x0Fu;
    }
    device.interface_number = info.interface_number;

    // The device descriptor names the vendor and the product.
    const ControlResult descriptor = control_transfer(
        device.slot, device.ep0, device.data_phys, get_descriptor(kDescriptorDevice, 0, 18));
    DeviceDescriptor parsed;
    if (descriptor.ok && parse_device_descriptor(device.data, descriptor.received, parsed)) {
        device.vendor = parsed.vendor;
        device.product = parsed.product;
    }

    device.in.address = info.bulk_in_ep;
    device.in.dci = xhci::endpoint_dci(info.bulk_in_ep);
    device.in.max_packet = xhci::bulk_max_packet(info.bulk_in_max_packet, device.speed);
    device.out.address = info.bulk_out_ep;
    device.out.dci = xhci::endpoint_dci(info.bulk_out_ep);
    device.out.max_packet = xhci::bulk_max_packet(info.bulk_out_max_packet, device.speed);
    // Only SuperSpeed endpoints burst.
    if (device.speed >= 4) {
        device.in.burst = info.bulk_in_burst > 15 ? 15 : info.bulk_in_burst;
        device.out.burst = info.bulk_out_burst > 15 ? 15 : info.bulk_out_burst;
    }
    StorageDevice::Bulk* const bulks[] = {&device.in, &device.out};
    for (StorageDevice::Bulk* bulk : bulks) {
        bulk->ring_phys = ring_pages_ != nullptr ? ring_pages_->alloc_pages(1) : 0;
        if (bulk->ring_phys == 0 || (!ac64_ && bulk->ring_phys + kPageBytes > kFourGiB)) {
            return false;
        }
        bulk->ring.init(reinterpret_cast<xhci::Trb*>(ring_pages_->to_ptr(bulk->ring_phys)),
                        kRingTrbs, bulk->ring_phys);
    }
    const u32 add = (1u << device.in.dci) | (1u << device.out.dci);
    if (!configure_bulk(device, 0, add)) {
        return false;
    }
    device.present = true;
    return true;
}

// Runs a Configure Endpoint command that drops and adds the bulk endpoints
// in the masks, with each added one starting at the beginning of its ring.
bool Xhci::configure_bulk(StorageDevice& device, u32 drop, u32 add) {
    u8* input = device.input;
    __builtin_memset(input, 0, kPageBytes);
    u32* control = reinterpret_cast<u32*>(input);
    control[0] = drop;
    // The slot context comes along, as some controllers require.
    control[1] = add | 1u;
    const u8 entries = device.in.dci > device.out.dci ? device.in.dci : device.out.dci;
    xhci::fill_slot_context(reinterpret_cast<u32*>(input + context_size_), device.route,
                            device.speed, entries);
    StorageDevice::Bulk* const bulks[] = {&device.in, &device.out};
    for (StorageDevice::Bulk* bulk : bulks) {
        if ((add & (1u << bulk->dci)) == 0) {
            continue;
        }
        xhci::EndpointConfig config;
        config.type = (bulk->address & 0x80u) != 0 ? xhci::kEndpointTypeBulkIn
                                                   : xhci::kEndpointTypeBulkOut;
        config.max_packet = bulk->max_packet;
        config.max_burst = bulk->burst;
        config.dequeue = bulk->ring.physical_of(bulk->ring.enqueue_index());
        config.average_trb = kBulkAverageTrb;
        xhci::fill_endpoint_context(context_dwords(input, bulk->dci, context_size_), config);
    }
    xhci::Trb completion{};
    return command(xhci::make_configure_endpoint(device.input_phys, device.slot), completion) &&
           xhci::completion_code(completion) == xhci::kCompletionSuccess;
}

// Puts the host side of a bulk endpoint back to its start: a halted one is
// reset, a running one stopped, which cancels whatever TD it was on; then
// the endpoint is dropped and added again on its emptied ring, which also
// restarts its data toggle or sequence number, as CLEAR_FEATURE(HALT) does
// on the device side.
//
// Either command may find the endpoint in the other state, or already
// stopped, and fail with a context state error; the endpoint state in the
// output context tells. When the controller does not answer, or the
// endpoint still runs, its ring is left alone and the device fails: the
// controller may still be reading the ring.
// Takes the TD of an endpoint back from the controller, also for a device
// being let go of, whose slot is still enabled while a call is on it.
bool Xhci::stop_bulk(StorageDevice& device, StorageDevice::Bulk& endpoint) {
    if (device.slot == 0 || endpoint.ring_phys == 0) {
        return false;
    }
    xhci::Trb completion{};
    bool answered =
        command(endpoint.halted ? xhci::make_reset_endpoint(device.slot, endpoint.dci)
                                : xhci::make_stop_endpoint(device.slot, endpoint.dci),
                completion);
    if (answered && endpoint_state(device, endpoint.dci) == kEndpointRunning) {
        answered = command(xhci::make_stop_endpoint(device.slot, endpoint.dci), completion);
    }
    if (!answered || endpoint_state(device, endpoint.dci) == kEndpointRunning) {
        endpoint.halted = true;
        device.present = false;
        return false;
    }
    u64 saved = lock_.lock(cpu_number());
    completions_.disarm(device.slot, endpoint.dci);
    lock_.unlock(saved);
    return true;
}

bool Xhci::reset_bulk(StorageDevice& device, StorageDevice::Bulk& endpoint) {
    if (!stop_bulk(device, endpoint) || !__atomic_load_n(&device.present, __ATOMIC_ACQUIRE)) {
        return false;
    }
    // The endpoint is stopped now, so its ring is the host's alone.
    xhci::Trb* trbs = reinterpret_cast<xhci::Trb*>(ring_pages_->to_ptr(endpoint.ring_phys));
    __builtin_memset(trbs, 0, kPageBytes);
    endpoint.ring.init(trbs, kRingTrbs, endpoint.ring_phys);
    const u32 mask = 1u << endpoint.dci;
    const bool ok = configure_bulk(device, mask, mask);
    endpoint.halted = !ok;
    return ok;
}

// The state the controller keeps in the output context of an endpoint.
u32 Xhci::endpoint_state(const StorageDevice& device, u8 dci) const {
    const volatile u32* context = reinterpret_cast<const volatile u32*>(
        ring_pages_->to_ptr(device.output_phys) + static_cast<u64>(dci) * context_size_);
    return context[0] & kEndpointStateMask;
}

bool Xhci::storage_pipe(u32 index, UsbPipe& out) {
    if (index >= storage_count_ || !storage_[index].present) {
        return false;
    }
    StorageDevice& device = storage_[index];
    out = UsbPipe{};
    out.ctx = &device;
    out.generation = gate_of(device).generation();
    out.control = &pipe_control;
    out.bulk = &pipe_bulk;
    out.clear_halt = &pipe_clear_halt;
    out.set_bulk_timeout = &pipe_set_bulk_timeout;
    out.dma_limit = ac64_ ? ~u64{0} : kFourGiB;
    out.max_bulk = static_cast<u32>(xhci::kTrbBoundary * (xhci::kMaxTdTrbs - 1));
    out.vendor = device.vendor;
    out.product = device.product;
    out.interface_number = device.interface_number;
    out.bulk_in = device.in.address;
    out.bulk_out = device.out.address;
    out.max_lun = device.max_lun;
    out.host = "xhci";
    return true;
}

UsbXfer Xhci::storage_control(StorageDevice& device, u32 generation, const SetupPacket& setup, u8* data,
                              u32& transferred) {
    transferred = 0;
    const PipeGate::Use use(gate_of(device), generation);
    if (!use.current() || !device.present || setup.length > kControlBufferBytes ||
        (setup.length != 0 && data == nullptr)) {
        return UsbXfer::Error;
    }
    const bool in = (setup.request_type & 0x80u) != 0;
    if (!in && setup.length != 0) {
        __builtin_memcpy(device.data, data, setup.length);
    }
    const ControlResult result = control_transfer(device.slot, device.ep0, device.data_phys, setup);
    if (!result.ok) {
        // EP0 is recovered either way, and a control request a device does
        // not support is answered with a STALL; the two are not told apart.
        return UsbXfer::Stall;
    }
    transferred = result.received;
    if (in && transferred != 0) {
        __builtin_memcpy(data, device.data, transferred);
    }
    return UsbXfer::Ok;
}

UsbXfer Xhci::storage_bulk(StorageDevice& device, u32 generation, bool in, u64 phys, u32 length,
                           u32& transferred) {
    transferred = 0;
    StorageDevice::Bulk& endpoint = in ? device.in : device.out;
    const PipeGate::Use use(gate_of(device), generation);
    if (!use.current() || !__atomic_load_n(&device.present, __ATOMIC_ACQUIRE)) {
        return UsbXfer::Error;
    }
    if (endpoint.halted) {
        return UsbXfer::Stall;
    }
    if (!ac64_ && (phys >= kFourGiB || length > kFourGiB - phys)) {
        return UsbXfer::Error;
    }
    xhci::Trb td[xhci::kMaxTdTrbs] = {};
    const u32 count =
        xhci::build_bulk_td(phys, length, endpoint.max_packet, in, td, xhci::kMaxTdTrbs);
    if (count == 0) {
        return UsbXfer::Error;
    }
    u64 saved = lock_.lock(cpu_number());
    const u32 first = static_cast<u32>(endpoint.ring.enqueue_index());
    bool queued = true;
    for (u32 i = 0; i < count && queued; ++i) {
        queued = endpoint.ring.push(td[i]);
    }
    queued = queued && completions_.arm(device.slot, endpoint.dci, endpoint.ring.base_physical(),
                                        endpoint.ring.trb_count(), first, count, true);
    if (queued) {
        memory_fence();
        doorbells_[device.slot] = endpoint.dci;
    }
    lock_.unlock(saved);
    if (!queued) {
        return UsbXfer::Error;
    }

    xhci::TransferCompletion done;
    if (!wait_transfer(device.slot, endpoint.dci, device.bulk_timeout_us, done,
                       &device.present)) {
        // The TD is still the controller's: the buffer is the caller's again
        // only once the endpoint has stopped.
        if (!stop_bulk(device, endpoint)) {
            return UsbXfer::Stuck;
        }
        reset_bulk(device, endpoint);
        return UsbXfer::Timeout;
    }
    if (done.code == xhci::kCompletionSuccess || done.code == xhci::kCompletionShortPacket) {
        transferred = xhci::td_bytes_done(td, count, done.offset, done.residue);
        return UsbXfer::Ok;
    }
    // A STALL, a babble or a transaction error the controller gave up on
    // retrying: the endpoint is halted until clear_halt resets it.
    endpoint.halted = true;
    if (done.code == xhci::kCompletionStall) {
        transferred = xhci::td_bytes_done(td, count, done.offset, done.residue);
        return UsbXfer::Stall;
    }
    return UsbXfer::Error;
}

bool Xhci::storage_clear_halt(StorageDevice& device, u32 generation, u8 endpoint) {
    const PipeGate::Use use(gate_of(device), generation);
    if (!use.current()) {
        return false;
    }
    StorageDevice::Bulk* bulk = nullptr;
    if (endpoint == device.in.address) {
        bulk = &device.in;
    } else if (endpoint == device.out.address) {
        bulk = &device.out;
    }
    if (bulk == nullptr || !device.present) {
        return false;
    }
    const bool host = reset_bulk(device, *bulk);
    const bool cleared =
        control_transfer(device.slot, device.ep0, device.data_phys, clear_endpoint_halt(endpoint))
            .ok;
    return host && cleared;
}

PortSample Xhci::sample_port(u32 port) {
    PortSample sample{};
    if (!running_ || port == 0 || port > ports_) {
        sample.ours = false;
        return sample;
    }
    const u32 offset = port_offset(port);
    const u64 saved = lock_.lock(cpu_number());
    const u32 status = read32(operational_, offset);
    const u32 taken = status & (kPortConnectChange | kPortOverCurrentChange);
    if (taken != 0) {
        write32(operational_, offset, (status & kPortPower) | taken);
    }
    sample.connected = (status & kPortConnected) != 0;
    // Taken whatever the register says, so that one change is told once.
    const bool cleared = take_port_connect(port);
    sample.changed = cleared || (status & kPortConnectChange) != 0;
    sample.overcurrent = (status & kPortOverCurrent) != 0;
    sample.ours = true;
    for (u32 i = 0; i < storage_count_; ++i) {
        const StorageDevice& device = storage_[i];
        if (device.in_use && !device.retired && device.route.depth == 0 &&
            on_root(device.route, port) && !device.present) {
            sample.changed = true;
        }
    }
    const xhci::DeviceRoute root = root_route(port);
    for (const HidDevice& device : hid_) {
        if (device.state == HidDevice::State::Lost && xhci::route_same(device.route, root)) {
            sample.changed = true;
        }
    }
    lock_.unlock(saved);
    return sample;
}

bool Xhci::sample_hub_port(const xhci::DeviceRoute& hub_route, u8 port, PortSample& sample) {
    sample = PortSample{};
    HubDevice* hub = hub_on_route_mut(hub_route);
    if (hub == nullptr || port == 0 || port > hub->ports) {
        sample.ours = false;
        return false;
    }
    xhci::HubPortStatus status{};
    if (!hub_get_status(*hub, port, status) ||
        (status.connect_change && !hub_feature(*hub, false, port, kHubPortConnectionChange))) {
        sample.ours = false;
        return false;
    }
    sample.connected = status.connected;
    sample.changed = status.connect_change;
    sample.ours = true;
    sample.overcurrent = false;
    const xhci::DeviceRoute child = xhci::route_below(hub->route, hub->slot, hub->speed, port);
    const u64 saved = lock_.lock(cpu_number());
    for (u32 i = 0; i < storage_count_; ++i) {
        const StorageDevice& device = storage_[i];
        if (device.in_use && !device.retired && xhci::route_same(device.route, child) &&
            !device.present) {
            sample.changed = true;
        }
    }
    for (const HidDevice& device : hid_) {
        if (device.state == HidDevice::State::Lost && xhci::route_same(device.route, child)) {
            sample.changed = true;
        }
    }
    lock_.unlock(saved);
    return true;
}

bool Xhci::start_hid_transfers(HidDevice& device) {
    if (!queue_reports(device)) {
        return false;
    }
    memory_fence();
    doorbells_[device.slot] = device.dci;
    return true;
}

Xhci::ControlResult Xhci::hub_transfer(HubDevice& hub, const SetupPacket& setup) {
    const ControlResult result = control_transfer(hub.slot, hub.ep0, hub.data_phys, setup);
    hub.silent = !result.ok;
    return result;
}

bool Xhci::hub_feature(HubDevice& hub, bool set, u8 port, u16 feature) {
    const SetupPacket setup = hub_port_request(
        set ? kHubRequestSetFeature : kHubRequestClearFeature, feature, port);
    return hub_transfer(hub, setup).ok;
}

bool Xhci::hub_get_status(HubDevice& hub, u8 port, xhci::HubPortStatus& out) {
    const ControlResult result = hub_transfer(
        hub, SetupPacket{kHubRequestTypeIn, kHubRequestGetStatus, 0, port, 4});
    if (!result.ok || result.received < 4) {
        return false;
    }
    out = xhci::decode_hub_port_status(hub.data);
    return true;
}

bool Xhci::hub_reset_port(HubDevice& hub, u8 port, bool debounce, u8& speed) {
    if (!hub_feature(hub, false, port, kHubPortConnectionChange)) {
        return false;
    }
    if (debounce) {
        sleep_us(kPortDebounceUs);
    }
    if (!hub_feature(hub, true, port, kHubPortReset)) {
        return false;
    }
    const Deadline end = deadline_in_us(kPortResetTimeoutUs);
    xhci::HubPortStatus status{};
    bool reset = false;
    for (;;) {
        if (!hub_get_status(hub, port, status)) {
            return false;
        }
        if (status.reset_change && status.enabled) {
            reset = true;
            break;
        }
        if (expired(end)) {
            break;
        }
        sleep_us(kResetRecoveryUs);
    }
    if (!reset || !hub_feature(hub, false, port, kHubPortResetChange)) {
        return false;
    }
    sleep_us(kResetRecoveryUs);
    speed = status.speed;
    return true;
}

Xhci::HubDevice* Xhci::hub_on_route_mut(const xhci::DeviceRoute& route) {
    for (HubDevice& hub : hubs_) {
        if (hub.in_use && xhci::route_same(hub.route, route)) {
            return &hub;
        }
    }
    return nullptr;
}

const Xhci::HubDevice* Xhci::hub_on_route(const xhci::DeviceRoute& route) const {
    for (const HubDevice& hub : hubs_) {
        if (hub.in_use && xhci::route_same(hub.route, route)) {
            return &hub;
        }
    }
    return nullptr;
}

const Xhci::HubDevice* Xhci::hub(u32 index) const {
    return index < kMaxHubs && hubs_[index].in_use ? &hubs_[index] : nullptr;
}

Xhci::Attach Xhci::complete_attach(const xhci::DeviceRoute& route, Scan result, u32 found,
                                   u8 hub_ports, u32& index, const char*& error) {
    if (result == Scan::Failed) {
        return Attach::Failed;
    }
    const u64 saved = lock_.lock(cpu_number());
    bool queued = true;
    for (HidDevice& device : hid_) {
        if (device.state == HidDevice::State::Ready &&
            xhci::route_under(device.route, route) && !start_hid_transfers(device)) {
            queued = false;
            break;
        }
    }
    lock_.unlock(saved);
    if (!queued) {
        error = kErrorDeviceMemory;
        detach_route(route);
        return Attach::Failed;
    }
    if (result == Scan::Input) {
        return Attach::Input;
    }
    if (hub_ports != 0) {
        return Attach::Hub;
    }
    if (found != kNoStorage) {
        index = found;
        return Attach::Storage;
    }
    return Attach::Other;
}

Xhci::Attach Xhci::attach_port(u32 port, u32& index, const char*& error) {
    error = nullptr;
    if (!running_ || ring_pages_ == nullptr || port == 0 || port > ports_) {
        error = kErrorPortDown;
        return Attach::Failed;
    }
    // The connection was debounced by the caller's watch of the port.
    const u8 speed = bring_up_port(port, false);
    if (speed == 0) {
        error = kErrorPortDown;
        return Attach::Failed;
    }
    const xhci::DeviceRoute route = root_route(port);
    u32 found = kNoStorage;
    u8 hub_ports = 0;
    const Scan result =
        enumerate_device(route, speed, *ring_pages_, error, false, &found, &hub_ports);
    return complete_attach(route, result, found, hub_ports, index, error);
}

Xhci::Attach Xhci::attach_hub_port(const xhci::DeviceRoute& hub_route, u8 port, u32& index,
                                   const char*& error) {
    error = nullptr;
    if (!running_ || ring_pages_ == nullptr) {
        error = kErrorPortDown;
        return Attach::Failed;
    }
    HubDevice* hub = hub_on_route_mut(hub_route);
    if (hub == nullptr || port == 0 || port > hub->ports) {
        error = kErrorPortDown;
        return Attach::Failed;
    }
    const xhci::DeviceRoute child =
        xhci::route_below(hub->route, hub->slot, hub->speed, port);
    if (child.depth > kMaxRouteDepth) {
        error = "too deep";
        write_port_error(child, error);
        return Attach::Failed;
    }
    u8 speed = 0;
    if (!hub_reset_port(*hub, port, false, speed)) {
        error = kErrorPortDown;
        return Attach::Failed;
    }
    u32 found = kNoStorage;
    u8 hub_ports = 0;
    const Scan result =
        enumerate_device(child, speed, *ring_pages_, error, false, &found, &hub_ports);
    return complete_attach(child, result, found, hub_ports, index, error);
}

const void* Xhci::storage_on_route(const xhci::DeviceRoute& route) const {
    for (u32 i = 0; i < storage_count_; ++i) {
        if (storage_[i].in_use && !storage_[i].retired &&
            xhci::route_same(storage_[i].route, route)) {
            return &storage_[i];
        }
    }
    return nullptr;
}

const void* Xhci::port_storage(u32 port) const {
    return storage_on_route(root_route(port));
}

const Xhci::StorageDevice* Xhci::storage_entry(u32 index) const {
    if (index >= storage_count_ || !storage_[index].in_use) {
        return nullptr;
    }
    return &storage_[index];
}

bool Xhci::hid_on_route(const xhci::DeviceRoute& route) const {
    for (const HidDevice& device : hid_) {
        if (device.state != HidDevice::State::Absent &&
            xhci::route_same(device.route, route)) {
            return true;
        }
    }
    return false;
}

bool Xhci::hid_on_port(u32 port) const {
    return hid_on_route(root_route(port));
}

bool Xhci::device_on_route(const xhci::DeviceRoute& route) const {
    return hid_on_route(route) || storage_on_route(route) != nullptr ||
           hub_on_route(route) != nullptr;
}

bool Xhci::detach_route(const xhci::DeviceRoute& route) {
    constexpr u32 kMaxPending = kMaxHid + kMaxStorage + kMaxHubs;
    Released pending[kMaxPending] = {};
    u32 pending_count = 0;
    bool released = true;
    retire_storage(route);
    for (u32 i = 0; i < storage_count_; ++i) {
        StorageDevice& device = storage_[i];
        if (!device.in_use || !xhci::route_under(device.route, route)) {
            continue;
        }
        // Its fields and pages stay until no call is on it any more.
        if (!io_wait([&] { return storage_gates_[i].idle(); }, kStorageDrainUs)) {
            device.retired = true;
            released = false;
            continue;
        }
        pending[pending_count++] = take_storage(device);
    }
    {
        const u64 saved = lock_.lock(cpu_number());
        for (HidDevice& device : hid_) {
            if (device.state == HidDevice::State::Absent ||
                !xhci::route_under(device.route, route)) {
                continue;
            }
            Released& item = pending[pending_count++];
            item.slot = device.slot;
            item.depth = device.route.depth;
            item.pages[0] = device.output_phys;
            item.pages[1] = device.input_phys;
            item.pages[2] = device.ep0_phys;
            item.pages[3] = device.data_phys;
            item.pages[4] = device.ring_phys;
            item.pages[5] = device.report_phys;
            item.page_count = 6;
            device = HidDevice{};
        }
        for (HubDevice& hub : hubs_) {
            if (!hub.in_use || !xhci::route_under(hub.route, route)) {
                continue;
            }
            completions_.disarm(hub.slot, 1);
            Released& item = pending[pending_count++];
            item.slot = hub.slot;
            item.depth = hub.route.depth;
            const u64 pages[] = {hub.output_phys, hub.input_phys, hub.ep0_phys, hub.data_phys};
            for (u32 n = 0; n < 4; ++n) {
                item.pages[n] = pages[n];
            }
            item.page_count = 4;
            hub = HubDevice{};
        }
        lock_.unlock(saved);
    }
    u8 slots[kMaxPending] = {};
    bool slot_ok[kMaxPending] = {};
    u32 slot_count = 0;
    u8 max_depth = 0;
    for (u32 i = 0; i < pending_count; ++i) {
        if (pending[i].depth > max_depth) {
            max_depth = pending[i].depth;
        }
    }
    const u32 depth_steps = static_cast<u32>(max_depth) + 1;
    for (u32 step = 0; step < depth_steps; ++step) {
        const u8 depth = static_cast<u8>(static_cast<u32>(max_depth) - step);
        for (u32 i = 0; i < pending_count; ++i) {
            if (pending[i].depth != depth) {
                continue;
            }
            u32 s = 0;
            while (s < slot_count && slots[s] != pending[i].slot) {
                ++s;
            }
            if (s == slot_count) {
                slots[slot_count] = pending[i].slot;
                slot_ok[slot_count] = disable_slot(pending[i].slot);
                if (!slot_ok[slot_count]) {
                    released = false;
                }
                ++slot_count;
            }
            if (!slot_ok[s] || ring_pages_ == nullptr) {
                continue;
            }
            for (u32 n = 0; n < pending[i].page_count; ++n) {
                if (pending[i].pages[n] != 0) {
                    ring_pages_->free_pages(pending[i].pages[n], 1);
                }
            }
        }
    }
    return released;
}

void Xhci::retire_storage(const xhci::DeviceRoute& route) {
    const u64 saved = lock_.lock(cpu_number());
    for (u32 i = 0; i < storage_count_; ++i) {
        if (storage_[i].in_use && xhci::route_under(storage_[i].route, route)) {
            __atomic_store_n(&storage_[i].present, false, __ATOMIC_SEQ_CST);
            storage_gates_[i].revoke();
        }
    }
    lock_.unlock(saved);
}

Xhci::Released Xhci::take_storage(StorageDevice& device) {
    const u64 saved = lock_.lock(cpu_number());
    completions_.disarm(device.slot, 1);
    completions_.disarm(device.slot, device.in.dci);
    completions_.disarm(device.slot, device.out.dci);
    const Released item{device.slot,
                        device.route.depth,
                        6,
                        {device.output_phys, device.input_phys, device.ep0_phys, device.data_phys,
                         device.in.ring_phys, device.out.ring_phys}};
    // The owner stays: a late caller of the old pipe reads it.
    device = StorageDevice{.owner = this};
    lock_.unlock(saved);
    return item;
}

void Xhci::reap_storage() {
    for (u32 i = 0; i < storage_count_; ++i) {
        StorageDevice& device = storage_[i];
        if (!device.in_use || !device.retired || !storage_gates_[i].idle()) {
            continue;
        }
        const Released item = take_storage(device);
        if (!disable_slot(item.slot) || ring_pages_ == nullptr) {
            continue;
        }
        for (u32 n = 0; n < item.page_count; ++n) {
            if (item.pages[n] != 0) {
                ring_pages_->free_pages(item.pages[n], 1);
            }
        }
    }
}

void Xhci::set_bulk_timeout(StorageDevice& device, u32 generation, u64 timeout_us) {
    const PipeGate::Use use(gate_of(device), generation);
    if (use.current()) {
        device.bulk_timeout_us = timeout_us;
    }
}

bool Xhci::detach_port(u32 port) {
    return detach_route(root_route(port));
}

Xhci::Scan Xhci::scan(PhysAllocator& pages, const char*& error) {
    error = nullptr;
    {
        const u64 saved = lock_.lock(cpu_number());
        for (HidDevice& device : hid_) {
            device = HidDevice{};
        }
        storage_count_ = 0;
        for (HubDevice& hub : hubs_) {
            hub = HubDevice{};
        }
        for (u32 i = 0; i < 8; ++i) {
            port_connects_[i] = 0;
        }
        lock_.unlock(saved);
    }
    ring_pages_ = &pages;
    const char* failure = nullptr;
    // Ports report their devices late after Run; one window covers them all.
    const Deadline detect = deadline_in_us(kPortDetectTimeoutUs);
    for (u32 port = 1; port <= ports_; ++port) {
        const u32 offset = port_offset(port);
        u32 status = read32(operational_, offset);
        bool reported = false;
        while ((status & kPortConnected) == 0 && !reported && !expired(detect)) {
            drain_if_free();
            reported = take_port_change(port);
            cpu_pause();
            status = read32(operational_, offset);
        }
        if ((status & kPortConnected) == 0) {
            continue;
        }
        const u8 speed = bring_up_port(port, true);
        if (speed == 0) {
            write_port_error(root_route(port), "does not come up");
            continue;
        }
        const char* port_error = nullptr;
        const Scan result = enumerate_device(root_route(port), speed, pages, port_error, false,
                                             nullptr, nullptr);
        if (result == Scan::Failed && failure == nullptr) {
            failure = port_error;
        }
    }
    const u64 saved = lock_.lock(cpu_number());
    bool any_ready = false;
    for (const HidDevice& device : hid_) {
        any_ready = any_ready || device.state == HidDevice::State::Ready;
    }
    bool queued = true;
    if (any_ready) {
        for (HidDevice& device : hid_) {
            if (device.state == HidDevice::State::Ready && !start_hid_transfers(device)) {
                queued = false;
                break;
            }
        }
    }
    lock_.unlock(saved);
    if (any_ready) {
        if (!queued) {
            for (u32 port = 1; port <= ports_; ++port) {
                detach_route(root_route(port));
            }
            error = kErrorDeviceMemory;
            return Scan::Failed;
        }
        return Scan::Input;
    }
    if (failure != nullptr) {
        error = failure;
        return Scan::Failed;
    }
    return Scan::NoInput;
}

void Xhci::pump_events() {
    if (running_) {
        drain_if_free();
    }
}

Xhci::KeyEvent Xhci::poll_hid(u32 index, u8* report, u32& length, u8& protocol) {
    protocol = 0;
    if (index >= kMaxHid || !running_) {
        return KeyEvent::None;
    }
    // Whoever holds the lock now moves the reports into the queue; they are
    // popped at the next poll.
    u64 saved = 0;
    if (!lock_.try_lock(cpu_number(), saved)) {
        return KeyEvent::None;
    }
    drain_locked();
    HidDevice& device = hid_[index];
    KeyEvent result = KeyEvent::None;
    if (device.state == HidDevice::State::Lost) {
        if (!device.lost_reported) {
            device.lost_reported = true;
            protocol = device.protocol;
            result = KeyEvent::Lost;
        }
    } else if (device.state == HidDevice::State::Ready && device.queue.pop(report, length)) {
        protocol = device.protocol;
        result = KeyEvent::Report;
    }
    lock_.unlock(saved);
    return result;
}

// The queries below read single bytes without lock_: the timer asks them, and
// must not wait for a lock a stopped CPU holds. A report is routed only by
// poll_hid, which takes it.
u32 Xhci::hid_count() const {
    u32 count = 0;
    for (u32 i = 0; i < kMaxHid; ++i) {
        if (hid_[i].state != HidDevice::State::Absent) {
            count = i + 1;
        }
    }
    return count;
}

u8 Xhci::hid_protocol(u32 i) const {
    return i < kMaxHid && hid_[i].state != HidDevice::State::Absent ? hid_[i].protocol : 0;
}

bool Xhci::has_keyboard() const {
    for (const HidDevice& device : hid_) {
        if (device.state == HidDevice::State::Ready &&
            device.protocol == xhci::kKeyboardProtocol) {
            return true;
        }
    }
    return false;
}

bool Xhci::has_mouse() const {
    for (const HidDevice& device : hid_) {
        if (device.state == HidDevice::State::Ready &&
            device.protocol == xhci::kMouseProtocol) {
            return true;
        }
    }
    return false;
}

}
