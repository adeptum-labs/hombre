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

// Looking hosts up: the hostent calls in both their forms, getaddrinfo,
// freeaddrinfo and getnameinfo.

#include "bsdsocket_internal.hpp"

#include "../../net/inet_text.hpp"
#include "../../net/netdb_table.hpp"

namespace hombre::bsdsock {

namespace {

using net::netdb::Service;
namespace sock = net::sock;
namespace text = net::text;

constexpr u32 kStringBytes = 256;
constexpr u32 kHostNameChars = 255;
constexpr u32 kReentrantHeader = 16;
constexpr u32 kAddrInfoBytes = 48;
constexpr u32 kSockaddrInBytes = 32;
constexpr u32 kSockaddrHeader = 8;
constexpr u32 kSupportedFlags =
    bsd::kAiPassive | bsd::kAiCanonname | bsd::kAiNumerichost | bsd::kAiNumericserv;

// Where the parts of a scratch hostent lie, from the hostent's address.
constexpr u32 kHostentAliases = bsd::hostent::kSize;
constexpr u32 kHostentList = kHostentAliases + 4;
constexpr u32 kHostentAddress = kHostentList + 8;
constexpr u32 kHostentName = kHostentAddress + 4;
constexpr u32 kScratchHostentBytes = kHostentName + kHostNameChars + 1;

// resolve's answer when the base or the task went away in the wait; the
// native returns without writing D0.
constexpr int kCancelled = -2;

u32 string_length(const char* s) {
    u32 length = 0;
    while (s[length] != '\0') {
        ++length;
    }
    return length;
}

u32 be32(const u8* p) {
    return (u32{p[0]} << 24) | (u32{p[1]} << 16) | (u32{p[2]} << 8) | p[3];
}

void put_be32(u8* p, u32 value) {
    p[0] = static_cast<u8>(value >> 24);
    p[1] = static_cast<u8>(value >> 16);
    p[2] = static_cast<u8>(value >> 8);
    p[3] = static_cast<u8>(value);
}

// gethostbyname takes the short forms as names, so only four dotted parts or
// a bare number are read as an address.
bool numeric_address(const char* name, u32& ip) {
    u32 dots = 0;
    bool digits = true;
    for (const char* p = name; *p != '\0'; ++p) {
        if (*p == '.') {
            ++dots;
        } else if (*p < '0' || *p > '9') {
            digits = false;
        }
    }
    return digits && (dots == 0 || dots == 3) && text::parse_inet_aton(name, ip);
}

// The twenty bytes of a hostent at at, naming the four parts put elsewhere.
bool hostent_words(Call& c, u32 at, u32 name, u32 aliases, u32 list) {
    u8* const p = c.out_span(at, bsd::hostent::kSize);
    if (p == nullptr) {
        return false;
    }
    put_be32(p + bsd::hostent::kName, name);
    put_be32(p + bsd::hostent::kAliases, aliases);
    put_be32(p + bsd::hostent::kAddrtype, bsd::kAfInet);
    put_be32(p + bsd::hostent::kLength, 4);
    put_be32(p + bsd::hostent::kAddrList, list);
    return true;
}

// The answer gethostbyname keeps in the opener's scratch area, with room for
// a name of 255 characters.
u32 write_scratch_hostent(Call& c, const char* name, u32 ip) {
    const u32 scratch = c.scratch();
    if (scratch == 0) {
        return 0;
    }
    const u32 at = scratch + kHostentAt;
    u8* const block = c.out_span(at, kScratchHostentBytes);
    if (block == nullptr) {
        return 0;
    }
    for (u32 i = 0; i < kScratchHostentBytes; ++i) {
        block[i] = 0;
    }
    put_be32(block + kHostentList, at + kHostentAddress);
    put_be32(block + kHostentList + 4, 0);
    put_be32(block + kHostentAddress, ip);
    const u32 name_length = string_length(name);
    for (u32 i = 0; i < name_length; ++i) {
        block[kHostentName + i] = static_cast<u8>(name[i]);
    }
    const bool written = hostent_words(c, at, at + kHostentName, at + kHostentAliases,
                                       at + kHostentList);
    return written ? at : 0;
}

// hp and the four parts in the caller's buffer: aliases, list, address and
// name, in that order.
bool write_caller_hostent(Call& c, u32 hp, u32 buf, const char* name, u32 ip) {
    const u32 length = string_length(name);
    u8* const parts = c.out_span(buf, kReentrantHeader + length + 1);
    if (parts == nullptr) {
        return false;
    }
    for (u32 i = 0; i < kReentrantHeader + length + 1; ++i) {
        parts[i] = 0;
    }
    put_be32(parts + 4, buf + 12);
    put_be32(parts + 12, ip);
    for (u32 i = 0; i < length; ++i) {
        parts[kReentrantHeader + i] = static_cast<u8>(name[i]);
    }
    return hostent_words(c, hp, buf + kReentrantHeader, buf, buf + 4);
}

// Reads the host name A0 names: 0, EFAULT or ENAMETOOLONG. A name that is too
// long is refused, as its beginning may be the name of another host.
int read_name(Call& c, char (&out)[kStringBytes]) {
    return c.a(0) != 0 ? c.get_string(c.a(0), out, kStringBytes) : bsd::kEFAULT;
}

// The h_errno for a name that could not be read.
i32 unread_name_herror(int error) {
    return error == bsd::kENAMETOOLONG ? bsd::kHostNotFound : bsd::kNetdbInternal;
}

// Writes the LONG at A3, the h_errno of a reentrant form; false after EFAULT.
bool put_herror(Call& c, i32 value) {
    return c.a(3) == 0 || c.put_long(c.a(3), static_cast<u32>(value));
}

// The end of a reentrant lookup that found nothing: *he, D0 = 0, and errno
// when the failure has one.
void fail_host(Call& c, i32 herror, i32 error) {
    const bool wrote = put_herror(c, herror);
    if (error != 0) {
        c.fail_null(error);
    } else if (!wrote) {
        c.fail_null(bsd::kEFAULT);
    } else {
        c.result(0);
    }
}

// The name gethostbyaddr knows for ip.
int local_name_of(u32 ip, const char*& name) {
    if ((ip >> 24) == 127) {
        name = "localhost";
        return bsd::kNetdbSuccess;
    }
    if (sock::is_own_address(ip)) {
        name = sock::host_name();
        return bsd::kNetdbSuccess;
    }
    return bsd::kHostNotFound;
}

// The address of name, asking the resolver when it is no local name. Returns
// a h_errno value, kCancelled when the wait left the base or the task, or
// kNetdbSuccess.
int resolve(Call& c, const char* name, u32& ip) {
    if (numeric_address(name, ip) || sock::local_name_address(name, ip)) {
        return bsd::kNetdbSuccess;
    }
    sock::Lookup lookup;
    switch (sock::lookup_start(name, lookup, ip)) {
    case sock::LookupState::Found: return bsd::kNetdbSuccess;
    case sock::LookupState::NotFound: return bsd::kHostNotFound;
    case sock::LookupState::TryAgain: return bsd::kTryAgain;
    case sock::LookupState::Failed: return bsd::kNoRecovery;
    case sock::LookupState::Pending: break;
    }
    for (;;) {
        WaitOn on;
        on.add(lookup);
        u32 got = 0;
        const Wait w = c.wait_on(on, kForever, 0, got);
        if (w == Wait::Interrupted) {
            sock::lookup_abandon(lookup);
            c.set_errno(bsd::kEINTR);
            return bsd::kNetdbInternal;
        }
        if (w == Wait::WouldBlock) {
            sock::lookup_abandon(lookup);
            return bsd::kTryAgain;
        }
        if (w != Wait::Ready) {
            // Closed and Gone have abandoned the lookup already.
            return kCancelled;
        }
        switch (sock::lookup_poll(lookup, ip)) {
        case sock::LookupState::Pending: break;
        case sock::LookupState::Found: return bsd::kNetdbSuccess;
        case sock::LookupState::NotFound: return bsd::kHostNotFound;
        case sock::LookupState::TryAgain: return bsd::kTryAgain;
        case sock::LookupState::Failed: return bsd::kNoRecovery;
        }
    }
}

void fail_gai(Call& c, i32 code, i32 error) {
    if (error != 0) {
        c.set_errno(error);
    }
    c.result(static_cast<u32>(code));
}

// The port the service text names; false with code set when it names none.
bool service_port(const char* service, u32 socktype, u32 flags, u16& port, i32& code) {
    if (text::parse_port(service, port)) {
        return true;
    }
    if ((flags & bsd::kAiNumericserv) != 0) {
        code = bsd::kEaiNoname;
        return false;
    }
    const char* proto = socktype == 0 ? nullptr
                                      : (socktype == bsd::kSockDgram ? "udp" : "tcp");
    const Service* known = net::netdb::find_service(service, proto);
    if (known == nullptr) {
        code = bsd::kEaiService;
        return false;
    }
    port = known->port;
    return true;
}

// Copies text into the caller's buffer; a null pointer or zero length skips
// the part. 1 when the buffer is too small, -1 after EFAULT.
int put_text(Call& c, u32 addr, i32 room, const char* text) {
    if (addr == 0 || room == 0) {
        return 0;
    }
    const u32 length = string_length(text) + 1;
    if (room < 0 || static_cast<u32>(room) < length) {
        return 1;
    }
    u8* const out = c.out_span(addr, length);
    if (out == nullptr) {
        return -1;
    }
    for (u32 i = 0; i < length; ++i) {
        out[i] = static_cast<u8>(text[i]);
    }
    return 0;
}

// The base a foreign freeaddrinfo was last logged for, and the generation of
// each opener, so that one line is enough for each of them.
struct ForeignFree {
    BsdSocket* library = nullptr;
    u32 generation[kMaxOpeners]{};
};

ForeignFree g_foreign_free;

}

void BsdNatives::gethostbyname(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::gethostbyname, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    char name[kStringBytes];
    if (const int error = read_name(c, name); error != 0) {
        c.set_h_errno(unread_name_herror(error));
        c.fail_null(error);
        return;
    }
    u32 ip = 0;
    const int answer = resolve(c, name, ip);
    if (answer == kCancelled) {
        return;
    }
    if (answer != bsd::kNetdbSuccess) {
        c.set_h_errno(answer);
        c.result(0);
        return;
    }
    const u32 hostent = write_scratch_hostent(c, name, ip);
    if (hostent == 0) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    c.result(hostent);
}

void BsdNatives::gethostbyname_r(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::gethostbyname_r, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    char name[kStringBytes];
    if (c.a(1) == 0 || c.a(2) == 0) {
        fail_host(c, bsd::kNetdbInternal, bsd::kEFAULT);
        return;
    }
    if (const int error = read_name(c, name); error != 0) {
        fail_host(c, unread_name_herror(error), error);
        return;
    }
    const u32 needed = kReentrantHeader + string_length(name) + 1;
    if (c.sd(0) < 0 || static_cast<u32>(c.sd(0)) < needed) {
        fail_host(c, bsd::kNetdbInternal, bsd::kERANGE);
        return;
    }
    u32 ip = 0;
    const int answer = resolve(c, name, ip);
    if (answer == kCancelled) {
        return;
    }
    if (answer != bsd::kNetdbSuccess) {
        fail_host(c, answer, 0);
        return;
    }
    if (!write_caller_hostent(c, c.a(1), c.a(2), name, ip)) {
        fail_host(c, bsd::kNetdbInternal, bsd::kEFAULT);
        return;
    }
    if (!put_herror(c, 0)) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    c.result(c.a(1));
}

void BsdNatives::gethostbyaddr(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::gethostbyaddr, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    if (c.sd(0) != 4 || c.d(1) != bsd::kAfInet) {
        c.set_errno(bsd::kEINVAL);
        c.set_h_errno(bsd::kNoRecovery);
        c.result(0);
        return;
    }
    const u8* const address = c.a(0) != 0 ? c.in_span(c.a(0), 4) : nullptr;
    if (address == nullptr) {
        c.set_h_errno(bsd::kNetdbInternal);
        c.fail_null(bsd::kEFAULT);
        return;
    }
    const u32 ip = be32(address);
    const char* name = nullptr;
    const int answer = local_name_of(ip, name);
    if (answer != bsd::kNetdbSuccess) {
        c.set_h_errno(answer);
        c.result(0);
        return;
    }
    const u32 hostent = write_scratch_hostent(c, name, ip);
    if (hostent == 0) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    c.result(hostent);
}

void BsdNatives::gethostbyaddr_r(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::gethostbyaddr_r, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    if (c.sd(0) != 4 || c.d(1) != bsd::kAfInet) {
        c.set_errno(bsd::kEINVAL);
        fail_host(c, bsd::kNoRecovery, 0);
        return;
    }
    if (c.a(0) == 0 || c.a(1) == 0 || c.a(2) == 0) {
        fail_host(c, bsd::kNetdbInternal, bsd::kEFAULT);
        return;
    }
    const u8* const address = c.in_span(c.a(0), 4);
    if (address == nullptr) {
        fail_host(c, bsd::kNetdbInternal, bsd::kEFAULT);
        return;
    }
    const u32 ip = be32(address);
    const char* name = nullptr;
    const int answer = local_name_of(ip, name);
    if (answer != bsd::kNetdbSuccess) {
        fail_host(c, answer, 0);
        return;
    }
    const u32 needed = kReentrantHeader + string_length(name) + 1;
    if (c.sd(2) < 0 || static_cast<u32>(c.sd(2)) < needed) {
        fail_host(c, bsd::kNetdbInternal, bsd::kERANGE);
        return;
    }
    if (!write_caller_hostent(c, c.a(1), c.a(2), name, ip)) {
        fail_host(c, bsd::kNetdbInternal, bsd::kEFAULT);
        return;
    }
    if (!put_herror(c, 0)) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    c.result(c.a(1));
}

void BsdNatives::getaddrinfo(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getaddrinfo);
    if (!c.ok()) {
        return;
    }
    char node[kStringBytes];
    char service[kStringBytes];
    const char* node_text = nullptr;
    const char* service_text = nullptr;
    if (c.a(0) != 0) {
        if (const int error = c.get_string(c.a(0), node, kStringBytes); error != 0) {
            const bool fault = error == bsd::kEFAULT;
            fail_gai(c, fault ? bsd::kEaiFail : bsd::kEaiNoname, fault ? error : 0);
            return;
        }
        node_text = node;
    }
    if (c.a(1) != 0) {
        if (const int error = c.get_string(c.a(1), service, kStringBytes); error != 0) {
            const bool fault = error == bsd::kEFAULT;
            fail_gai(c, fault ? bsd::kEaiFail : bsd::kEaiService, fault ? error : 0);
            return;
        }
        service_text = service;
    }
    if (node_text == nullptr && service_text == nullptr) {
        c.result(static_cast<u32>(bsd::kEaiNoname));
        return;
    }
    if (c.a(3) == 0 || c.out_span(c.a(3), 4) == nullptr) {
        fail_gai(c, bsd::kEaiFail, bsd::kEFAULT);
        return;
    }
    u32 flags = 0;
    u32 family = 0;
    u32 socktype = 0;
    if (c.a(2) != 0) {
        const u8* const hints = c.in_span(c.a(2), bsd::addrinfo::kSize);
        if (hints == nullptr) {
            fail_gai(c, bsd::kEaiFail, bsd::kEFAULT);
            return;
        }
        flags = be32(hints + bsd::addrinfo::kFlags);
        family = be32(hints + bsd::addrinfo::kFamily);
        socktype = be32(hints + bsd::addrinfo::kSocktype);
    }
    if ((flags & ~kSupportedFlags) != 0) {
        c.result(static_cast<u32>(bsd::kEaiBadflags));
        return;
    }
    if (family != bsd::kAfUnspec && family != bsd::kAfInet) {
        c.result(static_cast<u32>(bsd::kEaiFamily));
        return;
    }
    if (socktype > bsd::kSockDgram) {
        c.result(static_cast<u32>(bsd::kEaiSocktype));
        return;
    }
    u32 ip = 0;
    if (node_text == nullptr) {
        ip = (flags & bsd::kAiPassive) != 0 ? bsd::kInaddrAny : bsd::kInaddrLoopback;
    } else if (numeric_address(node_text, ip)) {
        // As typed.
    } else if ((flags & bsd::kAiNumerichost) != 0) {
        c.result(static_cast<u32>(bsd::kEaiNoname));
        return;
    } else {
        const int answer = resolve(c, node_text, ip);
        if (answer == kCancelled) {
            return;
        }
        if (answer == bsd::kHostNotFound) {
            c.result(static_cast<u32>(bsd::kEaiNoname));
            return;
        }
        if (answer == bsd::kTryAgain) {
            c.result(static_cast<u32>(bsd::kEaiAgain));
            return;
        }
        if (answer != bsd::kNetdbSuccess) {
            c.result(static_cast<u32>(bsd::kEaiFail));
            return;
        }
    }
    u16 port = 0;
    if (service_text != nullptr) {
        i32 code = 0;
        if (!service_port(service_text, socktype, flags, port, code)) {
            c.result(static_cast<u32>(code));
            return;
        }
    }
    u32 kinds[2] = {bsd::kSockStream, bsd::kSockDgram};
    u32 protocols[2] = {bsd::kIpprotoTcp, bsd::kIpprotoUdp};
    u32 count = 2;
    if (socktype != 0) {
        kinds[0] = socktype;
        protocols[0] = socktype == bsd::kSockDgram ? bsd::kIpprotoUdp : bsd::kIpprotoTcp;
        count = 1;
    }
    const bool canon = (flags & bsd::kAiCanonname) != 0 && node_text != nullptr;
    const u32 canon_length = canon ? string_length(node_text) : 0;
    const u32 bytes = kAddrInfoBytes * count + canon_length + 1;
    u32 block = 0;
    {
        const InternalCall own(c.exec());
        block = c.exec().alloc_mem(bytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    }
    if (!c.alive()) {
        if (block != 0) {
            const InternalCall own(c.exec());
            c.exec().free_mem(block, bytes);
        }
        return;
    }
    if (block == 0) {
        c.result(static_cast<u32>(bsd::kEaiMemory));
        return;
    }
    u8* const entries = c.out_span(block, bytes);
    if (entries == nullptr) {
        const InternalCall own(c.exec());
        c.exec().free_mem(block, bytes);
        fail_gai(c, bsd::kEaiFail, bsd::kEFAULT);
        return;
    }
    for (u32 i = 0; i < count; ++i) {
        u8* const entry = entries + kAddrInfoBytes * i;
        u8* const sin = entry + kSockaddrInBytes;
        put_be32(entry + bsd::addrinfo::kFlags, flags);
        put_be32(entry + bsd::addrinfo::kFamily, bsd::kAfInet);
        put_be32(entry + bsd::addrinfo::kSocktype, kinds[i]);
        put_be32(entry + bsd::addrinfo::kProtocol, protocols[i]);
        put_be32(entry + bsd::addrinfo::kAddrlen, bsd::sin::kSize);
        put_be32(entry + bsd::addrinfo::kAddr, block + kAddrInfoBytes * i + kSockaddrInBytes);
        put_be32(entry + bsd::addrinfo::kCanonname,
                 canon && i == 0 ? block + kAddrInfoBytes * count : 0);
        put_be32(entry + bsd::addrinfo::kNext,
                 i + 1 < count ? block + kAddrInfoBytes * (i + 1) : 0);
        sin[bsd::sin::kLen] = static_cast<u8>(bsd::sin::kSize);
        sin[bsd::sin::kFamily] = static_cast<u8>(bsd::kAfInet);
        sin[bsd::sin::kPort] = static_cast<u8>(port >> 8);
        sin[bsd::sin::kPort + 1] = static_cast<u8>(port);
        put_be32(sin + bsd::sin::kAddr, ip);
    }
    if (canon) {
        u8* const text_at = entries + kAddrInfoBytes * count;
        for (u32 i = 0; i < canon_length; ++i) {
            text_at[i] = static_cast<u8>(node_text[i]);
        }
        text_at[canon_length] = 0;
    }
    Opener& o = c.opener();
    u32 slot = kMaxAddrinfoBlocks;
    for (u32 i = 0; i < kMaxAddrinfoBlocks; ++i) {
        if (o.addrinfo[i] == 0) {
            slot = i;
            break;
        }
    }
    if (slot == kMaxAddrinfoBlocks) {
        const InternalCall own(c.exec());
        c.exec().free_mem(block, bytes);
        c.result(static_cast<u32>(bsd::kEaiMemory));
        return;
    }
    o.addrinfo[slot] = block;
    o.addrinfo_bytes[slot] = bytes;
    c.put_long(c.a(3), block);
    c.result(0);
}

void BsdNatives::freeaddrinfo(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::freeaddrinfo, Result::None);
    if (!c.ok()) {
        return;
    }
    Opener& o = c.opener();
    const u32 block = c.a(0);
    for (u32 i = 0; block != 0 && i < kMaxAddrinfoBlocks; ++i) {
        if (o.addrinfo[i] != block) {
            continue;
        }
        const u32 bytes = o.addrinfo_bytes[i];
        o.addrinfo[i] = 0;
        o.addrinfo_bytes[i] = 0;
        const InternalCall own(c.exec());
        c.exec().free_mem(block, bytes);
        return;
    }
    if (block == 0) {
        return;
    }
    BsdSocket& lib = c.lib();
    if (g_foreign_free.library != &lib) {
        g_foreign_free.library = &lib;
        for (u32& generation : g_foreign_free.generation) {
            generation = 0;
        }
    }
    const u32 index = static_cast<u32>(&o - lib.openers_);
    if (g_foreign_free.generation[index] == o.generation) {
        return;
    }
    g_foreign_free.generation[index] = o.generation;
    LogLine().text("bsdsocket: freeaddrinfo ignores an address it did not give").send();
}

void BsdNatives::getnameinfo(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getnameinfo);
    if (!c.ok()) {
        return;
    }
    if (c.a(0) == 0 || c.sd(0) < static_cast<i32>(kSockaddrHeader)) {
        c.result(static_cast<u32>(bsd::kEaiFamily));
        return;
    }
    const u8* const sa = c.in_span(c.a(0), kSockaddrHeader);
    if (sa == nullptr) {
        fail_gai(c, bsd::kEaiFail, bsd::kEFAULT);
        return;
    }
    if (sa[bsd::sin::kFamily] != static_cast<u8>(bsd::kAfInet)) {
        c.result(static_cast<u32>(bsd::kEaiFamily));
        return;
    }
    const u32 flags = c.d(3);
    const u16 port = static_cast<u16>((u16{sa[bsd::sin::kPort]} << 8) |
                                      sa[bsd::sin::kPort + 1]);
    const u32 ip = be32(sa + bsd::sin::kAddr);
    char host_text[16];
    const char* host = nullptr;
    if ((flags & bsd::kNiNumerichost) != 0) {
        text::format_dotted(ip, host_text);
        host = host_text;
    } else if ((ip >> 24) == 127) {
        host = "localhost";
    } else if (sock::is_own_address(ip)) {
        host = sock::host_name();
    } else if ((flags & bsd::kNiNamereqd) != 0) {
        c.result(static_cast<u32>(bsd::kEaiNoname));
        return;
    } else {
        text::format_dotted(ip, host_text);
        host = host_text;
    }
    char service_text[8];
    const char* service = nullptr;
    if ((flags & bsd::kNiNumericserv) == 0) {
        const Service* known = net::netdb::find_service_port(
            port, (flags & bsd::kNiDgram) != 0 ? "udp" : "tcp");
        if (known != nullptr) {
            service = known->name;
        }
    }
    if (service == nullptr) {
        format_u64(service_text, sizeof service_text, port, 10);
        service = service_text;
    }
    const int host_put = put_text(c, c.a(1), c.sd(1), host);
    const int service_put = put_text(c, c.a(2), c.sd(2), service);
    if (host_put != 0 || service_put != 0) {
        if (host_put < 0 || service_put < 0) {
            fail_gai(c, bsd::kEaiFail, bsd::kEFAULT);
        } else {
            c.result(static_cast<u32>(bsd::kEaiMemory));
        }
        return;
    }
    c.result(0);
}

}
