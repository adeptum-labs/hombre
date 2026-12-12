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

// Address text, the databases of services, protocols and networks, the host's
// own name and address, and the log.

#include "bsdsocket_internal.hpp"

#include "../../net/inet_text.hpp"
#include "../../net/netdb_table.hpp"

namespace hombre::bsdsock {

namespace {

using net::netdb::Network;
using net::netdb::Protocol;
using net::netdb::Service;
namespace sock = net::sock;
namespace text = net::text;

constexpr u32 kStringBytes = 256;
constexpr u32 kSyslogChars = 200;
constexpr u32 kSyslogLineBytes = 512;
constexpr u32 kMaxArguments = 16;
constexpr u32 kMaxLinesPerSecond = 20;
constexpr u32 kMaxStringChars = 128;

// Reads the string the program named. False for a null or unreadable pointer;
// a string that is too long is cut to the buffer and is still used.
bool read_string(Call& c, u32 addr, char (&out)[kStringBytes]) {
    return addr != 0 && c.get_string(addr, out, kStringBytes) != bsd::kEFAULT;
}

bool read_optional_string(Call& c, u32 addr, char (&out)[kStringBytes],
                          const char*& value) {
    if (addr == 0) {
        value = nullptr;
        return true;
    }
    if (!read_string(c, addr, out)) {
        c.fail_null(bsd::kEFAULT);
        return false;
    }
    value = out;
    return true;
}

u32 string_length(const char* s) {
    u32 length = 0;
    while (s[length] != '\0') {
        ++length;
    }
    return length;
}

// One database entry in the opener's scratch area: the structure at the
// start, then its alias array and its strings.
class GuestBlock {
public:
    GuestBlock(Call& c, u32 offset, u32 bytes) : bytes_(bytes) {
        const u32 scratch = c.scratch();
        if (scratch != 0) {
            base_ = scratch + offset;
            block_ = c.out_span(base_, bytes_);
        }
        for (u32 i = 0; block_ != nullptr && i < bytes_; ++i) {
            block_[i] = 0;
        }
    }

    bool ok() const { return block_ != nullptr; }
    u32 base() const { return base_; }
    u32 at(u32 offset) const { return base_ + offset; }

    void word(u32 offset, u32 value) {
        u8* const p = block_ + offset;
        p[0] = static_cast<u8>(value >> 24);
        p[1] = static_cast<u8>(value >> 16);
        p[2] = static_cast<u8>(value >> 8);
        p[3] = static_cast<u8>(value);
    }

    // Copies s at used, addresses it and moves used past it.
    bool string(u32& used, const char* s, u32& addr) {
        const u32 length = string_length(s);
        if (used + length + 1 > bytes_) {
            return false;
        }
        addr = base_ + used;
        for (u32 i = 0; i < length; ++i) {
            block_[used + i] = static_cast<u8>(s[i]);
        }
        block_[used + length] = 0;
        used += length + 1;
        return true;
    }

private:
    u32 base_ = 0;
    u32 bytes_;
    u8* block_ = nullptr;
};

u32 write_servent(Call& c, const Service& service) {
    GuestBlock block(c, kServentAt, kProtoentAt - kServentAt);
    if (!block.ok()) {
        return 0;
    }
    u32 used = bsd::servent::kSize + 4 * 4;
    u32 name = 0;
    u32 proto = 0;
    u32 aliases[3] = {};
    if (!block.string(used, service.name, name)) {
        return 0;
    }
    for (u32 i = 0; i < 3 && service.aliases[i] != nullptr; ++i) {
        if (!block.string(used, service.aliases[i], aliases[i])) {
            return 0;
        }
    }
    if (!block.string(used, service.proto, proto)) {
        return 0;
    }
    block.word(bsd::servent::kName, name);
    block.word(bsd::servent::kAliases, block.at(bsd::servent::kSize));
    block.word(bsd::servent::kPort, service.port);
    block.word(bsd::servent::kProto, proto);
    const u32 alias_at = bsd::servent::kSize;
    for (u32 i = 0; i < 3; ++i) {
        block.word(alias_at + 4 * i, aliases[i]);
    }
    block.word(alias_at + 12, 0);
    return block.base();
}

u32 write_protoent(Call& c, const Protocol& protocol) {
    GuestBlock block(c, kProtoentAt, kNetentAt - kProtoentAt);
    if (!block.ok()) {
        return 0;
    }
    u32 used = bsd::protoent::kSize + 3 * 4;
    u32 name = 0;
    u32 aliases[2] = {};
    if (!block.string(used, protocol.name, name)) {
        return 0;
    }
    for (u32 i = 0; i < 2 && protocol.aliases[i] != nullptr; ++i) {
        if (!block.string(used, protocol.aliases[i], aliases[i])) {
            return 0;
        }
    }
    block.word(bsd::protoent::kName, name);
    block.word(bsd::protoent::kAliases, block.at(bsd::protoent::kSize));
    block.word(bsd::protoent::kProto, static_cast<u32>(protocol.number));
    const u32 alias_at = bsd::protoent::kSize;
    block.word(alias_at, aliases[0]);
    block.word(alias_at + 4, aliases[1]);
    block.word(alias_at + 8, 0);
    return block.base();
}

u32 write_netent(Call& c, const Network& network) {
    GuestBlock block(c, kNetentAt, kNtoaAt - kNetentAt);
    if (!block.ok()) {
        return 0;
    }
    u32 used = bsd::netent::kSize + 3 * 4;
    u32 name = 0;
    u32 aliases[2] = {};
    if (!block.string(used, network.name, name)) {
        return 0;
    }
    for (u32 i = 0; i < 2 && network.aliases[i] != nullptr; ++i) {
        if (!block.string(used, network.aliases[i], aliases[i])) {
            return 0;
        }
    }
    block.word(bsd::netent::kName, name);
    block.word(bsd::netent::kAliases, block.at(bsd::netent::kSize));
    block.word(bsd::netent::kAddrtype, bsd::kAfInet);
    block.word(bsd::netent::kNet, network.number);
    const u32 alias_at = bsd::netent::kSize;
    block.word(alias_at, aliases[0]);
    block.word(alias_at + 4, aliases[1]);
    block.word(alias_at + 8, 0);
    return block.base();
}

void entry_result(Call& c, u32 entry) {
    if (entry == 0) {
        c.fail_null(bsd::kENOBUFS);
        return;
    }
    c.result(entry);
}

// The text one syslog line holds, cut at the length the log takes.
struct SyslogText {
    char chars[kSyslogChars + 1];
    u32 length = 0;

    void put(char ch) {
        if (length < kSyslogChars) {
            chars[length++] = ch;
        }
    }

    void pad(char ch, u32 count) {
        while (count-- != 0) {
            put(ch);
        }
    }
};

// The LONG arguments of a format, read where the program put them.
struct Arguments {
    Call& c;
    u32 addr;
    u32 used = 0;

    // 0 with the value read, 1 once the sixteen are spent, -1 when the
    // pointer names no memory.
    int next(u32& value) {
        if (addr == 0) {
            return -1;
        }
        if (used == kMaxArguments) {
            return 1;
        }
        if (!c.get_long(addr + 4 * used, value)) {
            return -1;
        }
        ++used;
        return 0;
    }
};

void put_text(SyslogText& out, const char* s, u32 length, bool left, u32 width) {
    const u32 pad = width > length ? width - length : 0;
    if (!left) {
        out.pad(' ', pad);
    }
    for (u32 i = 0; i < length; ++i) {
        out.put(s[i]);
    }
    if (left) {
        out.pad(' ', pad);
    }
}

void put_number(SyslogText& out, bool negative, const char* digits, u32 count, bool left,
                bool zero, u32 width) {
    const u32 total = count + (negative ? 1 : 0);
    const u32 pad = width > total ? width - total : 0;
    if (!left && !zero) {
        out.pad(' ', pad);
    }
    if (negative) {
        out.put('-');
    }
    if (!left && zero) {
        out.pad('0', pad);
    }
    for (u32 i = count; i-- > 0;) {
        out.put(digits[i]);
    }
    if (left) {
        out.pad(' ', pad);
    }
}

// Formats the line's text as 32-bit printf does, taking every argument as a
// LONG. False when the argument pointer names no memory.
bool format_text(Call& c, const char* format, u32 args_addr, SyslogText& out) {
    Arguments arguments{c, args_addr};
    for (const char* p = format; *p != '\0'; ++p) {
        if (*p != '%') {
            out.put(*p);
            continue;
        }
        ++p;
        bool left = false;
        bool zero = false;
        for (;;) {
            if (*p == '-') {
                left = true;
                ++p;
            } else if (*p == '0') {
                zero = true;
                ++p;
            } else {
                break;
            }
        }
        u32 width = 0;
        while (*p >= '0' && *p <= '9') {
            width = width * 10 + static_cast<u32>(*p - '0');
            if (width > kSyslogChars) {
                width = kSyslogChars;
            }
            ++p;
        }
        u32 precision = 0xFFFFFFFF;
        if (*p == '.') {
            ++p;
            precision = 0;
            while (*p >= '0' && *p <= '9') {
                precision = precision * 10 + static_cast<u32>(*p - '0');
                if (precision > kSyslogChars) {
                    precision = kSyslogChars;
                }
                ++p;
            }
        }
        if (*p == 'l' || *p == 'h') {
            ++p;
        }
        const char conversion = *p;
        if (conversion == '\0') {
            break;
        }
        if (conversion == '%') {
            out.put('%');
            continue;
        }
        if (conversion == 'm') {
            const char* message = net::netdb::errno_text(c.opener().errno_value);
            put_text(out, message, string_length(message), left, width);
            continue;
        }
        u32 value = 0;
        const int got = arguments.next(value);
        if (got < 0) {
            return false;
        }
        if (got > 0) {
            break;
        }
        switch (conversion) {
        case 'd':
        case 'i':
        case 'u':
        case 'x':
        case 'X':
        case 'o': {
            const bool is_signed = conversion == 'd' || conversion == 'i';
            bool negative = false;
            u32 magnitude = value;
            if (is_signed && static_cast<i32>(value) < 0) {
                negative = true;
                magnitude = 0u - value;
            }
            const u32 base = conversion == 'o' ? 8
                            : (conversion == 'x' || conversion == 'X') ? 16
                                                                       : 10;
            const char first_letter = conversion == 'X' ? 'A' : 'a';
            char digits[32];
            u32 count = 0;
            do {
                const u32 digit = magnitude % base;
                digits[count++] = static_cast<char>(
                    digit < 10 ? '0' + digit : first_letter + (digit - 10));
                magnitude /= base;
            } while (magnitude != 0);
            put_number(out, negative, digits, count, left, zero, width);
            break;
        }
        case 'c': {
            const u32 pad = width > 1 ? width - 1 : 0;
            if (!left) {
                out.pad(' ', pad);
            }
            out.put(static_cast<char>(value & 0xFF));
            if (left) {
                out.pad(' ', pad);
            }
            break;
        }
        case 's': {
            char string[kMaxStringChars + 1] = {};
            const char* shown = string;
            u32 length = 0;
            if (value == 0) {
                shown = "(bad)";
                length = 5;
            } else if (c.get_string(value, string, kMaxStringChars + 1) == bsd::kEFAULT) {
                shown = "(bad)";
                length = 5;
            } else {
                length = string_length(string);
                if (precision != 0xFFFFFFFF && length > precision) {
                    length = precision;
                }
            }
            put_text(out, shown, length, left, width);
            break;
        }
        case 'p': {
            char digits[8];
            u32 count = 0;
            u32 rest = value;
            do {
                digits[count++] = "0123456789abcdef"[rest & 0xF];
                rest >>= 4;
            } while (rest != 0);
            const u32 total = count + 2;
            const u32 pad = width > total ? width - total : 0;
            if (!left) {
                out.pad(' ', pad);
            }
            out.put('0');
            out.put('x');
            for (u32 i = count; i-- > 0;) {
                out.put(digits[i]);
            }
            if (left) {
                out.pad(' ', pad);
            }
            break;
        }
        default: out.put(conversion); break;
        }
    }
    return true;
}

// No byte of the line may start another one or reach beyond plain text.
void sanitize(SyslogText& text) {
    for (u32 i = 0; i < text.length; ++i) {
        const u8 ch = static_cast<u8>(text.chars[i]);
        if (ch < 0x20 || ch > 0x7E) {
            text.chars[i] = '?';
        }
    }
    text.chars[text.length] = '\0';
}

bool read_tag(Call& c, char (&tag)[kStringBytes]) {
    const u32 at = c.opener().log_tag_ptr;
    if (at == 0 || c.get_string(at, tag, kStringBytes) == bsd::kEFAULT) {
        tag[0] = '\0';
        return false;
    }
    for (u32 i = 0; tag[i] != '\0'; ++i) {
        const u8 ch = static_cast<u8>(tag[i]);
        if (ch < 0x20 || ch > 0x7E) {
            tag[i] = '?';
        }
    }
    return tag[0] != '\0';
}

void append(char* line, u32& used, const char* s) {
    while (*s != '\0' && used + 1 < kSyslogLineBytes) {
        line[used++] = *s++;
    }
}

void emit_line(const char* tag, const SyslogText& text) {
    char line[kSyslogLineBytes];
    u32 used = 0;
    append(line, used, "syslog: ");
    if (tag != nullptr) {
        append(line, used, tag);
        append(line, used, ": ");
    }
    append(line, used, text.chars);
    line[used] = '\0';
    if (g_log != nullptr) {
        g_log(line);
    }
}

void emit_dropped(u32 count) {
    char digits[12] = {};
    format_u64(digits, sizeof digits, count, 10);
    char line[kSyslogLineBytes];
    u32 used = 0;
    append(line, used, "syslog: ");
    append(line, used, digits);
    append(line, used, " lines dropped");
    line[used] = '\0';
    if (g_log != nullptr) {
        g_log(line);
    }
}

// The lines one second takes, shared by every base of the library, and the
// ones dropped since the last line that passed.
struct SyslogRate {
    u64 second = ~u64{0};
    u32 lines = 0;
    u32 dropped = 0;
};

SyslogRate g_syslog_rate;

}

void BsdNatives::Inet_NtoA(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::Inet_NtoA, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    const u32 scratch = c.scratch();
    if (scratch == 0) {
        return;
    }
    const u32 at = scratch + kNtoaAt;
    u8* const out = c.out_span(at, 16);
    if (out == nullptr) {
        return;
    }
    char dotted[16];
    const u32 length = text::format_dotted(c.d(0), dotted);
    for (u32 i = 0; i <= length; ++i) {
        out[i] = static_cast<u8>(dotted[i]);
    }
    c.result(at);
}

void BsdNatives::inet_addr(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::inet_addr);
    if (!c.ok()) {
        return;
    }
    char dotted[kStringBytes];
    if (!read_string(c, c.a(0), dotted)) {
        c.fail(bsd::kEFAULT);
        return;
    }
    u32 address = 0;
    c.result(text::parse_inet_aton(dotted, address) ? address : 0xFFFFFFFFu);
}

void BsdNatives::Inet_LnaOf(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::Inet_LnaOf);
    if (c.ok()) {
        c.result(text::lna_of(c.d(0)));
    }
}

void BsdNatives::Inet_NetOf(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::Inet_NetOf);
    if (c.ok()) {
        c.result(text::net_of(c.d(0)));
    }
}

void BsdNatives::Inet_MakeAddr(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::Inet_MakeAddr);
    if (c.ok()) {
        c.result(text::make_addr(c.d(0), c.d(1)));
    }
}

void BsdNatives::inet_network(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::inet_network);
    if (!c.ok()) {
        return;
    }
    char dotted[kStringBytes];
    if (!read_string(c, c.a(0), dotted)) {
        c.fail(bsd::kEFAULT);
        return;
    }
    c.result(text::parse_inet_network(dotted));
}

void BsdNatives::getnetbyname(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getnetbyname, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    char name[kStringBytes];
    if (!read_string(c, c.a(0), name)) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    const Network* network = net::netdb::find_network(name);
    if (network == nullptr) {
        c.fail_null(0);
        return;
    }
    entry_result(c, write_netent(c, *network));
}

void BsdNatives::getnetbyaddr(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getnetbyaddr, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    const Network* network =
        net::netdb::find_network_number(c.d(0), static_cast<i32>(c.d(1)));
    if (network == nullptr) {
        c.fail_null(0);
        return;
    }
    entry_result(c, write_netent(c, *network));
}

void BsdNatives::getservbyname(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getservbyname, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    char name[kStringBytes];
    if (!read_string(c, c.a(0), name)) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    char proto_text[kStringBytes];
    const char* proto = nullptr;
    if (!read_optional_string(c, c.a(1), proto_text, proto)) {
        return;
    }
    const Service* service = net::netdb::find_service(name, proto);
    if (service == nullptr) {
        c.fail_null(0);
        return;
    }
    entry_result(c, write_servent(c, *service));
}

void BsdNatives::getservbyport(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getservbyport, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    char proto_text[kStringBytes];
    const char* proto = nullptr;
    if (!read_optional_string(c, c.a(0), proto_text, proto)) {
        return;
    }
    const Service* service =
        net::netdb::find_service_port(static_cast<u16>(c.d(0)), proto);
    if (service == nullptr) {
        c.fail_null(0);
        return;
    }
    entry_result(c, write_servent(c, *service));
}

void BsdNatives::getprotobyname(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getprotobyname, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    char name[kStringBytes];
    if (!read_string(c, c.a(0), name)) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    const Protocol* protocol = net::netdb::find_protocol(name);
    if (protocol == nullptr) {
        c.fail_null(0);
        return;
    }
    entry_result(c, write_protoent(c, *protocol));
}

void BsdNatives::getprotobynumber(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getprotobynumber, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    const Protocol* protocol = net::netdb::find_protocol_number(static_cast<i32>(c.d(0)));
    if (protocol == nullptr) {
        c.fail_null(0);
        return;
    }
    entry_result(c, write_protoent(c, *protocol));
}

void BsdNatives::vsyslog(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::vsyslog, Result::None);
    if (!c.ok()) {
        return;
    }
    const u32 priority = c.d(0) & bsd::kLogPrimask;
    if ((c.opener().log_mask & bsd::log_mask(priority)) == 0) {
        return;
    }
    char format[kStringBytes];
    if (c.a(0) == 0 || c.get_string(c.a(0), format, kStringBytes) == bsd::kEFAULT) {
        return;
    }
    SyslogText text;
    if (!format_text(c, format, c.a(1), text)) {
        return;
    }
    sanitize(text);
    char tag[kStringBytes];
    const bool tagged = read_tag(c, tag);
    const u64 second = c.exec().now_us() / 1000000;
    if (g_syslog_rate.second != second) {
        g_syslog_rate.second = second;
        g_syslog_rate.lines = 0;
    }
    if (g_syslog_rate.lines >= kMaxLinesPerSecond) {
        ++g_syslog_rate.dropped;
        return;
    }
    ++g_syslog_rate.lines;
    if (g_syslog_rate.dropped != 0) {
        const u32 dropped = g_syslog_rate.dropped;
        g_syslog_rate.dropped = 0;
        emit_dropped(dropped);
    }
    emit_line(tagged ? tag : nullptr, text);
}

void BsdNatives::gethostname(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::gethostname);
    if (!c.ok()) {
        return;
    }
    const i32 capacity = c.sd(0);
    if (capacity <= 0) {
        c.fail(bsd::kEINVAL);
        return;
    }
    const char* const name = sock::host_name();
    u32 length = string_length(name);
    const u32 room = static_cast<u32>(capacity) - 1;
    if (length > room) {
        length = room;
    }
    if (c.a(0) == 0) {
        c.fail(bsd::kEFAULT);
        return;
    }
    u8* const out = c.out_span(c.a(0), length + 1);
    if (out == nullptr) {
        return;
    }
    for (u32 i = 0; i < length; ++i) {
        out[i] = static_cast<u8>(name[i]);
    }
    out[length] = 0;
    c.result(0);
}

void BsdNatives::gethostid(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::gethostid);
    if (!c.ok()) {
        return;
    }
    const u32 address = sock::primary_address();
    c.result(address != 0 ? address : bsd::kInaddrLoopback);
}

void BsdNatives::setnetent(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::setnetent, Result::None);
    if (c.ok()) {
        c.opener().next_network = 0;
    }
}

void BsdNatives::endnetent(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::endnetent, Result::None);
    if (c.ok()) {
        c.opener().next_network = 0;
    }
}

void BsdNatives::getnetent(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getnetent, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    u32& next = c.opener().next_network;
    if (next >= net::netdb::kNetworkCount) {
        c.fail_null(0);
        return;
    }
    ++next;
    entry_result(c, write_netent(c, net::netdb::kNetworks[next - 1]));
}

void BsdNatives::setprotoent(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::setprotoent, Result::None);
    if (c.ok()) {
        c.opener().next_protocol = 0;
    }
}

void BsdNatives::endprotoent(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::endprotoent, Result::None);
    if (c.ok()) {
        c.opener().next_protocol = 0;
    }
}

void BsdNatives::getprotoent(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getprotoent, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    u32& next = c.opener().next_protocol;
    if (next >= net::netdb::kProtocolCount) {
        c.fail_null(0);
        return;
    }
    ++next;
    entry_result(c, write_protoent(c, net::netdb::kProtocols[next - 1]));
}

void BsdNatives::setservent(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::setservent, Result::None);
    if (c.ok()) {
        c.opener().next_service = 0;
    }
}

void BsdNatives::endservent(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::endservent, Result::None);
    if (c.ok()) {
        c.opener().next_service = 0;
    }
}

void BsdNatives::getservent(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::getservent, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    u32& next = c.opener().next_service;
    if (next >= net::netdb::kServiceCount) {
        c.fail_null(0);
        return;
    }
    ++next;
    entry_result(c, write_servent(c, net::netdb::kServices[next - 1]));
}

void BsdNatives::inet_aton(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::inet_aton);
    if (!c.ok()) {
        return;
    }
    char dotted[kStringBytes];
    if (!read_string(c, c.a(0), dotted)) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    u32 address = 0;
    if (!text::parse_inet_aton(dotted, address)) {
        c.result(0);
        return;
    }
    if (c.a(1) == 0 || !c.put_long(c.a(1), address)) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    c.result(1);
}

void BsdNatives::inet_ntop(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::inet_ntop, Result::Pointer);
    if (!c.ok()) {
        return;
    }
    if (c.d(0) != bsd::kAfInet) {
        c.fail_null(bsd::kEAFNOSUPPORT);
        return;
    }
    u32 address = 0;
    if (c.a(0) == 0 || !c.get_long(c.a(0), address)) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    char dotted[16];
    const u32 length = text::format_dotted(address, dotted);
    if (c.sd(1) < static_cast<i32>(length + 1)) {
        c.fail_null(bsd::kENOSPC);
        return;
    }
    if (c.a(1) == 0) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    u8* const out = c.out_span(c.a(1), length + 1);
    if (out == nullptr) {
        return;
    }
    for (u32 i = 0; i <= length; ++i) {
        out[i] = static_cast<u8>(dotted[i]);
    }
    c.result(c.a(1));
}

void BsdNatives::inet_pton(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::inet_pton);
    if (!c.ok()) {
        return;
    }
    if (c.d(0) != bsd::kAfInet) {
        c.fail(bsd::kEAFNOSUPPORT);
        return;
    }
    char dotted[kStringBytes];
    if (!read_string(c, c.a(0), dotted)) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    u32 address = 0;
    if (!text::parse_dotted_quad(dotted, address)) {
        c.result(0);
        return;
    }
    if (c.a(1) == 0 || !c.put_long(c.a(1), address)) {
        c.fail_null(bsd::kEFAULT);
        return;
    }
    c.result(1);
}

void BsdNatives::In_LocalAddr(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::In_LocalAddr);
    if (c.ok()) {
        c.result(sock::on_local_network(c.d(0)) ? 1 : 0);
    }
}

void BsdNatives::In_CanForward(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::In_CanForward);
    if (c.ok()) {
        c.result(0);
    }
}

void BsdNatives::gai_strerror(void* ctx, m68k::Machine& m) {
    Call c(lib_of(ctx), m, bsdsocket_lvo::gai_strerror, Result::Pointer);
    if (c.ok()) {
        c.result(c.lib().gai_string(static_cast<i32>(c.a(0))));
    }
}

}
