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

#include "../../m68k_cpu.hpp"
#include "../../net/sockets.hpp"
#include "../../types.hpp"
#include "../exec/exec.hpp"
#include "bsdsocket_lvo.hpp"

// bsdsocket.library written in C++, with the interface of AmiTCP 4 and
// Roadshow's additions to it. Every OpenLibrary gets a base of its own: a
// small copy whose vectors jump to the library's, so that a patch on the
// library reaches all of them, with its own errno, signals and descriptors.
// Its functions run under exec's library lock, so what is here needs no lock
// of its own; only the socket core below takes one.

namespace hombre {

namespace bsdsock {

class Call;
struct BsdNatives;

inline constexpr u32 kVectors = 137;  // Open (LVO 6) to getnameinfo (LVO 822)
inline constexpr u32 kMaxOpeners = 64;
inline constexpr u32 kDefaultTable = 64;
inline constexpr u32 kMaxTable = 256;
inline constexpr u32 kScratchBytes = 1024;
inline constexpr u32 kMaxAddrinfoBlocks = 16;
inline constexpr u32 kMaxWaiters = 128;
inline constexpr u32 kRetiredBases = 16;
inline constexpr u32 kMaxReleased = 32;
inline constexpr u32 kBounceBytes = 65536;

// Where each answer lies in an opener's scratch area.
inline constexpr u32 kHostentAt = 0;
inline constexpr u32 kServentAt = 320;
inline constexpr u32 kProtoentAt = 400;
inline constexpr u32 kNetentAt = 448;
inline constexpr u32 kNtoaAt = 512;

inline constexpr u8 kNoOpener = 0xFF;
inline constexpr u64 kForever = ~u64{0};

// What the library remembers of a socket beside what the core does. All the
// descriptors of a socket share it.
struct SocketState {
    u16 generation = 0;
    i32 type = 0;
    i32 protocol = 0;
    bool non_blocking = false;
    bool async = false;
    bool oob_inline = false;
    u32 owner_task = 0;
    u8 async_opener = kNoOpener;
    u8 event_opener = kNoOpener;
    u32 event_mask = 0;
    u32 events = 0;
    u32 last_ready = 0;
    u32 receive_timeout_us = 0;
    u32 send_timeout_us = 0;
};

// One base a program has open. A free one has base 0.
struct Opener {
    u32 base = 0;
    u32 memory = 0;
    u32 generation = 1;
    u32 task = 0;
    u32 program = 0;
    i32 errno_value = 0;
    i32 h_errno_value = 0;
    u32 errno_ptr = 0;
    u32 errno_size = 4;
    u32 h_errno_ptr = 0;
    u32 break_mask = 0;
    u32 sigio_mask = 0;
    u32 sigurg_mask = 0;
    u32 sigevent_mask = 0;
    u32 address_mask = 0;  // signals for a change of address
    u32 table_size = kDefaultTable;
    net::sock::Handle table[kMaxTable]{};
    u32 log_mask = 0xFF;
    u32 log_facility = 0;
    u32 log_stat = 0;
    u32 log_tag_ptr = 0;
    bool can_share = false;
    u32 addrinfo[kMaxAddrinfoBlocks]{};
    u32 addrinfo_bytes[kMaxAddrinfoBlocks]{};
    u32 next_event_fd = 0;  // where GetSocketEvents looks next
    u32 next_service = 0;
    u32 next_protocol = 0;
    u32 next_network = 0;
};

// The sockets and the lookup a wait is for.
struct WaitOn {
    u64 sockets[2] = {0, 0};
    u32 lookups = 0;
    net::sock::Lookup lookup;  // given up if the waiting task is removed

    void add(net::sock::Handle h) {
        if (h.index < net::sock::kMaxSockets) {
            sockets[h.index / 64] |= u64{1} << (h.index % 64);
        }
    }
    void add(net::sock::Lookup l) {
        if (l.slot < net::sock::kMaxLookups) {
            lookups |= 1u << l.slot;
            lookup = l;
        }
    }
    bool meets(const net::sock::Changes& c) const {
        return (sockets[0] & c.sockets[0]) != 0 || (sockets[1] & c.sockets[1]) != 0 ||
               (lookups & c.lookups) != 0;
    }
};

struct Waiter {
    u32 task = 0;  // 0: free
    WaitOn on;
};

// A socket one program has put up for another to obtain.
struct Released {
    net::sock::Handle h;
    i32 id = 0;
    i32 type = 0;
    bool used = false;
    u8 owner = kNoOpener;  // the releasing opener, while it is open
    u32 order = 0;         // a later release has a higher one
};

}

class BsdSocket {
public:
    // Makes bsdsocket.library and adds it to exec's library list. exec must
    // be initialised and the socket core with it. False if exec runs out of
    // memory or native ids.
    // helper: makes the library itself, no library function
    bool init(m68k::Machine& m, Exec& exec);

    // helper: gives the base
    u32 base() const { return base_; }

    // Wakes the tasks whose sockets have moved and sends their signals. Under
    // exec's lock, from the host's poll.
    // helper: the host's poll
    void poll();

    // Closes every base the task opened and did not close.
    // helper: cleans up after a program
    void close_left_open(u32 task);

private:
    friend class bsdsock::Call;
    friend struct bsdsock::BsdNatives;

    static void task_ended(void* ctx, u32 task, bool self);
    static void program_ended(void* ctx, u32 program);

    bsdsock::Opener* opener_at(u32 base);
    u32 open_base();
    // retire keeps the base's memory, as the program may still call through it.
    void close_base(bsdsock::Opener& o, bool retire);
    bool close_descriptor(bsdsock::Opener& o, u32 fd);
    bsdsock::SocketState& state_of(net::sock::Handle h);
    void signal_socket_events(const net::sock::Changes& changes);

    bool write_strings();
    u32 errno_string(i32 code) const;
    u32 herrno_string(i32 code) const;
    u32 gai_string(i32 code) const;

    u8* bounce() { return bounce_; }

    static constexpr u32 kErrnoStrings = 80;
    static constexpr u32 kHerrnoStrings = 8;
    static constexpr u32 kGaiStrings = 16;

    m68k::Machine* m_ = nullptr;
    Exec* exec_ = nullptr;
    u32 base_ = 0;

    bsdsock::Opener openers_[bsdsock::kMaxOpeners]{};
    bsdsock::SocketState states_[net::sock::kMaxSockets]{};
    bsdsock::Waiter waiters_[bsdsock::kMaxWaiters]{};
    bool waiters_full_logged_ = false;
    u32 retired_[bsdsock::kRetiredBases]{};
    u32 retired_next_ = 0;
    bsdsock::Released released_[bsdsock::kMaxReleased]{};
    i32 next_unique_ = 65536;
    u32 releases_ = 0;
    u64 called_[3]{};  // a bit for each vector called since boot

    // Guest addresses of the texts the library hands out. The h_errno and
    // address-info codes are indexed from their lowest value.
    u32 errno_strings_[kErrnoStrings]{};
    u32 herrno_strings_[kHerrnoStrings]{};
    u32 gai_strings_[kGaiStrings]{};
    u32 unknown_string_ = 0;
    u32 release_string_ = 0;
    u32 id_string_ = 0;

    u8 bounce_[bsdsock::kBounceBytes]{};
};

}
