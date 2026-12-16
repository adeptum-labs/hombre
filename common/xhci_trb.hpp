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

#include "types.hpp"

// TRBs, the ring cursors the driver keeps on the host side, and the descriptor
// and speed helpers the enumeration path needs. Nothing here touches hardware:
// the rings write into DMA memory that the caller owns. The controller reads
// TRBs as little endian, which is what plain u64 and u32 stores give on x86.

namespace hombre::xhci {

struct Trb {
    u64 parameter;
    u32 status;
    u32 control;
};

static_assert(sizeof(Trb) == 16);
static_assert(__builtin_offsetof(Trb, status) == 8);
static_assert(__builtin_offsetof(Trb, control) == 12);

inline constexpr u32 kTrbNormal = 1;
inline constexpr u32 kTrbSetupStage = 2;
inline constexpr u32 kTrbDataStage = 3;
inline constexpr u32 kTrbStatusStage = 4;
inline constexpr u32 kTrbLink = 6;
inline constexpr u32 kTrbEnableSlot = 9;
inline constexpr u32 kTrbDisableSlot = 10;
inline constexpr u32 kTrbAddressDevice = 11;
inline constexpr u32 kTrbConfigureEndpoint = 12;
inline constexpr u32 kTrbEvaluateContext = 13;
inline constexpr u32 kTrbResetEndpoint = 14;
inline constexpr u32 kTrbStopEndpoint = 15;
inline constexpr u32 kTrbSetTrDequeuePointer = 16;
inline constexpr u32 kTrbNoOpCommand = 23;
inline constexpr u32 kTrbTransferEvent = 32;
inline constexpr u32 kTrbCommandCompletionEvent = 33;
inline constexpr u32 kTrbPortStatusChangeEvent = 34;

inline constexpr u32 kTrbCycle = 1u << 0;
inline constexpr u32 kTrbToggleCycle = 1u << 1;
inline constexpr u32 kTrbIsp = 1u << 2;
inline constexpr u32 kTrbChain = 1u << 4;
inline constexpr u32 kTrbIoc = 1u << 5;
inline constexpr u32 kTrbIdt = 1u << 6;
inline constexpr u32 kTrbBlockSetAddressRequest = 1u << 9;
inline constexpr u32 kTrbTypeShift = 10;
inline constexpr u32 kTrbTypeMask = 0x3Fu;
inline constexpr u32 kTrbDirection = 1u << 16;
inline constexpr u32 kTrbSlotShift = 24;

// Completion codes of the events the driver tells apart.
inline constexpr u32 kCompletionSuccess = 1;
inline constexpr u32 kCompletionStall = 6;
inline constexpr u32 kCompletionShortPacket = 13;
inline constexpr u32 kCompletionContextState = 19;

// The setup stage carries the eight byte setup packet as immediate data.
inline constexpr u32 kSetupPacketSize = 8;

constexpr u32 trb_type(u32 control) {
    return (control >> kTrbTypeShift) & kTrbTypeMask;
}

constexpr Trb make_noop_command() {
    return {0, 0, kTrbNoOpCommand << kTrbTypeShift};
}

constexpr Trb make_enable_slot() {
    return {0, 0, kTrbEnableSlot << kTrbTypeShift};
}

constexpr Trb make_disable_slot(u8 slot) {
    return {0, 0, (static_cast<u32>(slot) << kTrbSlotShift) | (kTrbDisableSlot << kTrbTypeShift)};
}

constexpr Trb make_address_device(u64 input_context, u8 slot, bool bsr) {
    return {input_context, 0,
            (static_cast<u32>(slot) << kTrbSlotShift) | (bsr ? kTrbBlockSetAddressRequest : 0u) |
                (kTrbAddressDevice << kTrbTypeShift)};
}

constexpr Trb make_configure_endpoint(u64 input_context, u8 slot) {
    return {input_context, 0,
            (static_cast<u32>(slot) << kTrbSlotShift) | (kTrbConfigureEndpoint << kTrbTypeShift)};
}

constexpr Trb make_evaluate_context(u64 input_context, u8 slot) {
    return {input_context, 0,
            (static_cast<u32>(slot) << kTrbSlotShift) |
                (kTrbEvaluateContext << kTrbTypeShift)};
}

constexpr Trb make_reset_endpoint(u8 slot, u8 endpoint) {
    return {0, 0,
            (static_cast<u32>(slot) << kTrbSlotShift) |
                (static_cast<u32>(endpoint) << 16) | (kTrbResetEndpoint << kTrbTypeShift)};
}

constexpr Trb make_stop_endpoint(u8 slot, u8 endpoint) {
    return {0, 0,
            (static_cast<u32>(slot) << kTrbSlotShift) |
                (static_cast<u32>(endpoint) << 16) | (kTrbStopEndpoint << kTrbTypeShift)};
}

constexpr Trb make_set_tr_dequeue_pointer(u64 dequeue, u8 slot, u8 endpoint) {
    return {dequeue, 0,
            (static_cast<u32>(slot) << kTrbSlotShift) |
                (static_cast<u32>(endpoint) << 16) |
                (kTrbSetTrDequeuePointer << kTrbTypeShift)};
}

constexpr Trb make_link(u64 next, bool toggle_cycle) {
    return {next, 0, (kTrbLink << kTrbTypeShift) | (toggle_cycle ? kTrbToggleCycle : 0u)};
}

constexpr Trb make_setup_stage(u8 request_type, u8 request, u16 value, u16 index, u16 length,
                               u32 transfer_type) {
    const u64 packet = static_cast<u64>(request_type) | (static_cast<u64>(request) << 8) |
                       (static_cast<u64>(value) << 16) | (static_cast<u64>(index) << 32) |
                       (static_cast<u64>(length) << 48);
    return {packet, kSetupPacketSize,
            (kTrbSetupStage << kTrbTypeShift) | kTrbIdt | ((transfer_type & 3u) << 16)};
}

constexpr Trb make_data_stage(u64 buffer, u16 length, bool in) {
    return {buffer, length, (kTrbDataStage << kTrbTypeShift) | (in ? kTrbDirection : 0u)};
}

constexpr Trb make_status_stage(bool in) {
    return {0, 0, (kTrbStatusStage << kTrbTypeShift) | kTrbIoc | (in ? kTrbDirection : 0u)};
}

constexpr Trb make_normal(u64 buffer, u16 length) {
    return {buffer, length, (kTrbNormal << kTrbTypeShift) | kTrbIoc};
}

// The number of scratchpad buffers in HCSPARAMS2. Bits 25:21 hold the high
// five bits of the count and bits 31:27 the low five.
constexpr u32 scratchpad_count(u32 hcsparams2) {
    return (((hcsparams2 >> 21) & 0x1Fu) << 5) | ((hcsparams2 >> 27) & 0x1Fu);
}

// The offset of the next extended capability, or 0 at the end of the list.
// The Next field names a dword offset from the current capability.
constexpr u32 next_extended_capability(u32 offset, u32 header) {
    const u32 next = (header >> 8) & 0xFFu;
    return next == 0 ? 0 : offset + (next << 2);
}

// Which of count buffers of stride bytes from first the buffer at address
// is: false when it is none of them.
inline bool report_buffer_index(u64 address, u64 first, u32 stride, u32 count, u32& index) {
    if (stride == 0 || address < first || (address - first) % stride != 0 ||
        (address - first) / stride >= count) {
        return false;
    }
    index = static_cast<u32>((address - first) / stride);
    return true;
}

// The producer side of a command or transfer ring. The last slot holds a Link
// TRB back to the start, so only the other slots carry work, and the producer
// cycle flips each time the Link TRB is written. A Link TRB written right
// after a TRB with the chain bit carries the chain bit too, as a Link TRB in
// the middle of a TD must.
class ProducerRing {
public:
    // base is where the host writes the ring; base_physical is the address
    // the controller reads it at, which the wrap link points to.
    void init(Trb* base, u32 trbs, u64 base_physical) {
        base_ = base;
        trbs_ = trbs;
        base_physical_ = base_physical;
        index_ = 0;
        cycle_ = true;
    }

    bool push(Trb trb) {
        if (trbs_ < 4) {
            return false;
        }
        write(base_[index_], with_cycle(trb));
        if (++index_ == trbs_ - 1) {
            Trb link = make_link(base_physical_, true);
            link.control |= trb.control & kTrbChain;
            write(base_[index_], with_cycle(link));
            index_ = 0;
            cycle_ = !cycle_;
        }
        return true;
    }

    u64 enqueue_index() const { return index_; }

    u32 trb_count() const { return trbs_; }

    u64 base_physical() const { return base_physical_; }

    // The address the controller reads the TRB at `index` at.
    u64 physical_of(u64 index) const { return base_physical_ + index * sizeof(Trb); }

    bool cycle() const { return cycle_; }

    // The data buffer of the TRB the controller reads at physical, as a
    // transfer event names it: false when that is no work TRB of the ring.
    bool buffer_of(u64 physical, u64& buffer) const {
        if (base_ == nullptr || physical < base_physical_ ||
            (physical - base_physical_) % sizeof(Trb) != 0) {
            return false;
        }
        const u64 index = (physical - base_physical_) / sizeof(Trb);
        if (index + 1 >= trbs_) {
            return false;
        }
        buffer = base_[index].parameter;
        return true;
    }

private:
    Trb with_cycle(Trb trb) const {
        trb.control = (trb.control & ~kTrbCycle) | (cycle_ ? kTrbCycle : 0u);
        return trb;
    }

    // The cycle bit publishes a TRB, so it is stored after the other fields
    // the controller reads.
    static void write(Trb& slot, const Trb& trb) {
        slot.parameter = trb.parameter;
        slot.status = trb.status;
        __atomic_signal_fence(__ATOMIC_SEQ_CST);
        slot.control = trb.control;
    }

    Trb* base_ = nullptr;
    u64 base_physical_ = 0;
    u32 trbs_ = 0;
    u32 index_ = 0;
    bool cycle_ = true;
};

// The consumer side of the event ring. The controller fills a slot and then
// sets its cycle bit to the value the consumer is waiting for; until then the
// slot is left alone.
class EventRing {
public:
    void init(const Trb* base, u32 trbs) {
        base_ = base;
        trbs_ = trbs;
        index_ = 0;
        cycle_ = true;
    }

    bool pop(Trb& out) {
        if (base_ == nullptr || trbs_ == 0) {
            return false;
        }
        const volatile Trb* slot = base_ + index_;
        const u32 control = slot->control;
        if ((control & kTrbCycle) != (cycle_ ? kTrbCycle : 0u)) {
            return false;
        }
        out.parameter = slot->parameter;
        out.status = slot->status;
        out.control = control;
        if (++index_ == trbs_) {
            index_ = 0;
            cycle_ = !cycle_;
        }
        return true;
    }

    u32 dequeue_index() const { return index_; }

private:
    const Trb* base_ = nullptr;
    u32 trbs_ = 0;
    u32 index_ = 0;
    bool cycle_ = true;
};

constexpr u32 event_type(const Trb& trb) {
    return trb_type(trb.control);
}

constexpr u32 completion_code(const Trb& trb) {
    return (trb.status >> 24) & 0xFFu;
}

constexpr u8 event_slot(const Trb& trb) {
    return static_cast<u8>((trb.control >> kTrbSlotShift) & 0xFFu);
}

constexpr u8 event_endpoint(const Trb& trb) {
    return static_cast<u8>((trb.control >> 16) & 0x1Fu);
}

constexpr u8 port_id(const Trb& trb) {
    return static_cast<u8>((trb.parameter >> 24) & 0xFFu);
}

struct BootHid {
    u8 configuration_value;
    u8 interface_number;
    u8 protocol;
    u8 endpoint_address;
    u16 max_packet;
    u8 interval;
};

inline constexpr u8 kDescriptorConfiguration = 2;
inline constexpr u8 kDescriptorInterface = 4;
inline constexpr u8 kDescriptorEndpoint = 5;

inline constexpr u8 kHidClass = 3;
inline constexpr u8 kBootSubclass = 1;
inline constexpr u8 kKeyboardProtocol = 1;
inline constexpr u8 kMouseProtocol = 2;

inline constexpr u8 kEndpointInterrupt = 3;
inline constexpr u8 kEndpointIn = 0x80;

inline constexpr u8 kStorageClass = 8;
inline constexpr u8 kHubClass = 9;

inline constexpr u8 kDescriptorHub = 0x29;
// A route string holds four bits per tier, so ports past this one cannot be
// told apart and are left alone.
inline constexpr u8 kMaxHubPorts = 15;

struct HubDescriptor {
    u8 ports = 0;
    u16 characteristics = 0;
    u8 power_on_2ms = 0;
};

// The fields of a USB 2.0 hub descriptor, at least the nine bytes the hub
// class requests, with the port count capped at kMaxHubPorts. A descriptor
// that names another type, a shorter length or no ports is refused.
constexpr bool parse_hub_descriptor(const u8* data, u32 length, HubDescriptor& out) {
    out = HubDescriptor{};
    if (data == nullptr || length < 9 || data[0] < 9 || data[1] != kDescriptorHub ||
        data[2] == 0) {
        return false;
    }
    out.ports = data[2] < kMaxHubPorts ? data[2] : kMaxHubPorts;
    out.characteristics = static_cast<u16>(data[3] | (data[4] << 8));
    out.power_on_2ms = data[5];
    return true;
}

struct HubPortStatus {
    bool connected = false;
    bool enabled = false;
    bool reset = false;
    bool powered = false;
    u8 speed = 0;
    bool connect_change = false;
    bool reset_change = false;
};

// Decodes the four bytes a hub's GET_STATUS port request returns, with the
// speed in xHCI ids: 2 low-speed, 3 high-speed, else 1 full-speed.
constexpr HubPortStatus decode_hub_port_status(const u8 data[4]) {
    const u16 status = static_cast<u16>(data[0] | (data[1] << 8));
    const u16 change = static_cast<u16>(data[2] | (data[3] << 8));
    HubPortStatus out{};
    out.connected = (status & (1u << 0)) != 0;
    out.enabled = (status & (1u << 1)) != 0;
    out.reset = (status & (1u << 4)) != 0;
    out.powered = (status & (1u << 8)) != 0;
    out.speed = static_cast<u8>((status & (1u << 9)) != 0
                                    ? 2
                                    : ((status & (1u << 10)) != 0 ? 3 : 1));
    out.connect_change = (change & (1u << 0)) != 0;
    out.reset_change = (change & (1u << 4)) != 0;
    return out;
}

struct ConfigSummary {
    u8 interfaces = 0;
    u8 boot_keyboards = 0;  // HID class 3, subclass 1, protocol 1
    u8 boot_mice = 0;       // HID class 3, subclass 1, protocol 2
    u8 other_hid = 0;
    u8 storage = 0;  // class 8
    u8 hubs = 0;     // class 9
};

// Counts the interface descriptors of the first configuration with alternate
// setting 0. A descriptor of length 0 or one that runs past `length` ends
// the walk.
constexpr ConfigSummary summarize_configuration(const u8* config, u32 length) {
    ConfigSummary summary{};
    if (config == nullptr) {
        return summary;
    }
    u32 offset = 0;
    while (offset < length) {
        const u8 descriptor_length = config[offset];
        if (descriptor_length < 2 || static_cast<u32>(descriptor_length) > length - offset) {
            break;
        }
        const u8 descriptor_type = config[offset + 1];
        if (descriptor_type == kDescriptorInterface && descriptor_length >= 9 &&
            config[offset + 3] == 0) {
            ++summary.interfaces;
            const u8 interface_class = config[offset + 5];
            if (interface_class == kHidClass) {
                const bool boot = config[offset + 6] == kBootSubclass;
                if (boot && config[offset + 7] == kKeyboardProtocol) {
                    ++summary.boot_keyboards;
                } else if (boot && config[offset + 7] == kMouseProtocol) {
                    ++summary.boot_mice;
                } else {
                    ++summary.other_hid;
                }
            } else if (interface_class == kStorageClass) {
                ++summary.storage;
            } else if (interface_class == kHubClass) {
                ++summary.hubs;
            }
        }
        offset += descriptor_length;
    }
    return summary;
}

constexpr const char* speed_name(u8 speed) {
    switch (speed) {
    case 1:
        return "full-speed";
    case 2:
        return "low-speed";
    case 3:
        return "high-speed";
    case 4:
        return "super-speed";
    case 5:
        return "super-speed-plus";
    default:
        return "unknown-speed";
    }
}

// Walks the length and type pairs of the first configuration's descriptor
// and reports every boot HID interface (class 3, subclass 1, protocol 1
// keyboard or 2 mouse, alternate setting 0) with its first interrupt IN
// endpoint, in descriptor order. A descriptor shorter than two bytes, of
// length 0 or one that reaches past the buffer ends the walk. Returns the
// number of entries written, at most `capacity`.
constexpr u32 find_boot_hids(const u8* config, u32 length, BootHid* out, u32 capacity) {
    if (config == nullptr || out == nullptr || capacity == 0) {
        return 0;
    }
    u32 found = 0;
    u32 offset = 0;
    u8 configuration_value = 0;
    u8 interface_number = 0;
    u8 protocol = 0;
    bool boot_interface = false;
    while (offset < length) {
        if (length - offset < 2u) {
            break;
        }
        const u8 descriptor_length = config[offset];
        const u8 descriptor_type = config[offset + 1];
        if (descriptor_length < 2 || static_cast<u32>(descriptor_length) > length - offset) {
            break;
        }
        if (descriptor_type == kDescriptorConfiguration && descriptor_length >= 9) {
            configuration_value = config[offset + 5];
        } else if (descriptor_type == kDescriptorInterface) {
            boot_interface = false;
            if (descriptor_length >= 9 && config[offset + 3] == 0 &&
                config[offset + 5] == kHidClass && config[offset + 6] == kBootSubclass &&
                (config[offset + 7] == kKeyboardProtocol ||
                 config[offset + 7] == kMouseProtocol)) {
                boot_interface = true;
                interface_number = config[offset + 2];
                protocol = config[offset + 7];
            }
        } else if (descriptor_type == kDescriptorEndpoint && boot_interface &&
                   descriptor_length >= 7 &&
                   (config[offset + 3] & kEndpointInterrupt) == kEndpointInterrupt &&
                   (config[offset + 2] & kEndpointIn) != 0) {
            if (found < capacity) {
                out[found].configuration_value = configuration_value;
                out[found].interface_number = interface_number;
                out[found].protocol = protocol;
                out[found].endpoint_address = config[offset + 2];
                out[found].max_packet =
                    static_cast<u16>(config[offset + 4] | (config[offset + 5] << 8));
                out[found].interval = config[offset + 6];
                ++found;
            }
            boot_interface = false;
        }
        offset += descriptor_length;
    }
    return found;
}

// Fixed-capacity FIFO of boot HID reports. When full, pushing a new report
// overwrites the oldest entry so the most recent input is kept.
class ReportQueue {
public:
    static constexpr u32 kCapacity = 16;
    static constexpr u32 kMaxReport = 8;

    constexpr void clear() {
        head_ = 0;
        count_ = 0;
    }

    constexpr bool push(const u8* report, u32 length) {
        if (report == nullptr || length == 0) {
            return false;
        }
        const u32 capped = length > kMaxReport ? kMaxReport : length;
        u32 slot = 0;
        if (count_ == kCapacity) {
            slot = head_;
            head_ = (head_ + 1) % kCapacity;
        } else {
            slot = (head_ + count_) % kCapacity;
            ++count_;
        }
        for (u32 i = 0; i < capped; ++i) {
            reports_[slot][i] = report[i];
        }
        for (u32 i = capped; i < kMaxReport; ++i) {
            reports_[slot][i] = 0;
        }
        lengths_[slot] = static_cast<u8>(capped);
        return true;
    }

    constexpr bool pop(u8* out, u32& length) {
        if (count_ == 0) {
            return false;
        }
        const u32 slot = head_;
        head_ = (head_ + 1) % kCapacity;
        --count_;
        const u32 n = lengths_[slot];
        if (out != nullptr) {
            for (u32 i = 0; i < n; ++i) {
                out[i] = reports_[slot][i];
            }
        }
        length = n;
        return true;
    }

    constexpr u32 size() const { return count_; }

private:
    u8 reports_[kCapacity][kMaxReport] = {};
    u8 lengths_[kCapacity] = {};
    u32 head_ = 0;
    u32 count_ = 0;
};

constexpr u8 clamp_interval(int value, int low, int high) {
    return static_cast<u8>(value < low ? low : (value > high ? high : value));
}

// The interval the endpoint context takes. Full and low speed name a period in
// frames, which becomes an exponent by taking its base two logarithm; high speed
// and above already name a power of two microframes.
constexpr u8 endpoint_interval(u8 speed_id, u8 binterval) {
    if (speed_id == 1 || speed_id == 2) {
        int exponent = 0;
        for (u32 value = binterval; value > 1u; value >>= 1) {
            ++exponent;
        }
        return clamp_interval(exponent + 3, 3, 10);
    }
    return clamp_interval(static_cast<int>(binterval) - 1, 0, 15);
}

constexpr u16 default_ep0_max_packet(u8 speed_id) {
    if (speed_id == 2) {
        return 8;
    }
    if (speed_id >= 4) {
        return 512;
    }
    return 64;
}

inline constexpr u16 kMaxInterruptTransferBytes = 64;

// The Normal TRB length queued on a boot HID interrupt IN endpoint: the
// endpoint's maximum packet size (bits 10:0 of wMaxPacketSize), capped at 64
// bytes.
constexpr u16 interrupt_transfer_length(u16 max_packet) {
    const u16 packet = max_packet & 0x7FFu;
    return packet < kMaxInterruptTransferBytes ? packet : kMaxInterruptTransferBytes;
}

}
