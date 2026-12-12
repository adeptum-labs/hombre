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

#include "../../hardware/address_map.hpp"
#include "../../net/bsd_abi.hpp"
#include "bsdsocket.hpp"

// What the parts of bsdsocket.library share. Every pointer a program gives is
// checked here, and a bad one gives EFAULT instead of a bus error.

namespace hombre::bsdsock {

// The Library node at a base, rounded up; the scratch area follows it.
inline constexpr u32 kNodeBytes = 36;

// Whether [addr, addr + len) is all RAM, clear of the hardware registers.
inline bool guest_span_ok(u32 addr, u32 len, u32 ram_size) {
    if (len == 0) {
        return true;
    }
    const u64 end = u64{addr} + len;
    return end <= ram_size && (end <= kHardwareStart || addr >= kHardwareEnd);
}

// What D0 holds when a call cannot be made: -1, a null pointer, or nothing.
enum class Result : u8 { Long, Pointer, None };

// How a wait ended. Closed: the socket or the base went away. Gone: the task
// must leave, and the native returns without writing anything more.
enum class Wait : u8 { Ready, WouldBlock, Interrupted, Closed, Gone };

// One call of a library function: its registers as they came in, its opener,
// and the checked ways to the caller's memory.
class Call {
public:
    // Finds the opener of A6. Where A6 is no open base, ok() is false, D0 is
    // already set and the native returns at once.
    Call(BsdSocket& lib, m68k::Machine& m, u32 lvo, Result kind = Result::Long);
    // Tells the translator of the memory out_span gave.
    ~Call();
    Call(const Call&) = delete;
    Call& operator=(const Call&) = delete;

    bool ok() const { return opener_ != nullptr; }
    // False once the base was closed while the call slept.
    bool alive() const { return opener_ != nullptr && opener_->generation == generation_; }
    Opener& opener() { return *opener_; }
    BsdSocket& lib() { return lib_; }
    Exec& exec() { return *lib_.exec_; }
    m68k::Machine& machine() { return m_; }
    u32 d(u32 n) const { return d_[n]; }
    u32 a(u32 n) const { return a_[n]; }
    i32 sd(u32 n) const { return static_cast<i32>(d_[n]); }

    void result(u32 value);
    void fail(i32 err);       // errno, D0 = -1
    void fail_null(i32 err);  // errno, D0 = 0
    void set_errno(i32 err);  // errno only
    void set_h_errno(i32 value);

    // The caller's bytes, or null after fail(EFAULT).
    u8* in_span(u32 addr, u32 len);
    // The same for bytes the call writes.
    u8* out_span(u32 addr, u32 len);
    bool get_long(u32 addr, u32& value);  // false after fail(EFAULT)
    bool put_long(u32 addr, u32 value);   // false after fail(EFAULT)
    // Copies a string in. 0, EFAULT or ENAMETOOLONG; sets nothing.
    int get_string(u32 addr, char* out, u32 capacity);
    // A sockaddr_in of len bytes. errno is set when false.
    bool read_sockaddr(u32 addr, u32 len, net::sock::Endpoint& out);
    // Writes ep at addr, cut to the length at len_addr, and stores the whole
    // length there. With addr 0 nothing is written. errno is set when false.
    bool write_sockaddr(u32 addr, u32 len_addr, const net::sock::Endpoint& ep);

    // The socket of descriptor fd, or an invalid handle after fail(EBADF).
    net::sock::Handle socket(i32 fd);
    // The lowest free descriptor for h, whose reference it takes over; -1
    // after fail(EMFILE), the reference still the caller's.
    i32 add_descriptor(net::sock::Handle h);
    // h at fd, closing what was there, for Dup2Socket. Takes the reference
    // over when true; false after fail(EBADF).
    bool place_descriptor(i32 fd, net::sock::Handle h);
    bool close_descriptor(i32 fd);  // false after fail(EBADF)
    SocketState& state(net::sock::Handle h) { return lib_.state_of(h); }

    // When a wait of us microseconds ends; kForever for 0.
    u64 deadline_after(u32 us) const;
    // Sleeps until the socket shows one of ready_bits, the deadline passes or
    // the program's break signal arrives.
    Wait wait_for(net::sock::Handle h, u32 ready_bits, u64 deadline_us);
    // One sleep until something of on moves or one of extra_signals arrives,
    // which got_signals then holds. Ready means: look again. A lookup waited
    // for is given up when the answer is Closed or Gone; after any other end
    // it is still the caller's. Only after Ready, Interrupted or WouldBlock
    // may the caller touch its opener again.
    Wait wait_on(const WaitOn& on, u64 deadline_us, u32 extra_signals, u32& got_signals);
    // The guest address of the opener's scratch area, kScratchBytes long;
    // 0 once the base is closed.
    u32 scratch() const { return alive() ? opener_->base + kNodeBytes : 0; }

private:
    static constexpr u32 kMaxWritten = 20;
    struct Written {
        u32 at;
        u32 len;
    };

    bool span_ok(u32 addr, u32 len, u32& at) const;

    BsdSocket& lib_;
    m68k::Machine& m_;
    Opener* opener_ = nullptr;
    u32 generation_ = 0;
    u32 d_[8];
    u32 a_[8];
    Written written_[kMaxWritten];
    u32 written_count_ = 0;
};

inline BsdSocket& lib_of(void* ctx) {
    return *static_cast<BsdSocket*>(ctx);
}

#define HOMBRE_BSD_NATIVE(name) static void name(void* ctx, m68k::Machine& m)

// One static member for each function, named as in the SFD.
struct BsdNatives {
    HOMBRE_BSD_NATIVE(open);
    HOMBRE_BSD_NATIVE(close);
    HOMBRE_BSD_NATIVE(expunge);

    // bsdsocket.cpp
    HOMBRE_BSD_NATIVE(getdtablesize);
    HOMBRE_BSD_NATIVE(Errno);
    HOMBRE_BSD_NATIVE(SetErrnoPtr);
    HOMBRE_BSD_NATIVE(SocketBaseTagList);

    // bsdsocket_calls.cpp
    HOMBRE_BSD_NATIVE(socket);
    HOMBRE_BSD_NATIVE(bind);
    HOMBRE_BSD_NATIVE(listen);
    HOMBRE_BSD_NATIVE(accept);
    HOMBRE_BSD_NATIVE(connect);
    HOMBRE_BSD_NATIVE(shutdown);
    HOMBRE_BSD_NATIVE(setsockopt);
    HOMBRE_BSD_NATIVE(getsockopt);
    HOMBRE_BSD_NATIVE(getsockname);
    HOMBRE_BSD_NATIVE(getpeername);
    HOMBRE_BSD_NATIVE(IoctlSocket);
    HOMBRE_BSD_NATIVE(CloseSocket);
    HOMBRE_BSD_NATIVE(Dup2Socket);

    // bsdsocket_io.cpp
    HOMBRE_BSD_NATIVE(sendto);
    HOMBRE_BSD_NATIVE(send);
    HOMBRE_BSD_NATIVE(recvfrom);
    HOMBRE_BSD_NATIVE(recv);
    HOMBRE_BSD_NATIVE(sendmsg);
    HOMBRE_BSD_NATIVE(recvmsg);

    // bsdsocket_select.cpp
    HOMBRE_BSD_NATIVE(WaitSelect);
    HOMBRE_BSD_NATIVE(SetSocketSignals);
    HOMBRE_BSD_NATIVE(GetSocketEvents);

    // bsdsocket_passing.cpp
    HOMBRE_BSD_NATIVE(ObtainSocket);
    HOMBRE_BSD_NATIVE(ReleaseSocket);
    HOMBRE_BSD_NATIVE(ReleaseCopyOfSocket);

    // bsdsocket_netdb.cpp
    HOMBRE_BSD_NATIVE(Inet_NtoA);
    HOMBRE_BSD_NATIVE(inet_addr);
    HOMBRE_BSD_NATIVE(Inet_LnaOf);
    HOMBRE_BSD_NATIVE(Inet_NetOf);
    HOMBRE_BSD_NATIVE(Inet_MakeAddr);
    HOMBRE_BSD_NATIVE(inet_network);
    HOMBRE_BSD_NATIVE(getnetbyname);
    HOMBRE_BSD_NATIVE(getnetbyaddr);
    HOMBRE_BSD_NATIVE(getservbyname);
    HOMBRE_BSD_NATIVE(getservbyport);
    HOMBRE_BSD_NATIVE(getprotobyname);
    HOMBRE_BSD_NATIVE(getprotobynumber);
    HOMBRE_BSD_NATIVE(vsyslog);
    HOMBRE_BSD_NATIVE(gethostname);
    HOMBRE_BSD_NATIVE(gethostid);
    HOMBRE_BSD_NATIVE(setnetent);
    HOMBRE_BSD_NATIVE(endnetent);
    HOMBRE_BSD_NATIVE(getnetent);
    HOMBRE_BSD_NATIVE(setprotoent);
    HOMBRE_BSD_NATIVE(endprotoent);
    HOMBRE_BSD_NATIVE(getprotoent);
    HOMBRE_BSD_NATIVE(setservent);
    HOMBRE_BSD_NATIVE(endservent);
    HOMBRE_BSD_NATIVE(getservent);
    HOMBRE_BSD_NATIVE(inet_aton);
    HOMBRE_BSD_NATIVE(inet_ntop);
    HOMBRE_BSD_NATIVE(inet_pton);
    HOMBRE_BSD_NATIVE(In_LocalAddr);
    HOMBRE_BSD_NATIVE(In_CanForward);
    HOMBRE_BSD_NATIVE(gai_strerror);

    // bsdsocket_lookup.cpp
    HOMBRE_BSD_NATIVE(gethostbyname);
    HOMBRE_BSD_NATIVE(gethostbyaddr);
    HOMBRE_BSD_NATIVE(gethostbyname_r);
    HOMBRE_BSD_NATIVE(gethostbyaddr_r);
    HOMBRE_BSD_NATIVE(freeaddrinfo);
    HOMBRE_BSD_NATIVE(getaddrinfo);
    HOMBRE_BSD_NATIVE(getnameinfo);

    // A function not written yet: ENOSYS.
    static void not_yet(void* ctx, m68k::Machine& m, u32 lvo);
    // A function Hombre leaves out: ENOSYS.
    template <u32 Lvo, Result R>
    static void unsupported(void* ctx, m68k::Machine& m) {
        refuse(ctx, m, Lvo, R);
    }
    static void refuse(void* ctx, m68k::Machine& m, u32 lvo, Result kind);
};

#undef HOMBRE_BSD_NATIVE

}
