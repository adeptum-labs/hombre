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

// The socket calls: making, naming, connecting and closing sockets.

#include "bsdsocket_internal.hpp"

#include <cstring>

namespace hombre::bsdsock {

namespace {

using net::sock::Endpoint;
using net::sock::Handle;
namespace sock = net::sock;

// What getsockopt says the fixed buffers are, and the MSS of a connection.
constexpr u32 kStreamSendBuffer = 23360;
constexpr u32 kDatagramSendBuffer = 65507;
constexpr u32 kReceiveBuffer = 32768;
constexpr u32 kMaxSegment = 1460;

// The longest timeval setsockopt keeps, in seconds.
constexpr u32 kMaxTimeoutSeconds = 100000000;

bool named(const Handle& h) {
    return h.generation != 0;
}

void finish(Call& c, int error) {
    if (error != 0) {
        c.fail(error);
    } else {
        c.result(0);
    }
}

u32 clamped_backlog(i32 backlog) {
    if (backlog < 1) {
        return 1;
    }
    return backlog > static_cast<i32>(sock::kMaxBacklog) ? sock::kMaxBacklog
                                                         : static_cast<u32>(backlog);
}

// The LONG a program gave as an option's value.
bool option_long(Call& c, i32 len, u32& value) {
    if (len < 4) {
        c.fail(bsd::kEINVAL);
        return false;
    }
    return c.get_long(c.a(0), value);
}

// The two LONGs of a linger or a timeval.
bool option_pair(Call& c, i32 len, u32& first, u32& second) {
    if (len < 8) {
        c.fail(bsd::kEINVAL);
        return false;
    }
    return c.get_long(c.a(0), first) && c.get_long(c.a(0) + 4, second);
}

// The microseconds a timeval names, as long as a socket state holds them.
u32 timeout_us(u32 secs, u32 micro) {
    const u64 us = u64{secs} * 1000000 + micro;
    const u64 capped = us < u64{kMaxTimeoutSeconds} * 1000000 ? us
                                                               : u64{kMaxTimeoutSeconds} * 1000000;
    return capped > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<u32>(capped);
}

void put_be32(u8* out, u32 value) {
    out[0] = static_cast<u8>(value >> 24);
    out[1] = static_cast<u8>(value >> 16);
    out[2] = static_cast<u8>(value >> 8);
    out[3] = static_cast<u8>(value);
}

// What getsockopt answers for level and name; bytes is 4 or 8.
int option_value(Call& c, Handle h, u32 level, u32 name, u8* out, u32& bytes) {
    u32 first = 0;
    u32 second = 0;
    bytes = 4;
    int error = 0;
    if (level == bsd::kSolSocket) {
        switch (name) {
        case bsd::kSoDebug:
        case bsd::kSoDontroute:
        case bsd::kSoUseloopback:
        case bsd::kSoSndlowat:
        case bsd::kSoRcvlowat: break;
        case bsd::kSoReuseaddr:
        case bsd::kSoReuseport:
            error = sock::get_option(h, sock::Option::ReuseAddress, first);
            break;
        case bsd::kSoKeepalive:
            error = sock::get_option(h, sock::Option::KeepAlive, first);
            break;
        case bsd::kSoBroadcast:
            error = sock::get_option(h, sock::Option::Broadcast, first);
            break;
        case bsd::kSoOobinline: first = c.state(h).oob_inline ? 1 : 0; break;
        case bsd::kSoLinger:
            error = sock::get_option(h, sock::Option::Linger, first);
            if (error == 0) {
                error = sock::get_option(h, sock::Option::LingerSeconds, second);
            }
            bytes = 8;
            break;
        case bsd::kSoSndtimeo:
        case bsd::kSoRcvtimeo: {
            const SocketState& state = c.state(h);
            const u32 us =
                name == bsd::kSoSndtimeo ? state.send_timeout_us : state.receive_timeout_us;
            first = us / 1000000;
            second = us % 1000000;
            bytes = 8;
            break;
        }
        case bsd::kSoError: first = static_cast<u32>(sock::take_error(h)); break;
        case bsd::kSoType: first = static_cast<u32>(c.state(h).type); break;
        case bsd::kSoAcceptconn:
            first = (sock::readiness(h) & sock::kListening) != 0 ? 1 : 0;
            break;
        case bsd::kSoSndbuf:
            first = sock::kind_of(h) == sock::Kind::Stream ? kStreamSendBuffer
                                                           : kDatagramSendBuffer;
            break;
        case bsd::kSoRcvbuf: first = kReceiveBuffer; break;
        case bsd::kSoEventmask: first = c.state(h).event_mask; break;
        default: return bsd::kENOPROTOOPT;
        }
    } else if (level == bsd::kIpprotoTcp) {
        switch (name) {
        case bsd::kTcpNodelay:
            error = sock::get_option(h, sock::Option::NoDelay, first);
            break;
        case bsd::kTcpMaxseg: first = kMaxSegment; break;
        default: return bsd::kENOPROTOOPT;
        }
    } else if (level == bsd::kIpprotoIp) {
        switch (name) {
        case bsd::kIpTos:
            error = sock::get_option(h, sock::Option::TypeOfService, first);
            break;
        case bsd::kIpTtl:
            error = sock::get_option(h, sock::Option::TimeToLive, first);
            break;
        default: return bsd::kENOPROTOOPT;
        }
    } else {
        return bsd::kENOPROTOOPT;
    }
    if (error != 0) {
        return error;
    }
    put_be32(out, first);
    if (bytes == 8) {
        put_be32(out + 4, second);
    }
    return 0;
}

}

void BsdNatives::socket(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::socket);
    if (!c.ok()) {
        return;
    }
    if (c.d(0) != bsd::kAfInet) {
        c.fail(bsd::kEAFNOSUPPORT);
        return;
    }
    const u32 type = c.d(1);
    const u32 protocol = c.d(2);
    sock::Kind kind = sock::Kind::Stream;
    u32 chosen = 0;
    if (type == bsd::kSockStream && (protocol == 0 || protocol == bsd::kIpprotoTcp)) {
        kind = sock::Kind::Stream;
        chosen = bsd::kIpprotoTcp;
    } else if (type == bsd::kSockDgram && (protocol == 0 || protocol == bsd::kIpprotoUdp)) {
        kind = sock::Kind::Datagram;
        chosen = bsd::kIpprotoUdp;
    } else if (type == bsd::kSockStream || type == bsd::kSockDgram) {
        c.fail(bsd::kEPROTONOSUPPORT);
        return;
    } else {
        c.fail(bsd::kESOCKTNOSUPPORT);
        return;
    }
    Handle h;
    const int error = sock::open(kind, h);
    if (error != 0) {
        c.fail(error);
        return;
    }
    const i32 fd = c.add_descriptor(h);
    if (fd < 0) {
        sock::release(h);
        return;
    }
    SocketState& state = c.state(h);
    state = SocketState{};
    state.generation = h.generation;
    state.type = static_cast<i32>(type);
    state.protocol = static_cast<i32>(chosen);
    c.result(static_cast<u32>(fd));
}

void BsdNatives::bind(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::bind);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    if (c.sd(1) < 0) {
        c.fail(bsd::kEINVAL);
        return;
    }
    Endpoint at;
    if (!c.read_sockaddr(c.a(0), c.d(1), at)) {
        return;
    }
    finish(c, sock::bind(h, at));
}

void BsdNatives::listen(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::listen);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    if (sock::kind_of(h) != sock::Kind::Stream) {
        c.fail(bsd::kEOPNOTSUPP);
        return;
    }
    finish(c, sock::listen(h, clamped_backlog(c.sd(1))));
}

void BsdNatives::accept(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::accept);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    if ((sock::readiness(h) & sock::kListening) == 0) {
        c.fail(bsd::kEINVAL);
        return;
    }
    Handle made;
    Endpoint peer;
    for (;;) {
        const int error = sock::accept(h, made, peer);
        if (error == 0) {
            break;
        }
        if (error != bsd::kEWOULDBLOCK) {
            c.fail(error);
            return;
        }
        if (c.state(h).non_blocking) {
            c.fail(bsd::kEWOULDBLOCK);
            return;
        }
        const Wait w = c.wait_for(h, sock::kCanAccept | sock::kHasError, kForever);
        if (w == Wait::Gone) {
            return;
        }
        if (w != Wait::Ready) {
            c.fail(w == Wait::Interrupted ? bsd::kEINTR
                   : w == Wait::Closed    ? bsd::kEBADF
                                          : bsd::kEWOULDBLOCK);
            return;
        }
    }
    const i32 fd = c.add_descriptor(made);
    if (fd < 0) {
        sock::release(made);
        return;
    }
    const SocketState flags = c.state(h);
    SocketState& state = c.state(made);
    state = flags;
    state.generation = made.generation;
    state.non_blocking = false;
    state.events = 0;
    if (!c.write_sockaddr(c.a(0), c.a(1), peer)) {
        c.close_descriptor(fd);
        return;
    }
    c.result(static_cast<u32>(fd));
}

void BsdNatives::connect(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::connect);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    if (c.sd(1) < 0) {
        c.fail(bsd::kEINVAL);
        return;
    }
    Endpoint to;
    if (!c.read_sockaddr(c.a(0), c.d(1), to)) {
        return;
    }
    const int error = sock::connect(h, to);
    if (error == 0) {
        c.result(0);
        return;
    }
    if (error != bsd::kEINPROGRESS) {
        c.fail(error);
        return;
    }
    if (c.state(h).non_blocking) {
        c.fail(bsd::kEINPROGRESS);
        return;
    }
    const u32 timeout = c.state(h).send_timeout_us;
    const Wait w = c.wait_for(h, sock::kConnected | sock::kHasError, c.deadline_after(timeout));
    switch (w) {
    case Wait::Ready: {
        const int pending = sock::take_error(h);
        if (pending != 0) {
            c.fail(pending);
            return;
        }
        c.result(0);
        return;
    }
    case Wait::Interrupted: c.fail(bsd::kEINTR); return;
    case Wait::Closed: c.fail(bsd::kEBADF); return;
    case Wait::WouldBlock: c.fail(bsd::kETIMEDOUT); return;
    case Wait::Gone: return;
    }
}

void BsdNatives::shutdown(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::shutdown);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    const i32 how = c.sd(1);
    if (how < 0 || how > 2) {
        c.fail(bsd::kEINVAL);
        return;
    }
    finish(c, sock::shutdown(h, static_cast<u32>(how)));
}

void BsdNatives::CloseSocket(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::CloseSocket);
    if (!c.ok()) {
        return;
    }
    if (c.close_descriptor(c.sd(0))) {
        c.result(0);
    }
}

void BsdNatives::Dup2Socket(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::Dup2Socket);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    const i32 target = c.sd(1);
    if (target == c.sd(0)) {
        c.result(static_cast<u32>(target));
        return;
    }
    if (target == -1) {
        sock::retain(h);
        const i32 fd = c.add_descriptor(h);
        if (fd < 0) {
            sock::release(h);
            return;
        }
        c.result(static_cast<u32>(fd));
        return;
    }
    if (target < 0 || static_cast<u32>(target) >= c.opener().table_size) {
        c.fail(bsd::kEBADF);
        return;
    }
    sock::retain(h);
    if (!c.place_descriptor(target, h)) {
        sock::release(h);
        return;
    }
    c.result(static_cast<u32>(target));
}

void BsdNatives::getsockname(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getsockname);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    Endpoint local;
    const int error = sock::local_endpoint(h, local);
    if (error != 0) {
        c.fail(error);
        return;
    }
    if (!c.write_sockaddr(c.a(0), c.a(1), local)) {
        return;
    }
    c.result(0);
}

void BsdNatives::getpeername(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getpeername);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    Endpoint peer;
    const int error = sock::peer_endpoint(h, peer);
    if (error != 0) {
        c.fail(error);
        return;
    }
    if (!c.write_sockaddr(c.a(0), c.a(1), peer)) {
        return;
    }
    c.result(0);
}

void BsdNatives::setsockopt(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::setsockopt);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    const u32 level = c.d(1);
    const u32 name = c.d(2);
    const i32 len = c.sd(3);
    u32 first = 0;
    u32 second = 0;
    if (level == bsd::kSolSocket) {
        switch (name) {
        case bsd::kSoReuseaddr:
        case bsd::kSoReuseport:
            if (!option_long(c, len, first)) {
                return;
            }
            finish(c, sock::set_option(h, sock::Option::ReuseAddress, first != 0));
            return;
        case bsd::kSoKeepalive:
            if (!option_long(c, len, first)) {
                return;
            }
            finish(c, sock::set_option(h, sock::Option::KeepAlive, first != 0));
            return;
        case bsd::kSoBroadcast:
            if (!option_long(c, len, first)) {
                return;
            }
            finish(c, sock::set_option(h, sock::Option::Broadcast, first != 0));
            return;
        case bsd::kSoOobinline:
            if (!option_long(c, len, first)) {
                return;
            }
            c.state(h).oob_inline = first != 0;
            c.result(0);
            return;
        case bsd::kSoDebug:
        case bsd::kSoDontroute:
        case bsd::kSoUseloopback:
        case bsd::kSoSndlowat:
        case bsd::kSoRcvlowat:
        case bsd::kSoSndbuf:
        case bsd::kSoRcvbuf:
            if (!option_long(c, len, first)) {
                return;
            }
            c.result(0);
            return;
        case bsd::kSoLinger: {
            if (!option_pair(c, len, first, second)) {
                return;
            }
            int error = sock::set_option(h, sock::Option::Linger, first != 0);
            if (error == 0) {
                error = sock::set_option(h, sock::Option::LingerSeconds, second);
            }
            finish(c, error);
            return;
        }
        case bsd::kSoSndtimeo:
        case bsd::kSoRcvtimeo: {
            if (!option_pair(c, len, first, second)) {
                return;
            }
            const i32 secs = static_cast<i32>(first);
            if (secs < 0 || second > 999999) {
                c.fail(bsd::kEINVAL);
                return;
            }
            const u32 us = timeout_us(static_cast<u32>(secs), second);
            SocketState& state = c.state(h);
            if (name == bsd::kSoSndtimeo) {
                state.send_timeout_us = us;
            } else {
                state.receive_timeout_us = us;
            }
            c.result(0);
            return;
        }
        case bsd::kSoEventmask: {
            if (!option_long(c, len, first)) {
                return;
            }
            SocketState& state = c.state(h);
            state.event_mask = first & 0x7F;
            state.event_opener = static_cast<u8>(&c.opener() - c.lib().openers_);
            state.events = 0;
            c.result(0);
            return;
        }
        case bsd::kSoError:
        case bsd::kSoType:
        case bsd::kSoAcceptconn: c.fail(bsd::kENOPROTOOPT); return;
        default: c.fail(bsd::kENOPROTOOPT); return;
        }
    }
    if (level == bsd::kIpprotoTcp) {
        switch (name) {
        case bsd::kTcpNodelay:
            if (!option_long(c, len, first)) {
                return;
            }
            finish(c, sock::set_option(h, sock::Option::NoDelay, first != 0));
            return;
        case bsd::kTcpMaxseg:
            if (!option_long(c, len, first)) {
                return;
            }
            c.result(0);
            return;
        default: c.fail(bsd::kENOPROTOOPT); return;
        }
    }
    if (level == bsd::kIpprotoIp) {
        switch (name) {
        case bsd::kIpTos:
        case bsd::kIpTtl:
            if (!option_long(c, len, first)) {
                return;
            }
            if (first > 255) {
                c.fail(bsd::kEINVAL);
                return;
            }
            finish(c, sock::set_option(h, name == bsd::kIpTos ? sock::Option::TypeOfService
                                                              : sock::Option::TimeToLive,
                                       first));
            return;
        default: c.fail(bsd::kENOPROTOOPT); return;
        }
    }
    c.fail(bsd::kENOPROTOOPT);
}

void BsdNatives::getsockopt(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getsockopt);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    u32 room = 0;
    if (!c.get_long(c.a(1), room)) {
        return;
    }
    const i32 capacity = static_cast<i32>(room);
    if (capacity < 0) {
        c.fail(bsd::kEINVAL);
        return;
    }
    u8 value[8] = {};
    u32 bytes = 0;
    const int error = option_value(c, h, c.d(1), c.d(2), value, bytes);
    if (error != 0) {
        c.fail(error);
        return;
    }
    const u32 count =
        static_cast<u32>(capacity) < bytes ? static_cast<u32>(capacity) : bytes;
    u8* const out = c.out_span(c.a(0), count);
    if (out == nullptr) {
        return;
    }
    if (count != 0) {
        std::memcpy(out, value, count);
    }
    if (!c.put_long(c.a(1), bytes)) {
        return;
    }
    c.result(0);
}

void BsdNatives::IoctlSocket(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::IoctlSocket);
    if (!c.ok()) {
        return;
    }
    const Handle h = c.socket(c.sd(0));
    if (!named(h)) {
        return;
    }
    u32 value = 0;
    switch (c.d(1)) {
    case bsd::kFionbio:
        if (!c.get_long(c.a(0), value)) {
            return;
        }
        c.state(h).non_blocking = value != 0;
        break;
    case bsd::kFioasync:
        if (!c.get_long(c.a(0), value)) {
            return;
        }
        c.state(h).async = value != 0;
        if (value != 0) {
            c.state(h).async_opener = static_cast<u8>(&c.opener() - c.lib().openers_);
        }
        break;
    case bsd::kFionread:
        if (!c.put_long(c.a(0), sock::readable_bytes(h))) {
            return;
        }
        break;
    case bsd::kSiocatmark:
        if (!c.put_long(c.a(0), 0)) {
            return;
        }
        break;
    case bsd::kFiosetown:
    case bsd::kSiocspgrp:
        if (!c.get_long(c.a(0), value)) {
            return;
        }
        c.state(h).owner_task = value;
        break;
    case bsd::kFiogetown:
    case bsd::kSiocgpgrp:
        if (!c.put_long(c.a(0), c.state(h).owner_task)) {
            return;
        }
        break;
    default: c.fail(bsd::kEINVAL); return;
    }
    c.result(0);
}

}
