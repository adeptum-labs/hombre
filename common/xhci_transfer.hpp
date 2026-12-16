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
#include "xhci_trb.hpp"

// The parts of an xHCI bulk transfer that need no hardware: the Normal TRBs
// of one TD, the slot and endpoint contexts a Configure Endpoint command
// reads, and the table the event ring fills with the outcome of each TD a
// caller waits for.

namespace hombre::xhci {

// No TRB may name data that crosses a 64 KiB boundary, and one TRB carries
// at most 64 KiB.
inline constexpr u64 kTrbBoundary = 0x10000;

// The most TRBs one bulk TD is built from here. 64 KiB pieces make this
// enough for 448 KiB however the buffer is placed.
inline constexpr u32 kMaxTdTrbs = 8;

// The TD Size field of a TRB, as xHCI 1.0 and later define it: the packets
// of the TD still to come after this TRB, at most 31, and 0 in the last TRB.
// `before` is the bytes of the TD in the TRBs ahead of this one.
constexpr u32 td_size(u32 before, u32 length, u32 td_length, u16 max_packet, bool last) {
    if (last || max_packet == 0) {
        return 0;
    }
    const u32 packets = (td_length + max_packet - 1) / max_packet;
    const u32 done = (before + length) / max_packet;
    const u32 remaining = packets > done ? packets - done : 0;
    return remaining < 31 ? remaining : 31;
}

// Builds the Normal TRBs of one bulk TD over the physically contiguous
// buffer at `buffer`, cut wherever it crosses a 64 KiB boundary. Every TRB
// but the last carries the chain bit; the last asks for an event. An IN
// transfer also asks for an event on a short packet, so a device that sends
// less than asked ends the TD where it stopped. Returns the number of TRBs,
// or 0 when more than `max` would be needed. A zero length gives one TRB.
constexpr u32 build_bulk_td(u64 buffer, u32 length, u16 max_packet, bool in, Trb* out,
                            u32 max) {
    if (out == nullptr || max == 0) {
        return 0;
    }
    u32 count = 0;
    u32 before = 0;
    u64 at = buffer;
    do {
        const u64 room = kTrbBoundary - (at & (kTrbBoundary - 1));
        const u32 left = length - before;
        const u32 piece = left < room ? left : static_cast<u32>(room);
        if (count == max) {
            return 0;
        }
        out[count++] = Trb{at, piece, 0};
        before += piece;
        at += piece;
    } while (before < length);
    before = 0;
    for (u32 i = 0; i < count; ++i) {
        const bool last = i + 1 == count;
        const u32 piece = out[i].status;
        out[i].status = piece | (td_size(before, piece, length, max_packet, last) << 17);
        out[i].control = (kTrbNormal << kTrbTypeShift) | (in ? kTrbIsp : 0u) |
                         (last ? kTrbIoc : kTrbChain);
        before += piece;
    }
    return count;
}

// The length a TRB of a TD carries.
constexpr u32 trb_length(const Trb& trb) {
    return trb.status & 0x1FFFFu;
}

// The bytes a TD moved, from the TRB the event named (its place in the TD)
// and the residue the event reported for that TRB.
constexpr u32 td_bytes_done(const Trb* td, u32 count, u32 offset, u32 residue) {
    u32 bytes = 0;
    for (u32 i = 0; i < count && i < offset; ++i) {
        bytes += trb_length(td[i]);
    }
    if (offset < count) {
        const u32 length = trb_length(td[offset]);
        bytes += residue < length ? length - residue : 0;
    }
    return bytes;
}

// Endpoint types of the endpoint context.
inline constexpr u8 kEndpointTypeBulkOut = 2;
inline constexpr u8 kEndpointTypeControl = 4;
inline constexpr u8 kEndpointTypeBulkIn = 6;
inline constexpr u8 kEndpointTypeInterruptIn = 7;

// The Device Context Index of an endpoint address: 2n for OUT endpoint n,
// 2n + 1 for IN endpoint n, and 1 for the default control endpoint.
constexpr u8 endpoint_dci(u8 address) {
    const u8 number = address & 0x0Fu;
    if (number == 0) {
        return 1;
    }
    return static_cast<u8>(2 * number + ((address & 0x80u) != 0 ? 1 : 0));
}

// The maximum packet size of a bulk endpoint: bits 10:0 of the descriptor's
// wMaxPacketSize, or what the speed requires when a device reports none.
constexpr u16 bulk_max_packet(u16 descriptor, u8 speed) {
    const u16 size = descriptor & 0x7FFu;
    if (size != 0) {
        return size;
    }
    if (speed >= 4) {
        return 1024;
    }
    return speed == 3 ? 512 : 64;
}

struct EndpointConfig {
    u8 type = 0;
    u16 max_packet = 0;
    u8 max_burst = 0;
    u8 interval = 0;
    u64 dequeue = 0;
    u16 average_trb = 0;
    u32 max_esit = 0;
};

// Fills the five dwords of an endpoint context: three errors allowed before
// the endpoint halts, the dequeue cycle state 1 for a fresh ring.
constexpr void fill_endpoint_context(u32* ep, const EndpointConfig& config) {
    ep[0] = (static_cast<u32>(config.interval) << 16) | ((config.max_esit >> 16) << 24);
    ep[1] = (3u << 1) | (static_cast<u32>(config.type) << 3) |
            (static_cast<u32>(config.max_burst) << 8) |
            (static_cast<u32>(config.max_packet) << 16);
    ep[2] = static_cast<u32>(config.dequeue & ~u64{0xF}) | 1u;
    ep[3] = static_cast<u32>(config.dequeue >> 32);
    ep[4] = static_cast<u32>(config.average_trb) | ((config.max_esit & 0xFFFFu) << 16);
}

// Where a device sits: the root port it hangs from, the route string of
// hub ports below that port, and the TT of the nearest high-speed hub for
// full- and low-speed devices behind one.
struct DeviceRoute {
    u32 route = 0;      // route string, 4 bits per tier below the root port
    u8 root_port = 0;   // 1-based root hub port
    u8 depth = 0;       // hubs between the root port and the device
    u8 tt_slot = 0;     // slot of the nearest high-speed hub, for LS/FS devices behind one
    u8 tt_port = 0;     // that hub's port leading to the device
};

// Whether two routes name the same device position.
constexpr bool route_same(const DeviceRoute& a, const DeviceRoute& b) {
    return a.root_port == b.root_port && a.depth == b.depth && a.route == b.route;
}

// Whether `route` names the device at `ancestor` or one below it.
constexpr bool route_under(const DeviceRoute& route, const DeviceRoute& ancestor) {
    if (route.root_port != ancestor.root_port || route.depth < ancestor.depth) {
        return false;
    }
    if (route.depth == ancestor.depth) {
        return route.route == ancestor.route;
    }
    if (ancestor.depth == 0) {
        return true;
    }
    const u32 bits = 4u * static_cast<u32>(ancestor.depth);
    const u32 mask = bits < 32u ? (u32{1} << bits) - 1u : ~u32{0};
    return (route.route & mask) == (ancestor.route & mask);
}

// The route of a device on `port` of `hub`. A high-speed hub is the TT for
// its children; a slower hub passes on the TT it inherited.
constexpr DeviceRoute route_below(const DeviceRoute& hub, u8 hub_slot, u8 hub_speed, u8 port) {
    DeviceRoute child{};
    child.root_port = hub.root_port;
    const u32 nibble = static_cast<u32>(port) < 15u ? static_cast<u32>(port) : 15u;
    const u32 shift = 4u * static_cast<u32>(hub.depth);
    child.route = (hub.route & ~(0xFu << shift)) | (nibble << shift);
    child.depth = static_cast<u8>(hub.depth + 1);
    if (hub_speed == 3) {
        child.tt_slot = hub_slot;
        child.tt_port = port;
    } else {
        child.tt_slot = hub.tt_slot;
        child.tt_port = hub.tt_port;
    }
    return child;
}

// Fills the first three dwords of a slot context: the route string, speed,
// last valid context index, root port, and for full- and low-speed devices
// behind a high-speed hub the TT fields. MTT stays clear.
constexpr void fill_slot_context(u32* slot, const DeviceRoute& route, u8 speed, u8 entries) {
    slot[0] = (route.route & 0xFFFFFu) | (static_cast<u32>(speed) << 20) |
              (static_cast<u32>(entries) << 27);
    slot[1] = (slot[1] & ~(0xFFu << 16)) | (static_cast<u32>(route.root_port) << 16);
    slot[2] &= ~0xFFFFu;
    if ((speed == 1 || speed == 2) && route.tt_slot != 0) {
        slot[2] |= static_cast<u32>(route.tt_slot) | (static_cast<u32>(route.tt_port) << 8);
    }
}

// Marks a slot context as a single-TT hub with `ports` downstream ports and
// the TT think time.
constexpr void fill_hub_fields(u32* slot, u8 ports, u8 think_time) {
    slot[0] |= 1u << 26;
    slot[1] = (slot[1] & ~(0xFFu << 24)) | (static_cast<u32>(ports) << 24);
    slot[2] = (slot[2] & ~(3u << 16)) | ((static_cast<u32>(think_time) & 3u) << 16);
}

// Where a context lies in an input context of `context_size` byte contexts:
// the input control context first, the slot context, then the endpoint
// contexts by their DCI.
constexpr u32 input_context_offset(u8 dci, u32 context_size) {
    return (static_cast<u32>(dci) + 1) * context_size;
}

// The outcome of one TD: the completion code, which of its TRBs the event
// named, and the residue left in that TRB. A short packet seen in the middle
// of a TD that went on to complete is reported as that short packet.
struct TransferCompletion {
    u32 code = 0;
    u32 offset = 0;
    u32 residue = 0;
};

// One entry per slot and Device Context Index. A submitter arms the entry
// of its endpoint with the TD it queued, under the controller's lock; the
// event processing, under the same lock, records the events of that TD;
// the submitter polls take() until the TD is over, with or without the lock.
// Events that name a TRB outside the armed TD, or reach an endpoint nobody
// waits on, are left for others: a stopped TD, or the second event some
// controllers send for the last TRB of a TD that ended short.
class CompletionTable {
public:
    static constexpr u32 kEndpoints = 32;

    struct Entry {
        u64 ring_base;
        u32 residue;
        u32 short_residue;
        u16 ring_trbs;
        u16 first;
        u16 count;
        u16 offset;
        u16 short_offset;
        u8 code;
        u8 state;
        bool finish_on_short;
    };

    static constexpr u64 bytes_for(u32 slots) {
        return static_cast<u64>(slots + 1) * kEndpoints * sizeof(Entry);
    }

    // entries holds bytes_for(slots) bytes.
    void init(Entry* entries, u32 slots) {
        entries_ = entries;
        slots_ = slots;
        if (entries_ != nullptr) {
            for (u64 i = 0; i < static_cast<u64>(slots + 1) * kEndpoints; ++i) {
                entries_[i] = Entry{};
            }
        }
    }

    // Waits for the TD of `count` TRBs that starts at index `first` of the
    // ring at `ring_base` with `ring_trbs` slots, the last one its Link TRB.
    // finish_on_short ends the TD at a short packet in any of its TRBs;
    // otherwise only the event of its last TRB or an error ends it.
    bool arm(u8 slot, u8 dci, u64 ring_base, u32 ring_trbs, u32 first, u32 count,
             bool finish_on_short) {
        Entry* entry = find(slot, dci);
        if (entry == nullptr || ring_trbs < 2 || count == 0 || count > ring_trbs - 1 ||
            first >= ring_trbs - 1) {
            return false;
        }
        entry->ring_base = ring_base;
        entry->ring_trbs = static_cast<u16>(ring_trbs);
        entry->first = static_cast<u16>(first);
        entry->count = static_cast<u16>(count);
        entry->finish_on_short = finish_on_short;
        entry->short_offset = kNone;
        entry->short_residue = 0;
        entry->code = 0;
        entry->offset = 0;
        entry->residue = 0;
        __atomic_store_n(&entry->state, kArmed, __ATOMIC_RELEASE);
        return true;
    }

    // Stops waiting: later events of the TD are ignored.
    void disarm(u8 slot, u8 dci) {
        Entry* entry = find(slot, dci);
        if (entry != nullptr) {
            __atomic_store_n(&entry->state, kIdle, __ATOMIC_RELEASE);
        }
    }

    // Records a Transfer Event. True when it belonged to an armed TD.
    bool record(const Trb& event) {
        Entry* entry = find(event_slot(event), event_endpoint(event));
        if (entry == nullptr || __atomic_load_n(&entry->state, __ATOMIC_ACQUIRE) != kArmed) {
            return false;
        }
        u32 offset = 0;
        if (!offset_in_td(*entry, event.parameter, offset)) {
            return false;
        }
        const u32 code = completion_code(event);
        const u32 residue = event.status & 0xFFFFFFu;
        const bool last = offset + 1 == entry->count;
        if (!last && code == kCompletionSuccess) {
            return true;
        }
        if (!last && code == kCompletionShortPacket && !entry->finish_on_short) {
            if (entry->short_offset == kNone) {
                entry->short_offset = static_cast<u16>(offset);
                entry->short_residue = residue;
            }
            return true;
        }
        if (code == kCompletionSuccess && entry->short_offset != kNone) {
            entry->code = kCompletionShortPacket;
            entry->offset = entry->short_offset;
            entry->residue = entry->short_residue;
        } else {
            entry->code = static_cast<u8>(code);
            entry->offset = static_cast<u16>(offset);
            entry->residue = residue;
        }
        __atomic_store_n(&entry->state, kDone, __ATOMIC_RELEASE);
        return true;
    }

    // True once the armed TD is over, with its outcome in `out`; the entry
    // is idle again afterwards.
    bool take(u8 slot, u8 dci, TransferCompletion& out) {
        Entry* entry = find(slot, dci);
        if (entry == nullptr || __atomic_load_n(&entry->state, __ATOMIC_ACQUIRE) != kDone) {
            return false;
        }
        out.code = entry->code;
        out.offset = entry->offset;
        out.residue = entry->residue;
        __atomic_store_n(&entry->state, kIdle, __ATOMIC_RELEASE);
        return true;
    }

private:
    static constexpr u8 kIdle = 0;
    static constexpr u8 kArmed = 1;
    static constexpr u8 kDone = 2;
    static constexpr u16 kNone = 0xFFFF;

    Entry* find(u8 slot, u8 dci) {
        if (entries_ == nullptr || slot == 0 || slot > slots_ || dci == 0 || dci >= kEndpoints) {
            return nullptr;
        }
        return entries_ + static_cast<u32>(slot) * kEndpoints + dci;
    }

    // The place in the armed TD of the TRB at `physical`, counting through
    // the wrap at the Link TRB.
    static bool offset_in_td(const Entry& entry, u64 physical, u32& offset) {
        if (physical < entry.ring_base || (physical - entry.ring_base) % sizeof(Trb) != 0) {
            return false;
        }
        const u64 index = (physical - entry.ring_base) / sizeof(Trb);
        const u32 usable = entry.ring_trbs - 1u;
        if (index >= usable) {
            return false;
        }
        offset = static_cast<u32>((index + usable - entry.first) % usable);
        return offset < entry.count;
    }

    Entry* entries_ = nullptr;
    u32 slots_ = 0;
};

}
