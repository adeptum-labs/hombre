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

// Passing a socket from one program to another: a release leaves the socket
// with an id, and any base of the library obtains it again by that id.

#include "bsdsocket_internal.hpp"

namespace hombre::bsdsock {

namespace {

using net::sock::Handle;

// A program names ids of its own up to 65535; the rest come from the library.
constexpr i32 kHighestProgramId = 0xFFFF;
constexpr i32 kFirstLibraryId = 0x10000;
constexpr i32 kLastLibraryId = 0x7FFFFFFF;

// A place on the list: a free one, or else that of the oldest socket whose
// releasing program has gone, which is closed. Null when every entry still
// has its program.
Released* make_room(Released* entries) {
    Released* abandoned = nullptr;
    for (u32 i = 0; i < kMaxReleased; ++i) {
        Released& r = entries[i];
        if (!r.used) {
            return &r;
        }
        if (r.owner == kNoOpener && (abandoned == nullptr || r.order < abandoned->order)) {
            abandoned = &r;
        }
    }
    if (abandoned != nullptr) {
        net::sock::release(abandoned->h);
        *abandoned = Released{};
    }
    return abandoned;
}

// Puts the descriptor in d0 on the list under the id in d1 and answers that
// id; a copy leaves the descriptor in place and keeps one more reference.
i32 release_socket(Call& c, Released* entries, i32& next, u8 owner, u32 order, bool copy) {
    const i32 fd = c.sd(0);
    const Handle h = c.socket(fd);
    if (h.generation == 0) {
        return -1;
    }
    i32 id = c.sd(1);
    if (id == -1) {
        id = next;
        next = next >= kLastLibraryId ? kFirstLibraryId : next + 1;
    } else if (id < 0 || id > kHighestProgramId) {
        c.fail(bsd::kEINVAL);
        return -1;
    }
    Released* const entry = make_room(entries);
    if (entry == nullptr) {
        c.fail(bsd::kENOBUFS);
        return -1;
    }
    if (copy) {
        net::sock::retain(h);
    } else {
        // The entry holds the reference now, so the descriptor goes without one.
        c.opener().table[static_cast<u32>(fd)] = Handle{};
    }
    *entry = Released{h, id, c.state(h).type, true, owner, order};
    return id;
}

}

void BsdNatives::ReleaseSocket(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::ReleaseSocket);
    if (!c.ok()) {
        return;
    }
    const i32 id = release_socket(c, c.lib().released_, c.lib().next_unique_,
                                  static_cast<u8>(&c.opener() - c.lib().openers_),
                                  ++c.lib().releases_, false);
    if (id >= 0) {
        c.result(static_cast<u32>(id));
    }
}

void BsdNatives::ReleaseCopyOfSocket(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::ReleaseCopyOfSocket);
    if (!c.ok()) {
        return;
    }
    const i32 id = release_socket(c, c.lib().released_, c.lib().next_unique_,
                                  static_cast<u8>(&c.opener() - c.lib().openers_),
                                  ++c.lib().releases_, true);
    if (id >= 0) {
        c.result(static_cast<u32>(id));
    }
}

void BsdNatives::ObtainSocket(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::ObtainSocket);
    if (!c.ok()) {
        return;
    }
    if (c.d(1) != bsd::kAfInet) {
        c.fail(bsd::kEPROTONOSUPPORT);
        return;
    }
    const i32 id = c.sd(0);
    const i32 type = c.sd(2);
    Released* entry = nullptr;
    for (Released& r : c.lib().released_) {
        if (r.used && r.id == id && r.type == type) {
            entry = &r;
            break;
        }
    }
    if (entry == nullptr) {
        c.fail(bsd::kEBADF);
        return;
    }
    // The descriptor takes the entry's reference over; a refusal leaves the
    // entry as it was.
    const i32 fd = c.add_descriptor(entry->h);
    if (fd < 0) {
        return;
    }
    *entry = Released{};
    c.result(static_cast<u32>(fd));
}

}
