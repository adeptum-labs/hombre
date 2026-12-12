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

// Waiting on several sockets, and their signals and events.

#include "bsdsocket_internal.hpp"

namespace hombre::bsdsock {

namespace {

using net::sock::Handle;
namespace sock = net::sock;

constexpr u32 kSets = 3;  // read, write, exceptional
constexpr u32 kSetLongs = kMaxTable / 32;
constexpr u32 kMaxSeconds = 100000000;
constexpr u32 kReadable =
    sock::kCanRead | sock::kCanAccept | sock::kPeerClosed | sock::kHasError;
constexpr u32 kWritable = sock::kCanWrite | sock::kHasError;

// The three descriptor sets of a select, as bits in host order.
struct Sets {
    u32 bits[kSets][kSetLongs]{};

    bool has(u32 set, u32 fd) const { return (bits[set][fd / 32] & (1u << (fd % 32))) != 0; }
    void add(u32 set, u32 fd) { bits[set][fd / 32] |= 1u << (fd % 32); }
};

bool read_sets(Call& c, const u32* addr, u32 longs, Sets& out) {
    for (u32 set = 0; set < kSets; ++set) {
        for (u32 i = 0; addr[set] != 0 && i < longs; ++i) {
            if (!c.get_long(addr[set] + 4 * i, out.bits[set][i])) {
                return false;
            }
        }
    }
    return true;
}

bool write_sets(Call& c, const u32* addr, u32 longs, const Sets& sets) {
    for (u32 set = 0; set < kSets; ++set) {
        for (u32 i = 0; addr[set] != 0 && i < longs; ++i) {
            if (!c.put_long(addr[set] + 4 * i, sets.bits[set][i])) {
                return false;
            }
        }
    }
    return true;
}

// Marks in found what is ready of the sockets asked about, and collects them
// all in on. Returns the number of bits found, or -1 after EBADF for a bit
// that names no socket.
i32 look(Call& c, const Sets& asked, u32 nfds, Sets& found, WaitOn& on) {
    Handle handles[kMaxTable];
    u32 fds[kMaxTable];
    u32 ready[kMaxTable];
    u32 count = 0;
    for (u32 fd = 0; fd < nfds; ++fd) {
        if (!asked.has(0, fd) && !asked.has(1, fd) && !asked.has(2, fd)) {
            continue;
        }
        const Handle h = c.socket(static_cast<i32>(fd));
        if (h.generation == 0) {
            return -1;
        }
        handles[count] = h;
        fds[count++] = fd;
        on.add(h);
    }
    sock::readiness_of(handles, count, ready);
    i32 bits = 0;
    for (u32 i = 0; i < count; ++i) {
        const u32 fd = fds[i];
        if (asked.has(0, fd) && (ready[i] & kReadable) != 0) {
            found.add(0, fd);
            ++bits;
        }
        if (asked.has(1, fd) && (ready[i] & kWritable) != 0) {
            found.add(1, fd);
            ++bits;
        }
    }
    return bits;
}

}

void BsdNatives::WaitSelect(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::WaitSelect);
    if (!c.ok()) {
        return;
    }
    if (c.sd(0) < 0) {
        c.fail(bsd::kEINVAL);
        return;
    }
    const u32 table = c.opener().table_size;
    const u32 nfds = c.d(0) < table ? c.d(0) : table;
    const u32 longs = (nfds + 31) / 32;
    const u32 addr[kSets] = {c.a(0), c.a(1), c.a(2)};
    const u32 timeout = c.a(3);
    const u32 signals_at = c.d(1);

    Sets asked;
    if (!read_sets(c, addr, longs, asked)) {
        return;
    }
    u32 extra = 0;
    if (signals_at != 0 && !c.get_long(signals_at, extra)) {
        return;
    }
    u64 deadline = kForever;
    bool poll_only = false;
    if (timeout != 0) {
        u32 secs = 0;
        u32 micro = 0;
        if (!c.get_long(timeout, secs) || !c.get_long(timeout + 4, micro)) {
            return;
        }
        if (secs > kMaxSeconds || micro > 999999) {
            c.fail(bsd::kEINVAL);
            return;
        }
        poll_only = secs == 0 && micro == 0;
        deadline = c.exec().now_us() + u64{secs} * 1000000 + micro;
    }

    // Answers the call: the bits found, and the signals that came instead.
    const auto answer = [&](const Sets& found, u32 signals, u32 bits) {
        if (write_sets(c, addr, longs, found) &&
            (signals_at == 0 || c.put_long(signals_at, signals))) {
            c.result(bits);
        }
    };

    for (;;) {
        // SetSignal may run a patch that sleeps, so it comes before the look:
        // from the look to the sleep nothing else may run.
        const u32 pending = extra != 0 ? c.exec().set_signal(0, 0) & extra : 0;
        if (!c.alive()) {
            return;
        }
        Sets found;
        WaitOn on;
        const i32 bits = look(c, asked, nfds, found, on);
        if (bits < 0) {
            return;
        }
        // Signals that have come are reported and taken also when sockets
        // are ready, so that a busy socket does not hide them.
        if (bits > 0 || pending != 0) {
            if (pending != 0) {
                c.exec().set_signal(0, pending);
            }
            if (c.alive()) {
                answer(bits > 0 ? found : Sets{}, pending, static_cast<u32>(bits));
            }
            return;
        }
        if (poll_only) {
            answer(Sets{}, 0, 0);
            return;
        }
        u32 got = 0;
        switch (c.wait_on(on, deadline, extra, got)) {
        case Wait::Ready: break;
        case Wait::WouldBlock: answer(Sets{}, 0, 0); return;
        case Wait::Interrupted: c.fail(bsd::kEINTR); return;
        case Wait::Closed: c.fail(bsd::kEBADF); return;
        case Wait::Gone: return;
        }
    }
}

void BsdNatives::SetSocketSignals(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::SetSocketSignals, Result::None);
    if (!c.ok()) {
        return;
    }
    c.opener().break_mask = c.d(0);
    c.opener().sigio_mask = c.d(1);
    c.opener().sigurg_mask = c.d(2);
}

// The next socket with events of the caller's, taken in turn so that a busy
// one does not hide the others. -1, errno untouched, when none has any.
void BsdNatives::GetSocketEvents(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::GetSocketEvents);
    if (!c.ok()) {
        return;
    }
    Opener& o = c.opener();
    const u8 index = static_cast<u8>(&o - c.lib().openers_);
    for (u32 step = 0; step < o.table_size; ++step) {
        const u32 fd = (o.next_event_fd + step) % o.table_size;
        const Handle h = o.table[fd];
        if (h.generation == 0) {
            continue;
        }
        SocketState& s = c.state(h);
        if (s.event_opener != index || s.events == 0) {
            continue;
        }
        if (!c.put_long(c.a(0), s.events)) {
            return;
        }
        s.events = 0;
        o.next_event_fd = fd + 1;
        c.result(fd);
        return;
    }
    c.result(0xFFFFFFFF);
}

}
