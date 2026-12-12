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

// The library's bases, the calls into it, errno, SocketBaseTagList and the
// waits.

#include "bsdsocket_internal.hpp"

#include "../../net/netdb_table.hpp"
#include "../version.hpp"

#include <cstring>

namespace hombre {

using bsdsock::BsdNatives;
using bsdsock::Call;
using bsdsock::Opener;
using bsdsock::Result;
using bsdsock::SocketState;
using bsdsock::Wait;
using bsdsock::Waiter;
using bsdsock::WaitOn;
using m68k::Machine;
using native::Bus;
namespace sock = net::sock;
namespace lvo = bsdsocket_lvo;

namespace {

constexpr char kName[] = "bsdsocket.library";
constexpr char kIdString[] = "bsdsocket 60.0 (Hombre, AmiTCP 4 API)\r\n";
constexpr char kRelease[] = "Hombre bsdsocket 60.0";

constexpr u32 kNegBytes = bsdsock::kVectors * ndk::LIB_VECTSIZE;
constexpr u32 kPosBytes = bsdsock::kNodeBytes + bsdsock::kScratchBytes;
// A base starts two bytes into its block, so that it lies on a long.
constexpr u32 kBaseAt = kNegBytes + 2;
constexpr u32 kCloneBytes = kBaseAt + kPosBytes;
constexpr u32 kStringBytes = 4096;
constexpr u32 kMaxTags = 1024;

#define BSD(name) {&BsdNatives::name, #name}
#define LEFT_OUT(name, kind) \
    {&BsdNatives::unsupported<lvo::name, Result::kind>, #name}
#define RESERVED(offset) {&BsdNatives::unsupported<offset, Result::Long>, "reserved"}

// Vector n of the library is entry n - 1. The fourth is exec's own.
const NativeVector kVectorTable[bsdsock::kVectors] = {
    BSD(open),
    BSD(close),
    BSD(expunge),
    {nullptr, nullptr},
    BSD(socket),
    BSD(bind),
    BSD(listen),
    BSD(accept),
    BSD(connect),
    BSD(sendto),
    BSD(send),
    BSD(recvfrom),
    BSD(recv),
    BSD(shutdown),
    BSD(setsockopt),
    BSD(getsockopt),
    BSD(getsockname),
    BSD(getpeername),
    BSD(IoctlSocket),
    BSD(CloseSocket),
    BSD(WaitSelect),
    BSD(SetSocketSignals),
    BSD(getdtablesize),
    BSD(ObtainSocket),
    BSD(ReleaseSocket),
    BSD(ReleaseCopyOfSocket),
    BSD(Errno),
    BSD(SetErrnoPtr),
    BSD(Inet_NtoA),
    BSD(inet_addr),
    BSD(Inet_LnaOf),
    BSD(Inet_NetOf),
    BSD(Inet_MakeAddr),
    BSD(inet_network),
    BSD(gethostbyname),
    BSD(gethostbyaddr),
    BSD(getnetbyname),
    BSD(getnetbyaddr),
    BSD(getservbyname),
    BSD(getservbyport),
    BSD(getprotobyname),
    BSD(getprotobynumber),
    BSD(vsyslog),
    BSD(Dup2Socket),
    BSD(sendmsg),
    BSD(recvmsg),
    BSD(gethostname),
    BSD(gethostid),
    BSD(SocketBaseTagList),
    BSD(GetSocketEvents),
    RESERVED(306),
    RESERVED(312),
    RESERVED(318),
    RESERVED(324),
    RESERVED(330),
    RESERVED(336),
    RESERVED(342),
    RESERVED(348),
    RESERVED(354),
    RESERVED(360),
    LEFT_OUT(bpf_open, Long),
    LEFT_OUT(bpf_close, Long),
    LEFT_OUT(bpf_read, Long),
    LEFT_OUT(bpf_write, Long),
    LEFT_OUT(bpf_set_notify_mask, Long),
    LEFT_OUT(bpf_set_interrupt_mask, Long),
    LEFT_OUT(bpf_ioctl, Long),
    LEFT_OUT(bpf_data_waiting, Long),
    LEFT_OUT(AddRouteTagList, Long),
    LEFT_OUT(DeleteRouteTagList, Long),
    LEFT_OUT(ChangeRouteTagList, Long),
    LEFT_OUT(FreeRouteInfo, None),
    LEFT_OUT(GetRouteInfo, Pointer),
    LEFT_OUT(AddInterfaceTagList, Long),
    LEFT_OUT(ConfigureInterfaceTagList, Long),
    LEFT_OUT(ReleaseInterfaceList, None),
    LEFT_OUT(ObtainInterfaceList, Pointer),
    LEFT_OUT(QueryInterfaceTagList, Long),
    LEFT_OUT(CreateAddrAllocMessageA, Long),
    LEFT_OUT(DeleteAddrAllocMessage, None),
    LEFT_OUT(BeginInterfaceConfig, None),
    LEFT_OUT(AbortInterfaceConfig, None),
    LEFT_OUT(AddNetMonitorHookTagList, Long),
    LEFT_OUT(RemoveNetMonitorHook, None),
    LEFT_OUT(GetNetworkStatistics, Long),
    LEFT_OUT(AddDomainNameServer, Long),
    LEFT_OUT(RemoveDomainNameServer, Long),
    LEFT_OUT(ReleaseDomainNameServerList, None),
    LEFT_OUT(ObtainDomainNameServerList, Pointer),
    BSD(setnetent),
    BSD(endnetent),
    BSD(getnetent),
    BSD(setprotoent),
    BSD(endprotoent),
    BSD(getprotoent),
    BSD(setservent),
    BSD(endservent),
    BSD(getservent),
    BSD(inet_aton),
    BSD(inet_ntop),
    BSD(inet_pton),
    BSD(In_LocalAddr),
    BSD(In_CanForward),
    LEFT_OUT(mbuf_copym, Pointer),
    LEFT_OUT(mbuf_copyback, Pointer),
    LEFT_OUT(mbuf_copydata, Pointer),
    LEFT_OUT(mbuf_free, Pointer),
    LEFT_OUT(mbuf_freem, Pointer),
    LEFT_OUT(mbuf_get, Pointer),
    LEFT_OUT(mbuf_gethdr, Pointer),
    LEFT_OUT(mbuf_prepend, Pointer),
    LEFT_OUT(mbuf_cat, Pointer),
    LEFT_OUT(mbuf_adj, Pointer),
    LEFT_OUT(mbuf_pullup, Pointer),
    LEFT_OUT(ProcessIsServer, Pointer),
    LEFT_OUT(ObtainServerSocket, Long),
    LEFT_OUT(GetDefaultDomainName, Pointer),
    LEFT_OUT(SetDefaultDomainName, None),
    LEFT_OUT(ObtainRoadshowData, Pointer),
    LEFT_OUT(ReleaseRoadshowData, None),
    LEFT_OUT(ChangeRoadshowData, Pointer),
    LEFT_OUT(RemoveInterface, Long),
    BSD(gethostbyname_r),
    BSD(gethostbyaddr_r),
    RESERVED(750),
    RESERVED(756),
    LEFT_OUT(ipf_open, Long),
    LEFT_OUT(ipf_close, Long),
    LEFT_OUT(ipf_ioctl, Long),
    LEFT_OUT(ipf_log_read, Long),
    LEFT_OUT(ipf_log_data_waiting, Long),
    LEFT_OUT(ipf_set_notify_mask, Long),
    LEFT_OUT(ipf_set_interrupt_mask, Long),
    BSD(freeaddrinfo),
    BSD(getaddrinfo),
    BSD(gai_strerror),
    BSD(getnameinfo),
};

#undef BSD
#undef LEFT_OUT
#undef RESERVED

const char* name_of(u32 offset) {
    const bsd::FunctionInfo& f = bsd::kFunctions[(offset - lvo::socket) / ndk::LIB_VECTSIZE];
    return f.name[0] != '\0' ? f.name : "a reserved function";
}

bool read_tag(const Opener& o, u32 code, u32& out) {
    switch (code) {
    case bsd::kSbtcBreakmask: out = o.break_mask; return true;
    case bsd::kSbtcSigiomask: out = o.sigio_mask; return true;
    case bsd::kSbtcSigurgmask: out = o.sigurg_mask; return true;
    case bsd::kSbtcSigeventmask: out = o.sigevent_mask; return true;
    case bsd::kSbtcSigAddressChangeMask: out = o.address_mask; return true;
    case bsd::kSbtcErrno: out = static_cast<u32>(o.errno_value); return true;
    case bsd::kSbtcHerrno: out = static_cast<u32>(o.h_errno_value); return true;
    case bsd::kSbtcDtablesize: out = o.table_size; return true;
    case bsd::kSbtcLogstat: out = o.log_stat; return true;
    case bsd::kSbtcLogtagptr: out = o.log_tag_ptr; return true;
    case bsd::kSbtcLogfacility: out = o.log_facility; return true;
    case bsd::kSbtcLogmask: out = o.log_mask; return true;
    case bsd::kSbtcErrnobyteptr:
    case bsd::kSbtcErrnowordptr:
    case bsd::kSbtcErrnolongptr: out = o.errno_ptr; return true;
    case bsd::kSbtcHerrnolongptr: out = o.h_errno_ptr; return true;
    case bsd::kSbtcCanShareLibraryBases: out = o.can_share; return true;
    case bsd::kSbtcUdpChecksum:
    case bsd::kSbtcIcmpProcessEcho:
    case bsd::kSbtcHaveLocalDatabaseApi:
    case bsd::kSbtcHaveAddressConversionApi:
    case bsd::kSbtcHaveGethostaddrRApi: out = 1; return true;
    case bsd::kSbtcIpDefaultTtl: out = 255; return true;
    case bsd::kSbtcNumPacketFilterChannels:
    case bsd::kSbtcIpForwarding:
    case bsd::kSbtcIcmpMaskReply:
    case bsd::kSbtcIcmpSendRedirects:
    case bsd::kSbtcIcmpProcessTstamp:
    case bsd::kSbtcHaveRoutingApi:
    case bsd::kSbtcHaveInterfaceApi:
    case bsd::kSbtcHaveMonitoringApi:
    case bsd::kSbtcHaveStatusApi:
    case bsd::kSbtcHaveDnsApi:
    case bsd::kSbtcHaveKernelMemoryApi:
    case bsd::kSbtcHaveServerApi:
    case bsd::kSbtcHaveRoadshowdataApi: out = 0; return true;
    case bsd::kSbtcSystemStatus: {
        const sock::Summary s = sock::summary();
        out = (s.interface_up ? bsd::kSbsysstatInterfaces : 0) |
              (s.broadcast ? bsd::kSbsysstatBcast : 0) |
              (s.resolver ? bsd::kSbsysstatResolver : 0) |
              (s.default_route ? bsd::kSbsysstatRoutes | bsd::kSbsysstatDefaultRoute : 0);
        return true;
    }
    default: return false;
    }
}

bool write_tag(Call& c, Opener& o, u32 code, u32 value) {
    switch (code) {
    case bsd::kSbtcBreakmask: o.break_mask = value; return true;
    case bsd::kSbtcSigiomask: o.sigio_mask = value; return true;
    case bsd::kSbtcSigurgmask: o.sigurg_mask = value; return true;
    case bsd::kSbtcSigeventmask: o.sigevent_mask = value; return true;
    case bsd::kSbtcSigAddressChangeMask: o.address_mask = value; return true;
    case bsd::kSbtcErrno: c.set_errno(static_cast<i32>(value)); return true;
    case bsd::kSbtcHerrno: c.set_h_errno(static_cast<i32>(value)); return true;
    case bsd::kSbtcDtablesize:
        if (value == 0 || value > bsdsock::kMaxTable) {
            return false;
        }
        for (u32 fd = value; fd < bsdsock::kMaxTable; ++fd) {
            if (o.table[fd].generation != 0) {
                return false;
            }
        }
        o.table_size = value;
        return true;
    case bsd::kSbtcLogstat: o.log_stat = value; return true;
    case bsd::kSbtcLogtagptr: o.log_tag_ptr = value; return true;
    case bsd::kSbtcLogfacility: o.log_facility = value; return true;
    case bsd::kSbtcLogmask: o.log_mask = value; return true;
    case bsd::kSbtcErrnobyteptr: o.errno_ptr = value; o.errno_size = 1; return true;
    case bsd::kSbtcErrnowordptr: o.errno_ptr = value; o.errno_size = 2; return true;
    case bsd::kSbtcErrnolongptr: o.errno_ptr = value; o.errno_size = 4; return true;
    case bsd::kSbtcHerrnolongptr: o.h_errno_ptr = value; return true;
    case bsd::kSbtcCanShareLibraryBases: o.can_share = value != 0; return true;
    default: return false;
    }
}

}

namespace bsdsock {

Call::Call(BsdSocket& lib, Machine& m, u32 offset, Result kind) : lib_(lib), m_(m) {
    for (u32 i = 0; i < 8; ++i) {
        d_[i] = m.cpu.d[i];
        a_[i] = m.cpu.a[i];
    }
    const u32 index = offset / ndk::LIB_VECTSIZE - 1;
    const u64 bit = u64{1} << (index % 64);
    if ((lib.called_[index / 64] & bit) == 0) {
        lib.called_[index / 64] |= bit;
        LogLine().text("bsdsocket: first ").text(name_of(offset)).send();
    }
    opener_ = lib.opener_at(native::guest_address(m, a_[6]));
    if (opener_ != nullptr) {
        generation_ = opener_->generation;
    } else if (kind != Result::None) {
        native::set_result(m, kind == Result::Long ? 0xFFFFFFFF : 0);
    }
}

Call::~Call() {
    for (u32 i = 0; i < written_count_; ++i) {
        m_.jit->memory_written(written_[i].at, written_[i].len);
    }
}

bool Call::span_ok(u32 addr, u32 len, u32& at) const {
    at = native::guest_address(m_, addr);
    return guest_span_ok(at, len, m_.mem.ram_size);
}

void Call::result(u32 value) {
    native::set_result(m_, value);
}

void Call::set_errno(i32 err) {
    if (!alive()) {
        return;
    }
    Opener& o = *opener_;
    o.errno_value = err;
    u32 at = 0;
    // A bad errno pointer is left alone: there is nowhere to report it.
    if (o.errno_ptr == 0 || !span_ok(o.errno_ptr, o.errno_size, at)) {
        return;
    }
    for (u32 i = 0; i < o.errno_size; ++i) {
        m_.mem.base[at + i] = static_cast<u8>(static_cast<u32>(err) >> (8 * (o.errno_size - 1 - i)));
    }
    m_.jit->memory_written(at, o.errno_size);
}

void Call::set_h_errno(i32 value) {
    if (!alive()) {
        return;
    }
    opener_->h_errno_value = value;
    u32 at = 0;
    if (opener_->h_errno_ptr == 0 || !span_ok(opener_->h_errno_ptr, 4, at)) {
        return;
    }
    for (u32 i = 0; i < 4; ++i) {
        m_.mem.base[at + i] = static_cast<u8>(static_cast<u32>(value) >> (24 - 8 * i));
    }
    m_.jit->memory_written(at, 4);
}

void Call::fail(i32 err) {
    set_errno(err);
    result(0xFFFFFFFF);
}

void Call::fail_null(i32 err) {
    set_errno(err);
    result(0);
}

u8* Call::in_span(u32 addr, u32 len) {
    u32 at = 0;
    if (!span_ok(addr, len, at)) {
        fail(bsd::kEFAULT);
        return nullptr;
    }
    return len != 0 ? m_.mem.base + at : m_.mem.base;
}

u8* Call::out_span(u32 addr, u32 len) {
    u8* const bytes = in_span(addr, len);
    if (bytes == nullptr || len == 0) {
        return bytes;
    }
    const u32 at = static_cast<u32>(bytes - m_.mem.base);
    if (written_count_ < kMaxWritten) {
        written_[written_count_++] = Written{at, len};
    } else {
        // Out of room: the last range grows to cover this one too.
        Written& last = written_[kMaxWritten - 1];
        const u32 start = at < last.at ? at : last.at;
        const u32 end = at + len > last.at + last.len ? at + len : last.at + last.len;
        last = Written{start, end - start};
    }
    return bytes;
}

bool Call::get_long(u32 addr, u32& value) {
    const u8* const p = in_span(addr, 4);
    if (p == nullptr) {
        return false;
    }
    value = (u32{p[0]} << 24) | (u32{p[1]} << 16) | (u32{p[2]} << 8) | p[3];
    return true;
}

bool Call::put_long(u32 addr, u32 value) {
    u8* const p = out_span(addr, 4);
    if (p == nullptr) {
        return false;
    }
    for (u32 i = 0; i < 4; ++i) {
        p[i] = static_cast<u8>(value >> (24 - 8 * i));
    }
    return true;
}

int Call::get_string(u32 addr, char* out, u32 capacity) {
    for (u32 i = 0; i < capacity; ++i) {
        u32 at = 0;
        if (!span_ok(addr + i, 1, at)) {
            return bsd::kEFAULT;
        }
        out[i] = static_cast<char>(m_.mem.base[at]);
        if (out[i] == '\0') {
            return 0;
        }
    }
    if (capacity != 0) {
        out[capacity - 1] = '\0';
    }
    return bsd::kENAMETOOLONG;
}

bool Call::read_sockaddr(u32 addr, u32 len, sock::Endpoint& out) {
    if (len < 8) {
        fail(bsd::kEINVAL);
        return false;
    }
    const u8* const p = in_span(addr, 8);
    if (p == nullptr) {
        return false;
    }
    // Old programs leave the family 0.
    if (p[1] != bsd::kAfInet && p[1] != 0) {
        fail(bsd::kEAFNOSUPPORT);
        return false;
    }
    out.port = static_cast<u16>((p[2] << 8) | p[3]);
    out.ip = (u32{p[4]} << 24) | (u32{p[5]} << 16) | (u32{p[6]} << 8) | p[7];
    return true;
}

bool Call::write_sockaddr(u32 addr, u32 len_addr, const sock::Endpoint& ep) {
    if (addr == 0) {
        return true;
    }
    u32 room = 0;
    if (!get_long(len_addr, room)) {
        return false;
    }
    if (static_cast<i32>(room) < 0) {
        fail(bsd::kEINVAL);
        return false;
    }
    const u8 whole[16] = {16,
                          static_cast<u8>(bsd::kAfInet),
                          static_cast<u8>(ep.port >> 8),
                          static_cast<u8>(ep.port),
                          static_cast<u8>(ep.ip >> 24),
                          static_cast<u8>(ep.ip >> 16),
                          static_cast<u8>(ep.ip >> 8),
                          static_cast<u8>(ep.ip)};
    const u32 count = room < sizeof whole ? room : sizeof whole;
    u8* const p = out_span(addr, count);
    if (p == nullptr) {
        return false;
    }
    if (count != 0) {
        std::memcpy(p, whole, count);
    }
    return put_long(len_addr, sizeof whole);
}

sock::Handle Call::socket(i32 fd) {
    if (alive() && fd >= 0 && static_cast<u32>(fd) < opener_->table_size &&
        opener_->table[fd].generation != 0) {
        return opener_->table[fd];
    }
    fail(bsd::kEBADF);
    return sock::Handle{};
}

i32 Call::add_descriptor(sock::Handle h) {
    for (u32 fd = 0; alive() && fd < opener_->table_size; ++fd) {
        if (opener_->table[fd].generation == 0) {
            opener_->table[fd] = h;
            return static_cast<i32>(fd);
        }
    }
    fail(bsd::kEMFILE);
    return -1;
}

bool Call::place_descriptor(i32 fd, sock::Handle h) {
    if (!alive() || fd < 0 || static_cast<u32>(fd) >= opener_->table_size) {
        fail(bsd::kEBADF);
        return false;
    }
    lib_.close_descriptor(*opener_, static_cast<u32>(fd));
    opener_->table[fd] = h;
    return true;
}

bool Call::close_descriptor(i32 fd) {
    if (alive() && fd >= 0 && static_cast<u32>(fd) < opener_->table_size &&
        lib_.close_descriptor(*opener_, static_cast<u32>(fd))) {
        return true;
    }
    fail(bsd::kEBADF);
    return false;
}

u64 Call::deadline_after(u32 us) const {
    return us != 0 ? lib_.exec_->now_us() + us : kForever;
}

Wait Call::wait_for(sock::Handle h, u32 ready_bits, u64 deadline_us) {
    for (;;) {
        if (!alive() || !sock::valid(h)) {
            return Wait::Closed;
        }
        if ((sock::readiness(h) & ready_bits) != 0) {
            return Wait::Ready;
        }
        WaitOn on;
        on.add(h);
        u32 got = 0;
        const Wait w = wait_on(on, deadline_us, 0, got);
        if (w != Wait::Ready) {
            return w;
        }
    }
}

// The caller has found nothing ready and still holds exec's lock, as it does
// here until the task sleeps. A change made meanwhile is still in the core's
// set when the next poll looks, and a wake that comes before the sleep is
// kept for it, so none is lost.
Wait Call::wait_on(const WaitOn& on, u64 deadline_us, u32 extra_signals, u32& got_signals) {
    got_signals = 0;
    if (!alive()) {
        return Wait::Closed;
    }
    Exec& e = exec();
    u64 left = kForever;
    if (deadline_us != kForever) {
        const u64 now = e.now_us();
        if (now >= deadline_us) {
            return Wait::WouldBlock;
        }
        left = deadline_us - now;
    }
    Waiter* waiter = nullptr;
    for (Waiter& w : lib_.waiters_) {
        if (w.task == 0) {
            waiter = &w;
            break;
        }
    }
    const u32 task = e.this_task();
    if (waiter == nullptr || task == 0) {
        if (waiter == nullptr && !lib_.waiters_full_logged_) {
            lib_.waiters_full_logged_ = true;
            LogLine().text("bsdsocket: too many tasks waiting").send();
        }
        return Wait::WouldBlock;
    }
    *waiter = Waiter{task, on};
    // A signal the caller waits for is its own, also when it is a break
    // signal.
    const u32 break_mask = opener_->break_mask & ~extra_signals;
    NativeWait slept;
    const bool waited = e.wait_native(break_mask | extra_signals, left, slept);
    // A task removed in its sleep has had its slot taken back already.
    if (waiter->task == task) {
        *waiter = Waiter{};
    }
    const bool gone = !waited && (native::run_ended(m_) || e.this_task() != task);
    if (gone || !alive()) {
        if (on.lookups != 0) {
            sock::lookup_abandon(on.lookup);
        }
        return gone ? Wait::Gone : Wait::Closed;
    }
    if (!waited) {
        return Wait::WouldBlock;
    }
    if ((slept.signals & break_mask) != 0) {
        return Wait::Interrupted;
    }
    got_signals = slept.signals & extra_signals;
    return Wait::Ready;
}

void BsdNatives::open(void* ctx, Machine& m) {
    native::set_result(m, lib_of(ctx).open_base());
}

void BsdNatives::close(void* ctx, Machine& m) {
    BsdSocket& lib = lib_of(ctx);
    if (Opener* o = lib.opener_at(native::guest_address(m, m.cpu.a[6]))) {
        lib.close_base(*o, false);
    }
    native::set_result(m, 0);
}

// The library stays for as long as the system runs.
void BsdNatives::expunge(void*, Machine& m) {
    native::set_result(m, 0);
}

void BsdNatives::refuse(void* ctx, Machine& m, u32 offset, Result kind) {
    BsdSocket& lib = lib_of(ctx);
    const u32 index = offset / ndk::LIB_VECTSIZE - 1;
    const bool first = (lib.called_[index / 64] & (u64{1} << (index % 64))) == 0;
    Call c(lib, m, offset, kind);
    if (first) {
        LogLine().text("bsdsocket: ").text(name_of(offset)).text(" is not supported").send();
    }
    if (!c.ok()) {
        return;
    }
    switch (kind) {
    case Result::Long: c.fail(bsd::kENOSYS); break;
    case Result::Pointer: c.fail_null(bsd::kENOSYS); break;
    case Result::None: c.set_errno(bsd::kENOSYS); break;
    }
}

void BsdNatives::not_yet(void* ctx, Machine& m, u32 offset) {
    refuse(ctx, m, offset, Result::Long);
}

void BsdNatives::getdtablesize(void* ctx, Machine& m) {
    Call c(lib_of(ctx), m, lvo::getdtablesize);
    if (c.ok()) {
        c.result(c.opener().table_size);
    }
}

void BsdNatives::Errno(void* ctx, Machine& m) {
    Call c(lib_of(ctx), m, lvo::Errno);
    if (c.ok()) {
        c.result(static_cast<u32>(c.opener().errno_value));
    }
}

void BsdNatives::SetErrnoPtr(void* ctx, Machine& m) {
    Call c(lib_of(ctx), m, lvo::SetErrnoPtr, Result::None);
    const u32 size = c.ok() ? c.d(0) : 0;
    if (size == 1 || size == 2 || size == 4) {
        c.opener().errno_ptr = c.a(0);
        c.opener().errno_size = size;
    }
}

// Returns 0, or the position of the first tag that cannot be honoured,
// counted from 1 without the control tags.
void BsdNatives::SocketBaseTagList(void* ctx, Machine& m) {
    Call c(lib_of(ctx), m, lvo::SocketBaseTagList);
    if (!c.ok()) {
        return;
    }
    Opener& o = c.opener();
    u32 item = c.a(0);
    u32 position = 0;
    for (u32 step = 0; step < kMaxTags; ++step) {
        u32 tag = 0;
        if (!c.get_long(item, tag)) {
            c.result(position + 1);
            return;
        }
        if (tag == 0) {  // TAG_DONE
            c.result(0);
            return;
        }
        u32 data = 0;
        if (tag != 1 && !c.get_long(item + 4, data)) {  // TAG_IGNORE has none
            c.result(position + 1);
            return;
        }
        if (tag == 1) {
            item += 8;
        } else if (tag == 2) {  // TAG_MORE
            item = data;
        } else if (tag == 3) {  // TAG_SKIP
            item += 8 * (data + 1);
        } else {
            ++position;
            const u32 code = bsd::sbtm_code(tag);
            const bool by_ref = bsd::sbtm_ref(tag);
            const u32 where = by_ref ? data : item + 4;
            bool done = false;
            if ((tag & bsd::kTagUser) == 0) {
                done = false;
            } else if (code == bsd::kSbtcGetBytesReceived || code == bsd::kSbtcGetBytesSent) {
                if (by_ref && !bsd::sbtm_set(tag)) {
                    const sock::Summary s = sock::summary();
                    const u64 bytes =
                        code == bsd::kSbtcGetBytesReceived ? s.bytes_in : s.bytes_out;
                    done = c.put_long(where, static_cast<u32>(bytes >> 32)) &&
                           c.put_long(where + 4, static_cast<u32>(bytes));
                }
            } else {
                u32 value = 0;
                if (c.get_long(where, value)) {
                    if (bsd::sbtm_set(tag)) {
                        done = write_tag(c, o, code, value);
                    } else if (code == bsd::kSbtcErrnostrptr) {
                        done = c.put_long(
                            where, c.lib().errno_string(static_cast<i32>(value)));
                    } else if (code == bsd::kSbtcHerrnostrptr) {
                        done = c.put_long(
                            where, c.lib().herrno_string(static_cast<i32>(value)));
                    } else if (code == bsd::kSbtcIoerrnostrptr ||
                               code == bsd::kSbtcS2errnostrptr ||
                               code == bsd::kSbtcS2werrnostrptr) {
                        done = c.put_long(where, c.lib().unknown_string_);
                    } else if (code == bsd::kSbtcReleasestrptr) {
                        done = c.put_long(where, c.lib().release_string_);
                    } else {
                        u32 out = 0;
                        done = read_tag(o, code, out) && c.put_long(where, out);
                    }
                }
            }
            if (!done) {
                c.result(position);
                return;
            }
            item += 8;
        }
    }
    c.result(position + 1);
}

}

bool BsdSocket::init(Machine& m, Exec& exec) {
    for (Opener& o : openers_) {
        o = Opener{};
    }
    for (SocketState& s : states_) {
        s = SocketState{};
    }
    for (Waiter& w : waiters_) {
        w = Waiter{};
    }
    for (u32& r : retired_) {
        r = 0;
    }
    for (bsdsock::Released& r : released_) {
        r = bsdsock::Released{};
    }
    for (u64& word : called_) {
        word = 0;
    }
    waiters_full_logged_ = false;
    retired_next_ = 0;
    next_unique_ = 65536;
    releases_ = 0;
    base_ = 0;
    m_ = &m;
    exec_ = &exec;
    // The hooks come first: a library already listed cannot be taken back.
    if (!write_strings() || !exec.add_program_end_hook(program_ended, this)) {
        return false;
    }
    exec.set_task_end_hook(task_ended, this);
    const u32 base = exec.make_native_library(kName, kHombreLibVersion, kVectorTable,
                                              bsdsock::kVectors, this);
    if (base == 0) {
        return false;
    }
    Bus b(m);
    b.w16(base + ndk::LIB_REVISION, 0);
    b.w32(base + ndk::LIB_IDSTRING, id_string_);
    if (!b.ok()) {
        return false;
    }
    base_ = base;
    LogLine().text("bsdsocket: ready").send();
    return true;
}

bool BsdSocket::write_strings() {
    const u32 block = exec_->alloc_mem(kStringBytes, ndk::MEMF_PUBLIC);
    if (block == 0) {
        return false;
    }
    Bus b(*m_);
    u32 used = 0;
    bool fits = true;
    const auto put = [&](const char* text) -> u32 {
        const u32 at = block + used;
        for (u32 i = 0;; ++i) {
            if (used == kStringBytes) {
                fits = false;
                return 0;
            }
            b.w8(block + used++, static_cast<u8>(text[i]));
            if (text[i] == '\0') {
                return at;
            }
        }
    };
    id_string_ = put(kIdString);
    release_string_ = put(kRelease);
    unknown_string_ = put("Unknown error");
    for (u32 i = 0; i < kErrnoStrings; ++i) {
        errno_strings_[i] = put(net::netdb::errno_text(static_cast<i32>(i)));
    }
    // h_errno codes start at -1, the address-info codes go down from 0.
    for (u32 i = 0; i < kHerrnoStrings; ++i) {
        herrno_strings_[i] = put(net::netdb::herrno_text(static_cast<i32>(i) - 1));
    }
    for (u32 i = 0; i < kGaiStrings; ++i) {
        gai_strings_[i] = put(net::netdb::gai_text(-static_cast<i32>(i)));
    }
    return fits && b.ok();
}

u32 BsdSocket::errno_string(i32 code) const {
    return code >= 0 && static_cast<u32>(code) < kErrnoStrings ? errno_strings_[code]
                                                                : unknown_string_;
}

u32 BsdSocket::herrno_string(i32 code) const {
    return code >= -1 && code < static_cast<i32>(kHerrnoStrings) - 1 ? herrno_strings_[code + 1]
                                                                      : unknown_string_;
}

u32 BsdSocket::gai_string(i32 code) const {
    return code <= 0 && code > -static_cast<i32>(kGaiStrings) ? gai_strings_[-code]
                                                              : unknown_string_;
}

Opener* BsdSocket::opener_at(u32 base) {
    for (Opener& o : openers_) {
        if (base != 0 && o.base == base) {
            return &o;
        }
    }
    return nullptr;
}

u32 BsdSocket::open_base() {
    u32 memory = 0;
    {
        // The base is the library's memory, not the program's: it must outlast
        // a program that ends without closing it.
        const InternalCall own(*exec_);
        memory = exec_->alloc_mem(kCloneBytes, ndk::MEMF_PUBLIC | ndk::MEMF_CLEAR);
    }
    if (memory == 0) {
        return 0;
    }
    // The slot is taken only now, as a patch on AllocMem may itself have
    // opened the library, and what such a patch returns is checked.
    Opener* o = nullptr;
    for (Opener& candidate : openers_) {
        if (candidate.base == 0) {
            o = &candidate;
            break;
        }
    }
    if (o == nullptr || !bsdsock::guest_span_ok(memory, kCloneBytes, m_->mem.ram_size)) {
        LogLine().text("bsdsocket: no room for another opener").send();
        const InternalCall own(*exec_);
        exec_->free_mem(memory, kCloneBytes);
        return 0;
    }
    const u32 base = memory + kBaseAt;
    Bus b(*m_);
    for (u32 n = 1; n <= bsdsock::kVectors; ++n) {
        const u32 offset = n * ndk::LIB_VECTSIZE;
        native::put_jump_vector(b, base, offset, base_ - offset);
    }
    b.w8(base + ndk::LN_TYPE, ndk::NT_LIBRARY);
    b.w32(base + ndk::LN_NAME, b.r32(base_ + ndk::LN_NAME));
    b.w8(base + ndk::LIB_FLAGS, ndk::LIBF_SUMUSED | ndk::LIBF_CHANGED);
    b.w16(base + ndk::LIB_NEGSIZE, kNegBytes);
    b.w16(base + ndk::LIB_POSSIZE, kPosBytes);
    b.w16(base + ndk::LIB_VERSION, kHombreLibVersion);
    b.w16(base + ndk::LIB_REVISION, 0);
    b.w32(base + ndk::LIB_IDSTRING, id_string_);
    b.w16(base + ndk::LIB_OPENCNT, 1);
    b.w16(base_ + ndk::LIB_OPENCNT, b.r16(base_ + ndk::LIB_OPENCNT) + 1);
    m_->jit->memory_written(memory, kCloneBytes);
    if (!b.ok()) {
        return 0;
    }
    const u32 generation = o->generation;
    *o = Opener{};
    o->generation = generation;
    o->base = base;
    o->memory = memory;
    o->task = exec_->this_task();
    o->program = exec_->program_of(o->task);
    o->break_mask = ndk::SIGBREAKF_CTRL_C;
    o->log_facility = bsd::kLogUser;
    return base;
}

void BsdSocket::close_base(Opener& o, bool retire) {
    for (u32 fd = 0; fd < bsdsock::kMaxTable; ++fd) {
        close_descriptor(o, fd);
    }
    const u8 index = static_cast<u8>(&o - openers_);
    for (SocketState& s : states_) {
        s.async_opener = s.async_opener == index ? bsdsock::kNoOpener : s.async_opener;
        s.event_opener = s.event_opener == index ? bsdsock::kNoOpener : s.event_opener;
    }
    for (bsdsock::Released& r : released_) {
        r.owner = r.owner == index ? bsdsock::kNoOpener : r.owner;
    }
    const u32 memory = o.memory;
    u32 addrinfo[bsdsock::kMaxAddrinfoBlocks];
    u32 bytes[bsdsock::kMaxAddrinfoBlocks];
    std::memcpy(addrinfo, o.addrinfo, sizeof addrinfo);
    std::memcpy(bytes, o.addrinfo_bytes, sizeof bytes);
    // The opener goes first: freeing may run a patch, which must find no base
    // half closed.
    const u32 generation = o.generation + 1;
    o = Opener{};
    o.generation = generation;
    Bus b(*m_);
    const u32 count = b.r16(base_ + ndk::LIB_OPENCNT);
    if (count != 0) {
        b.w16(base_ + ndk::LIB_OPENCNT, count - 1);
    }
    const InternalCall own(*exec_);
    for (u32 i = 0; i < bsdsock::kMaxAddrinfoBlocks; ++i) {
        if (addrinfo[i] != 0) {
            exec_->free_mem(addrinfo[i], bytes[i]);
        }
    }
    if (!retire) {
        exec_->free_mem(memory, kCloneBytes);
        return;
    }
    const u32 oldest = retired_[retired_next_];
    retired_[retired_next_] = memory;
    retired_next_ = (retired_next_ + 1) % bsdsock::kRetiredBases;
    if (oldest != 0) {
        exec_->free_mem(oldest, kCloneBytes);
    }
}

bool BsdSocket::close_descriptor(Opener& o, u32 fd) {
    const sock::Handle h = o.table[fd];
    if (h.generation == 0) {
        return false;
    }
    o.table[fd] = sock::Handle{};
    sock::release(h);
    return true;
}

SocketState& BsdSocket::state_of(sock::Handle h) {
    SocketState& s = states_[h.index % sock::kMaxSockets];
    if (s.generation != h.generation) {
        s = SocketState{};
        s.generation = h.generation;
    }
    return s;
}

void BsdSocket::poll() {
    if (base_ == 0 || !sock::changes_waiting()) {
        return;
    }
    const sock::Changes changes = sock::take_changes();
    for (const Waiter& w : waiters_) {
        if (w.task != 0 && w.on.meets(changes)) {
            exec_->wake_native(w.task);
        }
    }
    // After the waiters: signalling is a gate, and a patch on it may call in.
    signal_socket_events(changes);
}

namespace {

// The signals one poll sends, gathered so that each task gets one.
struct Signals {
    static constexpr u32 kMost = 64;
    u32 tasks[kMost];
    u32 masks[kMost];
    u32 count = 0;

    void add(u32 task, u32 mask) {
        if (task == 0 || mask == 0) {
            return;
        }
        for (u32 i = 0; i < count; ++i) {
            if (tasks[i] == task) {
                masks[i] |= mask;
                return;
            }
        }
        if (count < kMost) {
            tasks[count] = task;
            masks[count++] = mask;
        }
    }
};

// The events of a socket whose readiness went from was to now. What can be
// read or accepted is told at every arrival, the rest when it begins.
u32 events_of(u32 was, u32 now) {
    const u32 begun = now & ~was;
    u32 events = 0;
    events |= (now & sock::kCanRead) != 0 ? bsd::kFdRead : 0;
    events |= (now & sock::kCanAccept) != 0 ? bsd::kFdAccept : 0;
    events |= (begun & sock::kCanWrite) != 0 ? bsd::kFdWrite : 0;
    events |= (begun & sock::kConnected) != 0 ? bsd::kFdConnect : 0;
    events |= (begun & sock::kPeerClosed) != 0 ? bsd::kFdClose : 0;
    events |= (begun & sock::kHasError) != 0 ? bsd::kFdError : 0;
    return events;
}

}

void BsdSocket::signal_socket_events(const sock::Changes& changes) {
    Signals signals;
    for (u32 i = 0; i < sock::kMaxSockets; ++i) {
        if ((changes.sockets[i / 64] & (u64{1} << (i % 64))) == 0) {
            continue;
        }
        SocketState& s = states_[i];
        const sock::Handle h{static_cast<u16>(i), s.generation};
        if ((!s.async && s.event_mask == 0) || !sock::valid(h)) {
            continue;
        }
        const u32 ready = sock::readiness(h);
        const u32 events = events_of(s.last_ready, ready);
        s.last_ready = ready;
        if ((events & s.event_mask) != 0 && s.event_opener < bsdsock::kMaxOpeners) {
            s.events |= events & s.event_mask;
            const Opener& o = openers_[s.event_opener];
            signals.add(o.base != 0 ? o.task : 0, o.sigevent_mask);
        }
        if (events != 0 && s.async && s.async_opener < bsdsock::kMaxOpeners) {
            const Opener& o = openers_[s.async_opener];
            if (o.base != 0) {
                signals.add(s.owner_task != 0 ? s.owner_task : o.task, o.sigio_mask);
            }
        }
    }
    if (changes.addresses) {
        for (const Opener& o : openers_) {
            signals.add(o.base != 0 ? o.task : 0, o.address_mask);
        }
    }
    for (u32 i = 0; i < signals.count; ++i) {
        exec_->signal_task(signals.tasks[i], signals.masks[i]);
    }
}

void BsdSocket::close_left_open(u32 task) {
    if (task == 0) {
        return;
    }
    for (Opener& o : openers_) {
        if (o.base != 0 && o.task == task) {
            close_base(o, true);
        }
    }
}

void BsdSocket::task_ended(void* ctx, u32 task, bool) {
    BsdSocket& lib = *static_cast<BsdSocket*>(ctx);
    // A task removed in its sleep never comes back to end its wait.
    for (Waiter& w : lib.waiters_) {
        if (w.task == task) {
            if (w.on.lookups != 0) {
                sock::lookup_abandon(w.on.lookup);
            }
            w = Waiter{};
        }
    }
    lib.close_left_open(task);
}

void BsdSocket::program_ended(void* ctx, u32 program) {
    BsdSocket& lib = *static_cast<BsdSocket*>(ctx);
    for (Opener& o : lib.openers_) {
        if (o.base != 0 && program != 0 && o.program == program) {
            lib.close_base(o, true);
        }
    }
}

}
