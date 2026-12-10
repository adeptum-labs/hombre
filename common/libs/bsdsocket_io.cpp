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

// Sending and receiving, over streams and datagrams, with and without an
// address or a scatter of buffers.

#include "bsdsocket_internal.hpp"

#include <cstring>

namespace hombre::bsdsock {

namespace {

using net::sock::Endpoint;
using net::sock::Handle;
namespace sock = net::sock;

constexpr u32 kMaxIovecs = 64;
constexpr u32 kMaxDatagramBytes = 65507;

bool named(const Handle& h) {
    return h.generation != 0;
}

u32 be32(const u8* p) {
    return (u32{p[0]} << 24) | (u32{p[1]} << 16) | (u32{p[2]} << 8) | p[3];
}

// What D0 answers when a wait ends the call rather than making it ready.
// True means the socket is ready and is to be looked at again.
bool wait_passed(Call& c, Wait w, u32 total) {
    switch (w) {
    case Wait::Ready: return true;
    case Wait::Interrupted:
        if (total != 0) { c.result(total); } else { c.fail(bsd::kEINTR); }
        return false;
    case Wait::WouldBlock:
        if (total != 0) { c.result(total); } else { c.fail(bsd::kEWOULDBLOCK); }
        return false;
    case Wait::Closed: c.fail(bsd::kEBADF); return false;
    case Wait::Gone: break;
    }
    return false;
}

// Waits for a datagram to arrive and looks the socket up again afterwards.
bool wait_readable(Call& c, i32 fd, bool dontwait, Handle& h) {
    if (dontwait || c.state(h).non_blocking) {
        c.fail(bsd::kEWOULDBLOCK);
        return false;
    }
    const u32 timeout = c.state(h).receive_timeout_us;
    const Wait w = c.wait_for(h, sock::kCanRead | sock::kHasError | sock::kPeerClosed,
                              c.deadline_after(timeout));
    if (!wait_passed(c, w, 0)) {
        return false;
    }
    h = c.socket(fd);
    return named(h);
}

// Sends len bytes of the caller's memory over a stream. What went is added
// to total, and D0 is answered here when the run stops short. True when it
// all went.
bool stream_send(Call& c, i32 fd, u32 addr, u32 len, u32& total, bool dontwait) {
    Handle h = c.socket(fd);
    if (!named(h)) {
        return false;
    }
    u32 done = 0;
    for (;;) {
        if (done == len) {
            return true;
        }
        const u8* const data = c.in_span(addr, len);
        if (data == nullptr) {
            if (total != 0) {
                c.result(total);
            }
            return false;
        }
        u32 sent = 0;
        const int error = sock::send(h, data + done, len - done, sent);
        done += sent;
        total += sent;
        if (done == len) {
            return true;
        }
        // The socket was full, so room in it is news again to a program that
        // asked for write events.
        c.state(h).last_ready &= ~sock::kCanWrite;
        if (error != 0 && error != bsd::kEWOULDBLOCK) {
            if (total != 0) { c.result(total); } else { c.fail(error); }
            return false;
        }
        if (error == 0 && sent != 0) {
            continue;
        }
        if (dontwait || c.state(h).non_blocking) {
            if (total != 0) { c.result(total); } else { c.fail(bsd::kEWOULDBLOCK); }
            return false;
        }
        const u32 timeout = c.state(h).send_timeout_us;
        const Wait w =
            c.wait_for(h, sock::kCanWrite | sock::kHasError, c.deadline_after(timeout));
        if (!wait_passed(c, w, total)) {
            return false;
        }
        h = c.socket(fd);
        if (!named(h)) {
            return false;
        }
    }
}

// Receives into len bytes of the caller's memory from a stream. What came is
// added to total, and D0 is answered here when the run stops short. True
// when the bytes asked for all came.
bool stream_receive(Call& c, i32 fd, u32 addr, u32 len, u32 flags, u32& total) {
    Handle h = c.socket(fd);
    if (!named(h)) {
        return false;
    }
    const bool peek = (flags & bsd::kMsgPeek) != 0;
    const bool waitall = (flags & bsd::kMsgWaitall) != 0;
    const bool dontwait = (flags & bsd::kMsgDontwait) != 0;
    u32 done = 0;
    for (;;) {
        if (done == len) {
            return true;
        }
        u8* const out = c.out_span(addr, len);
        if (out == nullptr) {
            return false;
        }
        u32 got = 0;
        const int error = sock::receive(h, out + done, len - done, peek, got);
        if (error == 0 && got == 0) {
            c.result(total);
            return false;
        }
        if (error == 0) {
            done += got;
            total += got;
            if (!waitall || peek) {
                c.result(total);
                return false;
            }
            continue;
        }
        if (error != bsd::kEWOULDBLOCK) {
            if (total != 0) { c.result(total); } else { c.fail(error); }
            return false;
        }
        if (dontwait || c.state(h).non_blocking) {
            if (total != 0) { c.result(total); } else { c.fail(bsd::kEWOULDBLOCK); }
            return false;
        }
        const u32 timeout = c.state(h).receive_timeout_us;
        const Wait w = c.wait_for(h, sock::kCanRead | sock::kHasError | sock::kPeerClosed,
                                  c.deadline_after(timeout));
        if (!wait_passed(c, w, total)) {
            return false;
        }
        h = c.socket(fd);
        if (!named(h)) {
            return false;
        }
    }
}

void send_datagram(Call& c, Handle h, u32 addr, u32 len, const Endpoint* to) {
    const u8* data = nullptr;
    if (len != 0) {
        data = c.in_span(addr, len);
        if (data == nullptr) {
            return;
        }
    }
    u32 sent = 0;
    const int error = sock::send_to(h, data, len, to, sent);
    if (error != 0) {
        c.fail(error);
        return;
    }
    c.result(sent);
}

// Receives one datagram into the caller's buffer, waiting as a blocking
// receive does. True when one came, with its length in D0.
bool datagram_into(Call& c, i32 fd, u32 len, u32 flags, bool from_wanted) {
    Handle h = c.socket(fd);
    if (!named(h)) {
        return false;
    }
    const bool peek = (flags & bsd::kMsgPeek) != 0;
    const bool dontwait = (flags & bsd::kMsgDontwait) != 0;
    for (;;) {
        Endpoint from;
        u8* const out = c.out_span(c.a(0), len);
        if (out == nullptr) {
            return false;
        }
        u32 got = 0;
        u32 whole = 0;
        const int error = sock::receive_from(h, out, len, peek, got, whole, from);
        if (error == 0) {
            if (from_wanted && !c.write_sockaddr(c.a(1), c.a(2), from)) {
                return false;
            }
            c.result(got);
            return true;
        }
        if (error != bsd::kEWOULDBLOCK) {
            c.fail(error);
            return false;
        }
        if (!wait_readable(c, fd, dontwait, h)) {
            return false;
        }
    }
}

struct IoVec {
    u32 base;
    u32 len;
};

// The header and vectors of a sendmsg or a recvmsg. A negative count or
// length is EINVAL, more vectors than one message may carry is EMSGSIZE.
bool read_message(Call& c, IoVec* vectors, u32& count, u32& name, u32& name_len) {
    const u8* const msg = c.in_span(c.a(0), bsd::msghdr::kSize);
    if (msg == nullptr) {
        return false;
    }
    name = be32(msg + bsd::msghdr::kName);
    name_len = be32(msg + bsd::msghdr::kNamelen);
    const u32 table = be32(msg + bsd::msghdr::kIov);
    count = be32(msg + bsd::msghdr::kIovlen);
    if (static_cast<i32>(count) < 0) {
        c.fail(bsd::kEINVAL);
        return false;
    }
    if (count > kMaxIovecs) {
        c.fail(bsd::kEMSGSIZE);
        return false;
    }
    if (count == 0) {
        return true;
    }
    const u8* const items = c.in_span(table, count * bsd::iovec::kSize);
    if (items == nullptr) {
        return false;
    }
    for (u32 i = 0; i < count; ++i) {
        const u8* const item = items + i * bsd::iovec::kSize;
        vectors[i].base = be32(item + bsd::iovec::kBase);
        vectors[i].len = be32(item + bsd::iovec::kLen);
        if (static_cast<i32>(vectors[i].len) < 0) {
            c.fail(bsd::kEINVAL);
            return false;
        }
    }
    return true;
}

}

void BsdNatives::sendto(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::sendto);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    const u32 flags = c.d(2);
    if ((flags & bsd::kMsgOob) != 0) {
        c.fail(bsd::kEOPNOTSUPP);
        return;
    }
    const i32 length = c.sd(1);
    if (length < 0) {
        c.fail(bsd::kEINVAL);
        return;
    }
    const u32 len = static_cast<u32>(length);
    if (sock::kind_of(h) == sock::Kind::Stream) {
        u32 total = 0;
        if (len == 0 ||
            stream_send(c, c.sd(0), c.a(0), len, total, (flags & bsd::kMsgDontwait) != 0)) {
            c.result(total);
        }
        return;
    }
    Endpoint to;
    const Endpoint* at = nullptr;
    if (c.a(1) != 0) {
        if (c.sd(3) < 0) {
            c.fail(bsd::kEINVAL);
            return;
        }
        if (!c.read_sockaddr(c.a(1), c.d(3), to)) {
            return;
        }
        at = &to;
    }
    send_datagram(c, h, c.a(0), len, at);
}

void BsdNatives::send(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::send);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    const u32 flags = c.d(2);
    if ((flags & bsd::kMsgOob) != 0) {
        c.fail(bsd::kEOPNOTSUPP);
        return;
    }
    const i32 length = c.sd(1);
    if (length < 0) {
        c.fail(bsd::kEINVAL);
        return;
    }
    const u32 len = static_cast<u32>(length);
    if (sock::kind_of(h) == sock::Kind::Datagram) {
        send_datagram(c, h, c.a(0), len, nullptr);
        return;
    }
    u32 total = 0;
    if (len == 0 ||
        stream_send(c, c.sd(0), c.a(0), len, total, (flags & bsd::kMsgDontwait) != 0)) {
        c.result(total);
    }
}

void BsdNatives::recvfrom(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::recvfrom);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    const u32 flags = c.d(2);
    if ((flags & bsd::kMsgOob) != 0) {
        c.fail(bsd::kEOPNOTSUPP);
        return;
    }
    const i32 length = c.sd(1);
    if (length < 0) {
        c.fail(bsd::kEINVAL);
        return;
    }
    const u32 len = static_cast<u32>(length);
    if (sock::kind_of(h) == sock::Kind::Datagram) {
        datagram_into(c, c.sd(0), len, flags, true);
        return;
    }
    u32 total = 0;
    if (len == 0 || stream_receive(c, c.sd(0), c.a(0), len, flags, total)) {
        c.result(total);
    }
}

void BsdNatives::recv(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::recv);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    const u32 flags = c.d(2);
    if ((flags & bsd::kMsgOob) != 0) {
        c.fail(bsd::kEOPNOTSUPP);
        return;
    }
    const i32 length = c.sd(1);
    if (length < 0) {
        c.fail(bsd::kEINVAL);
        return;
    }
    const u32 len = static_cast<u32>(length);
    if (sock::kind_of(h) == sock::Kind::Datagram) {
        datagram_into(c, c.sd(0), len, flags, false);
        return;
    }
    u32 total = 0;
    if (len == 0 || stream_receive(c, c.sd(0), c.a(0), len, flags, total)) {
        c.result(total);
    }
}

void BsdNatives::sendmsg(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::sendmsg);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    const u32 flags = c.d(1);
    if ((flags & bsd::kMsgOob) != 0) {
        c.fail(bsd::kEOPNOTSUPP);
        return;
    }
    IoVec vectors[kMaxIovecs]{};
    u32 count = 0;
    u32 name = 0;
    u32 name_len = 0;
    if (!read_message(c, vectors, count, name, name_len)) {
        return;
    }
    u32 total = 0;
    if (sock::kind_of(h) == sock::Kind::Datagram) {
        u8* const gathered = c.lib().bounce();
        for (u32 i = 0; i < count; ++i) {
            if (vectors[i].len > kMaxDatagramBytes - total) {
                c.fail(bsd::kEMSGSIZE);
                return;
            }
            if (vectors[i].len == 0) {
                continue;
            }
            const u8* const data = c.in_span(vectors[i].base, vectors[i].len);
            if (data == nullptr) {
                return;
            }
            std::memcpy(gathered + total, data, vectors[i].len);
            total += vectors[i].len;
        }
        Endpoint to;
        const Endpoint* at = nullptr;
        if (name != 0) {
            if (static_cast<i32>(name_len) < 0) {
                c.fail(bsd::kEINVAL);
                return;
            }
            if (!c.read_sockaddr(name, name_len, to)) {
                return;
            }
            at = &to;
        }
        u32 sent = 0;
        const int error = sock::send_to(h, gathered, total, at, sent);
        if (error != 0) {
            c.fail(error);
            return;
        }
        c.result(sent);
        return;
    }
    const bool dontwait = (flags & bsd::kMsgDontwait) != 0;
    for (u32 i = 0; i < count; ++i) {
        if (vectors[i].len == 0) {
            continue;
        }
        if (!stream_send(c, c.sd(0), vectors[i].base, vectors[i].len, total, dontwait)) {
            return;
        }
    }
    c.result(total);
}

void BsdNatives::recvmsg(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::recvmsg);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    const u32 flags = c.d(1);
    if ((flags & bsd::kMsgOob) != 0) {
        c.fail(bsd::kEOPNOTSUPP);
        return;
    }
    IoVec vectors[kMaxIovecs]{};
    u32 count = 0;
    u32 name = 0;
    u32 name_len = 0;
    if (!read_message(c, vectors, count, name, name_len)) {
        return;
    }
    if (!c.put_long(c.a(0) + bsd::msghdr::kControllen, 0) ||
        !c.put_long(c.a(0) + bsd::msghdr::kFlags, 0)) {
        return;
    }
    if (sock::kind_of(h) == sock::Kind::Datagram) {
        const bool peek = (flags & bsd::kMsgPeek) != 0;
        const bool dontwait = (flags & bsd::kMsgDontwait) != 0;
        Handle dh = h;
        Endpoint from;
        u32 got = 0;
        u32 whole = 0;
        for (;;) {
            const int error = sock::receive_from(dh, c.lib().bounce(), kBounceBytes, peek, got,
                                                 whole, from);
            if (error == 0) {
                break;
            }
            if (error != bsd::kEWOULDBLOCK) {
                c.fail(error);
                return;
            }
            if (!wait_readable(c, c.sd(0), dontwait, dh)) {
                return;
            }
        }
        u64 capacity = 0;
        for (u32 i = 0; i < count; ++i) {
            capacity += vectors[i].len;
        }
        u32 done = 0;
        for (u32 i = 0; i < count && done < got; ++i) {
            const u32 part = vectors[i].len < got - done ? vectors[i].len : got - done;
            if (part == 0) {
                continue;
            }
            u8* const out = c.out_span(vectors[i].base, part);
            if (out == nullptr) {
                return;
            }
            std::memcpy(out, c.lib().bounce() + done, part);
            done += part;
        }
        if (!c.write_sockaddr(name, c.a(0) + bsd::msghdr::kNamelen, from)) {
            return;
        }
        if (whole > capacity && !c.put_long(c.a(0) + bsd::msghdr::kFlags, bsd::kMsgTrunc)) {
            return;
        }
        c.result(done);
        return;
    }
    const bool peek = (flags & bsd::kMsgPeek) != 0;
    u32 total = 0;
    for (u32 i = 0; i < count; ++i) {
        if (vectors[i].len == 0) {
            continue;
        }
        if (!stream_receive(c, c.sd(0), vectors[i].base, vectors[i].len, flags, total)) {
            return;
        }
        if (peek) {
            break;
        }
    }
    c.result(total);
}

}
