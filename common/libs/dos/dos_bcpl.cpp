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

// The BCPL environment every Kickstart holds, for the programs of
// AmigaDOS 1.x written in BCPL: the call and return routines, the global
// vector and the functions behind its globals. The programs themselves
// stay 68000 code.

#include "dos_internal.hpp"

#include "../../hunk.hpp"
#include "../exec/exec_lvo.hpp"
#include "../timer_device/timer_device.hpp"

namespace hombre {

using namespace dos_detail;

namespace {

// Global numbers the vector has a slot for: the negative ones are dos's
// functions with their registers, G0 is the vector's size.
constexpr i32 kNegative = 50;
constexpr i32 kHighest = 149;
constexpr u32 kSlots = kNegative + kHighest + 1;

// Where things sit in the block that holds what ROM would.
constexpr u32 kCallAt = 0;
constexpr u32 kMultiplyAt = 16;  // 16(A5) multiplies, 18(A5) divides
constexpr u32 kDivideAt = 18;
constexpr u32 kReturnAt = 28;
constexpr u32 kSegmentAt = 40;   // a seglist of one section with no globals
constexpr u32 kSegArrayAt = 56;  // the count, that seglist and two free longs
constexpr u32 kStubsAt = 72;
constexpr u32 kStubBytes = 4;
constexpr u32 kVectorAt = kStubsAt + kSlots * kStubBytes;
constexpr u32 kGlobalsAt = kVectorAt + kNegative * 4;  // G0
constexpr u32 kBlockBytes = kVectorAt + kSlots * 4;

// movea.l (sp)+,a3; movem.l a1/a3/a4,-12(a1,d0.l); adda.l d0,a1;
// movem.l d1-d4,(a1); jmp (a4)
constexpr u16 kCallRoutine[] = {0x265F, 0x48F1, 0x1A00, 0x08F4, 0xD3C0, 0x48D1, 0x001E, 0x4ED4};
// movem.l -12(a1),a1/a3; movea.l -4(a1),a4; jmp (a3)
constexpr u16 kReturnRoutine[] = {0x4CE9, 0x0A00, 0xFFF4, 0x2869, 0xFFFC, 0x4ED3};
constexpr u16 kBranchToMultiply = 0x6004;  // bra.s from 16(A5)
constexpr u16 kJumpA6 = 0x4ED6;  // a stub returns as a BCPL procedure does

// The return code of a command that calls a global there is no code for, a
// warning, so that a Startup-Sequence goes on past it.
constexpr u32 kUnsupportedCode = 5;

// The most longs after v!0 a getvec'd vector has, 4 MiB of them, and the
// largest block freevec takes for one.
constexpr u32 kMaxUpb = 1u << 20;
constexpr u32 kMaxVecBytes = 16u << 20;

// The long after a getvec'd vector holds this of its address, by which
// freevec knows it from any other memory.
constexpr u32 kVectorTag = 0x42435056;

// The widest field writet and the number writers pad to.
constexpr u32 kMaxWidth = 10000;

// The longs of a frame writef takes its format and arguments from.
constexpr u32 kMaxWritefArgs = 32;

// Data rather than a procedure: the vector's size, the coroutine chain,
// IntuitionBase, the command of a new CLI and the copies of the CLI.
constexpr bool is_data_global(i32 g) {
    return g == 0 || g == 12 || g == 92 || g == 133 || g >= 135;
}

// A call of a global through the call routine: A1 is the callee's frame,
// whose first longs are its arguments, A2 the caller's global vector.
struct BcplCall {
    Dos& d;
    Machine& m;
    Bus& b;
    Exec& exec;
    u32 dos_base;
    u32 rom;      // the block
    u32 process;  // the caller's

    u32 arg(u32 i) const { return b.r32(m.cpu.a[1] + 4 * i); }  // i from 0
    u32 vector() const { return m.cpu.a[2]; }
    // Where the call returns to, which the call routine kept below the frame.
    u32 return_address() const { return b.r32(m.cpu.a[1] - 8); }
    void result(u32 v) { m.cpu.d[1] = v; }
};

using BcplHandler = void (*)(BcplCall&);

struct BcplGlobal {
    i32 number;
    BcplHandler fn;
};

// Calls the dos function at the vector, through any patch of it, with the
// values in D1 on. False when the call did not come back, as after Exit.
bool call_dos(BcplCall& c, u32 lvo, std::initializer_list<u32> values, u32& d0) {
    LibraryCall call{};
    u32 reg = 1;
    for (const u32 value : values) {
        call.d[reg++] = value;
    }
    return c.exec.call_library(c.dos_base, lvo, call, d0);
}

void g_stop(BcplCall& c) {
    u32 ignored = 0;
    call_dos(c, dos_lvo::Exit, {c.arg(0)}, ignored);
}

// A program's tidyup until it gives its own.
void g_tidyup(BcplCall& c) {
    c.result(0);
}

// A vector of longs 0 to upb, cleared, as AllocVec gives it, so that
// FreeVec and freevec are one; 0 when upb is out of range or there is no
// memory.
void get_vector(BcplCall& c, u32 flags) {
    const i32 upb = static_cast<i32>(c.arg(0));
    if (upb < 0 || static_cast<u32>(upb) > kMaxUpb) {
        c.result(0);
        return;
    }
    const u32 bytes = (static_cast<u32>(upb) + 1) * 4;
    const u32 at = c.exec.alloc_vec(bytes + 4, flags | MEMF_CLEAR);
    if (at != 0) {
        c.b.w32(at + bytes, at ^ kVectorTag);
        // The program's as what it gets from AllocVec is.
        c.exec.claim_for_caller(c.return_address(), at - 8, bytes + 12);
    }
    c.result(at >> 2);
}

void g_getvec(BcplCall& c) {
    get_vector(c, MEMF_PUBLIC);
}

// allocMem(n, flags): getvec with the memory's kind.
void g_allocmem(BcplCall& c) {
    get_vector(c, c.arg(1));
}

// Frees the vector at the machine address if it is one getvec or allocMem
// made; false when it is not.
bool free_getvec(Exec& exec, Machine& m, u32 at) {
    u32 total = 0;
    u32 tag = 0;
    if (at < 8 || !m.mem.read32(at - 4, total) || total <= 12 || total > kMaxVecBytes + 12 ||
        static_cast<u64>(at) - 8 + total > m.mem.ram_size ||
        !m.mem.read32(at + total - 12, tag) || tag != (at ^ kVectorTag)) {
        return false;
    }
    m.mem.write32(at + total - 12, 0);
    exec.free_vec(at);
    return true;
}

void g_freevec(BcplCall& c) {
    const u32 at = native::guest_address(c.m, c.arg(0) << 2);
    if (at == 0) {
        return;
    }
    if (DosOps::bcpl_free_dos_memory(c.d, at)) {
        return;
    }
    if (!free_getvec(c.exec, c.m, at)) {
        LogLine().text("dos: BCPL freevec of ").hex(at)
            .text(" refused, it is no getvec block").send();
    }
}

// The vector the caller gives gets the system vector's current value of
// every procedure, so that a patch of the system vector reaches what is
// started after it. The other slots are the program's own.
void copy_rom_globals(BcplCall& c, u32 gv, u32 size) {
    const u32 system = c.rom + kGlobalsAt;
    const i32 highest = static_cast<i32>(std::min(size, static_cast<u32>(kHighest)));
    for (i32 g = -kNegative; g <= highest; ++g) {
        if (g != 0 && g != 12 && g != 133 && g < 135) {
            c.b.w32(gv + 4 * g, c.b.r32(system + 4 * g));
        }
    }
}

// Puts the globals of one section, the segment whose link is at link, in
// the vector: the pairs of global and offset before the section's last
// long, which is the highest global it has, back to an offset of 0.
bool install_section(BcplCall& c, u32 gv, u32 size, u32 link) {
    const u32 bytes = c.b.r32(link - 4) - 8;  // the segment without size and link
    const u32 data = link + 4;
    const u32 longs = c.b.r32(data);
    if (longs < 2 || longs > bytes / 4) {
        LogLine().text("dos: globin of a segment that is no BCPL section at ").hex(data).send();
        return false;
    }
    u32 p = data + (longs - 1) * 4;
    if (c.b.r32(p) > size) {
        return false;
    }
    for (u32 i = 0; i < longs / 2; ++i, p -= 8) {
        const u32 offset = c.b.r32(p - 4);
        if (offset == 0) {
            return c.b.ok();
        }
        const i32 g = static_cast<i32>(c.b.r32(p - 8));
        if (g < -kNegative || g > static_cast<i32>(size) || offset >= longs * 4) {
            return false;
        }
        c.b.w32(gv + 4 * g, data + offset);
    }
    return false;
}

// globin(seg): every section of the seglist puts its globals in the
// caller's vector. -1, or 0 when a global is beyond the vector or a segment
// is not a section.
void g_globin(BcplCall& c) {
    const u32 gv = c.vector();
    const u32 size = c.b.r32(gv);  // G0
    u32 seg = c.arg(0);
    for (ListLoop loop; seg != 0 && c.b.ok() && !loop.met(seg);) {
        const u32 link = native::guest_address(c.m, seg << 2);
        if (link == c.rom + kSegmentAt) {
            copy_rom_globals(c, gv, size);
        } else if (!install_section(c, gv, size, link)) {
            c.result(0);
            return;
        }
        seg = c.b.r32(link);
    }
    c.result(c.b.ok() ? DOSTRUE : 0);
}

void g_segment_array(BcplCall& c) {
    const u32 array = c.b.r32(c.process + pr_SegList);
    c.result(array != 0 ? array : (c.rom + kSegArrayAt) >> 2);
}

void g_findcli(BcplCall& c) {
    u32 cli = 0;
    if (call_dos(c, dos_lvo::Cli, {}, cli)) {
        c.result(cli >> 2);
    }
}

void read_bstr(BcplCall& c, u32 bptr, char (&out)[kMaxName]) {
    DosOps::read_bstr_guest(c.b, bptr, out, sizeof out);
}

// Guest memory for the C strings a dos function takes, given back with
// this.
class CStrings {
public:
    explicit CStrings(BcplCall& c) : c_(c) {}
    ~CStrings() {
        if (block_ != 0) {
            c_.exec.free_mem(block_, kBytes);
        }
    }
    CStrings(const CStrings&) = delete;
    CStrings& operator=(const CStrings&) = delete;

    // A C string of the text; 0 with no memory or no slot left.
    u32 host(const char* text) {
        if (block_ == 0) {
            block_ = c_.exec.alloc_mem(kBytes, MEMF_PUBLIC);
        }
        if (block_ == 0 || used_ == kSlots) {
            return 0;
        }
        const u32 at = block_ + used_++ * kMaxName;
        put_string(c_.b, at, text);
        return at;
    }

    u32 bstr(u32 bptr) {
        char text[kMaxName];
        read_bstr(c_, bptr, text);
        return host(text);
    }

private:
    static constexpr u32 kSlots = 3;
    static constexpr u32 kBytes = kMaxName * kSlots;
    BcplCall& c_;
    u32 block_ = 0;
    u32 used_ = 0;
};

// How ReadArgs gives the argument of one key of a template.
enum class Argument { String, Switch, Number, Multiple };

Argument argument_kind(const char* keys, u32 index) {
    for (; index != 0 && *keys != '\0'; ++keys) {
        index -= *keys == ',' ? 1 : 0;
    }
    Argument kind = Argument::String;
    for (; *keys != '\0' && *keys != ','; ++keys) {
        if (*keys != '/') {
            continue;
        }
        const char letter = static_cast<char>(keys[1] & ~0x20);
        if (letter == 'S' || letter == 'T') {
            kind = Argument::Switch;
        } else if (letter == 'N') {
            kind = Argument::Number;
        } else if (letter == 'M') {
            kind = Argument::Multiple;
        }
    }
    return kind;
}

// Puts the arguments ReadArgs gave in array into v as BCPL code wants them:
// a string as a BSTR after the n slots, a switch as -1 or 0, a number as
// its value. False when v of upb does not hold the strings.
bool fill_vector(BcplCall& c, const char* keys, u32 n, u32 array, u32 v, u32 upb) {
    u32 strings = v + n * 4;
    const u32 end = v + (upb + 1) * 4;
    for (u32 i = 0; i < n && c.b.ok(); ++i) {
        const Argument kind = argument_kind(keys, i);
        u32 value = c.b.r32(array + 4 * i);
        if (kind == Argument::Multiple && value != 0) {
            value = c.b.r32(value);
        }
        if (kind == Argument::Switch) {
            c.b.w32(v + 4 * i, value != 0 ? DOSTRUE : 0);
        } else if (value == 0) {
            c.b.w32(v + 4 * i, 0);
        } else if (kind == Argument::Number) {
            c.b.w32(v + 4 * i, c.b.r32(value));
        } else {
            char text[kMaxName];
            if (!c.b.string(value, text, sizeof text)) {
                return false;
            }
            const u32 bytes = align4(length_of(text) + 2);
            if (strings + bytes > end) {
                return false;
            }
            put_bstr(c.b, strings, text, 255);
            c.b.w32(v + 4 * i, strings >> 2);
            strings += bytes;
        }
    }
    return c.b.ok();
}

// rdargs(keys, v, upb): ReadArgs on the template; v when every argument
// fits in it, 0 when the line does not match or v is too small.
void g_rdargs(BcplCall& c) {
    char keys[kMaxName];
    read_bstr(c, c.arg(0), keys);
    const u32 v = c.arg(1) << 2;
    const i32 upb = static_cast<i32>(c.arg(2));
    const u32 n = 1 + static_cast<u32>(std::count(keys, keys + length_of(keys), ','));
    c.result(0);
    if (upb < 0 || static_cast<u32>(upb) > kMaxUpb || n > static_cast<u32>(upb) + 1) {
        return;
    }
    CStrings strings(c);
    const u32 tmpl = strings.host(keys);
    const u32 array = c.exec.alloc_mem(n * 4, MEMF_PUBLIC | MEMF_CLEAR);
    u32 rdargs = 0;
    if (tmpl != 0 && array != 0 && call_dos(c, dos_lvo::ReadArgs, {tmpl, array, 0}, rdargs) &&
        rdargs != 0) {
        const bool fits = fill_vector(c, keys, n, array, v, static_cast<u32>(upb));
        u32 ignored = 0;
        if (call_dos(c, dos_lvo::FreeArgs, {rdargs}, ignored) && fits) {
            c.result(v >> 2);
        }
    }
    if (array != 0) {
        c.exec.free_mem(array, n * 4);
    }
}

// rditem(v, upb): the next item of the command's input as a BSTR in v, with
// the codes of ReadItem.
void g_rditem(BcplCall& c) {
    const u32 v = c.arg(0) << 2;
    const i32 upb = static_cast<i32>(c.arg(1));
    c.result(ITEM_ERROR);
    if (upb < 0 || static_cast<u32>(upb) > kMaxUpb) {
        return;
    }
    // The BSTR's length and NUL fit around the text in v.
    const u32 bytes = std::min((static_cast<u32>(upb) + 1) * 4 - 1, kMaxName);
    const u32 buffer = c.exec.alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (buffer == 0) {
        return;
    }
    u32 item = 0;
    char text[kMaxName];
    if (call_dos(c, dos_lvo::ReadItem, {buffer, bytes, 0}, item) &&
        c.b.string(buffer, text, sizeof text)) {
        put_bstr(c.b, v, text, 255);
        c.result(item);
    }
    c.exec.free_mem(buffer, bytes);
}

// findarg(keys, word): the word's place in the template, or -1.
void g_findarg(BcplCall& c) {
    CStrings strings(c);
    const u32 keys = strings.bstr(c.arg(0));
    const u32 word = strings.bstr(c.arg(1));
    u32 index = 0;
    if (call_dos(c, dos_lvo::FindArg, {keys, word}, index)) {
        c.result(index);
    }
}

// Text bound for the command's output, passed to Write in pieces.
class Output {
public:
    explicit Output(BcplCall& c) : c_(c) {}
    ~Output() { flush(); }
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;

    void put(char ch) {
        if (held_ == sizeof buffer_) {
            flush();
        }
        buffer_[held_++] = static_cast<u8>(ch);
    }

    void spaces(u32 count) {
        for (u32 i = 0; i < count && !stopped(); ++i) {
            put(' ');
        }
    }

    // The BSTR, padded with spaces up to width.
    void bstr(u32 bptr, u32 width) {
        char text[kMaxName];
        read_bstr(c_, bptr, text);
        u32 n = 0;
        for (; text[n] != '\0'; ++n) {
            put(text[n]);
        }
        spaces(width > n ? width - n : 0);
    }

    // In decimal, right-justified in width and never cut.
    void decimal(u32 magnitude, bool negative, u32 width) {
        char digits[11];
        u32 n = 0;
        do {
            digits[n++] = static_cast<char>('0' + magnitude % 10);
            magnitude /= 10;
        } while (magnitude != 0);
        const u32 length = n + (negative ? 1 : 0);
        spaces(width > length ? width - length : 0);
        if (negative) {
            put('-');
        }
        while (n != 0) {
            put(digits[--n]);
        }
    }

    void number(u32 value, u32 width) {
        const bool negative = static_cast<i32>(value) < 0;
        decimal(negative ? 0 - value : value, negative, width);
    }

    // Exactly width digits of bits bits each, from the low end.
    void digits(u32 value, u32 bits, u32 width) {
        for (u32 i = width; i != 0 && !stopped(); --i) {
            const u32 shift = (i - 1) * bits;
            const u32 digit = shift < 32 ? (value >> shift) & ((1u << bits) - 1) : 0;
            put("0123456789ABCDEF"[digit]);
        }
    }

private:
    // Whether a long field is to be left as it is: the run is over, or the
    // user asked the command to break off.
    bool stopped() const {
        constexpr u32 kBreaks = SIGBREAKF_CTRL_C * 0xF;  // Ctrl-C to Ctrl-F
        return native::run_ended(c_.m) ||
               (c_.b.r32(c_.exec.this_task() + TC_SIGRECVD) & kBreaks) != 0;
    }

    void flush() {
        u32 fh = 0;
        // What cannot be written is dropped: the buffer has no room for more.
        if (held_ != 0 && call_dos(c_, dos_lvo::Output, {}, fh)) {
            if (fh == 0) {
                LogLine().text("dos: BCPL output with no output stream").send();
            } else {
                (void)c_.d.write_handle(fh, buffer_, held_);
            }
        }
        held_ = 0;
    }

    BcplCall& c_;
    u8 buffer_[kMaxName];
    u32 held_ = 0;
};

// The width a program gives in a long; none when it is negative.
u32 field_width(u32 width) {
    return static_cast<i32>(width) < 0 ? 0 : std::min(width, kMaxWidth);
}

// A width of writef: one digit, or a letter counting on from 10.
u32 width_of(char ch) {
    if (ch >= '0' && ch <= '9') {
        return static_cast<u32>(ch - '0');
    }
    const char upper = static_cast<char>(ch & ~0x20);
    return upper >= 'A' && upper <= 'Z' ? static_cast<u32>(upper - 'A') + 10 : 0;
}

// writef(format, args...): %S, %C, %N, %$ and %%, and %In, %Xn, %On, %Un
// and %Tn whose width n is the one character after the letter.
void g_writef(BcplCall& c) {
    char format[kMaxName];
    read_bstr(c, c.arg(0), format);
    u32 next = 1;  // the frame index of the next argument
    const auto take = [&c, &next] { return next < kMaxWritefArgs ? c.arg(next++) : 0u; };
    Output out(c);
    for (u32 i = 0; format[i] != '\0'; ++i) {
        if (format[i] != '%' || format[i + 1] == '\0') {
            out.put(format[i]);
            continue;
        }
        const char letter = format[++i];
        const char kind = letter >= 'a' && letter <= 'z' ? static_cast<char>(letter - 0x20) : letter;
        u32 width = 0;
        if ((kind == 'I' || kind == 'X' || kind == 'O' || kind == 'U' || kind == 'T') &&
            format[i + 1] != '\0') {
            width = width_of(format[++i]);
        }
        switch (kind) {
        case 'S':
        case 'T': out.bstr(take(), width); break;
        case 'C': out.put(static_cast<char>(take())); break;
        case 'N':
        case 'I': out.number(take(), width); break;
        case 'U': out.decimal(take(), false, width); break;
        case 'X': out.digits(take(), 4, width); break;
        case 'O': out.digits(take(), 3, width); break;
        case '$': take(); break;
        default: out.put(letter); break;
        }
    }
}

void g_writes(BcplCall& c) {
    Output(c).bstr(c.arg(0), 0);
}

void g_writet(BcplCall& c) {
    Output(c).bstr(c.arg(0), field_width(c.arg(1)));
}

void g_writen(BcplCall& c) {
    Output(c).number(c.arg(0), 0);
}

void g_writei(BcplCall& c) {
    Output(c).number(c.arg(0), field_width(c.arg(1)));
}

void g_writehex(BcplCall& c) {
    Output(c).digits(c.arg(0), 4, field_width(c.arg(1)));
}

void g_writeoct(BcplCall& c) {
    Output(c).digits(c.arg(0), 3, field_width(c.arg(1)));
}

void write_character(BcplCall& c, u32 ch) {
    u32 fh = 0;
    u32 ignored = 0;
    if (call_dos(c, dos_lvo::Output, {}, fh)) {
        call_dos(c, dos_lvo::FPutC, {fh, ch}, ignored);
    }
}

void g_wrch(BcplCall& c) {
    write_character(c, c.arg(0));
}

void g_newline(BcplCall& c) {
    write_character(c, '\n');
}

// A global that is the dos function at Lvo itself, its arguments already
// in the registers' order, as the negative globals are.
template <u32 Lvo>
void g_dos(BcplCall& c) {
    u32 result = 0;
    if (call_dos(c, Lvo, {c.arg(0), c.arg(1), c.arg(2), c.arg(3)}, result)) {
        c.result(result);
    }
}

// result2(flag, value): IoErr when flag is 0, else value set as it.
void g_result2(BcplCall& c) {
    u32 value = c.arg(1);
    u32 result = 0;
    if (c.arg(0) == 0) {
        if (call_dos(c, dos_lvo::IoErr, {}, result)) {
            c.result(result);
        }
    } else if (call_dos(c, dos_lvo::SetIoErr, {value}, result)) {
        c.result(value);
    }
}

// The command's streams, 0 when the call for one did not come back.
u32 current_input(BcplCall& c) {
    u32 fh = 0;
    return call_dos(c, dos_lvo::Input, {}, fh) ? fh : 0;
}

u32 current_output(BcplCall& c) {
    u32 fh = 0;
    return call_dos(c, dos_lvo::Output, {}, fh) ? fh : 0;
}

void g_input(BcplCall& c) {
    c.result(current_input(c));
}

void g_output(BcplCall& c) {
    c.result(current_output(c));
}

// The next character of the current input, -1 at its end.
u32 read_character(BcplCall& c) {
    u32 ch = 0;
    return call_dos(c, dos_lvo::FGetC, {current_input(c)}, ch) ? ch : 0xFFFFFFFF;
}

void unread_character(BcplCall& c) {
    u32 ignored = 0;
    call_dos(c, dos_lvo::UnGetC, {current_input(c), 0xFFFFFFFF}, ignored);
}

void g_rdch(BcplCall& c) {
    c.result(read_character(c));
}

void g_unrdch(BcplCall& c) {
    unread_character(c);
}

// readn(): the decimal number next in the input, what ends it left there;
// result2 is -1 when there is none.
void g_readn(BcplCall& c) {
    u32 ch = read_character(c);
    while (ch == ' ' || ch == '\t' || ch == '\n') {
        ch = read_character(c);
    }
    const bool negative = ch == '-';
    if (ch == '-' || ch == '+') {
        ch = read_character(c);
    }
    u32 value = 0;
    bool any = false;
    for (; ch >= '0' && ch <= '9' && !native::run_ended(c.m); ch = read_character(c)) {
        value = value * 10 + (ch - '0');
        any = true;
    }
    if (ch != 0xFFFFFFFF) {
        unread_character(c);
    }
    u32 ignored = 0;
    if (call_dos(c, dos_lvo::SetIoErr, {any ? 0 : 0xFFFFFFFF}, ignored)) {
        c.result(negative ? 0 - value : value);
    }
}

// Read or Write of bytes at the machine address on the stream; what they
// give.
u32 transfer(BcplCall& c, u32 lvo, u32 fh, u32 address, u32 bytes) {
    u32 moved = 0;
    return call_dos(c, lvo, {fh, address, bytes}, moved) ? moved : 0xFFFFFFFF;
}

void g_readinput(BcplCall& c) {
    const u32 moved = transfer(c, dos_lvo::Read, current_input(c), c.arg(0), c.arg(1));
    c.result(moved == 0xFFFFFFFF ? 0 : moved);
}

void g_writeoutput(BcplCall& c) {
    c.result(transfer(c, dos_lvo::Write, current_output(c), c.arg(0), c.arg(1)));
}

// readwords and writewords(v, n): n longs of v through Read or Write; the
// longs moved, or -1.
void transfer_words(BcplCall& c, u32 lvo, u32 fh) {
    const u32 longs = c.arg(1);
    if (longs > kMaxUpb + 1) {
        c.result(0);
        return;
    }
    const u32 moved = transfer(c, lvo, fh, c.arg(0) << 2, longs * 4);
    c.result(moved == 0xFFFFFFFF ? moved : moved / 4);
}

void g_readwords(BcplCall& c) {
    transfer_words(c, dos_lvo::Read, current_input(c));
}

void g_writewords(BcplCall& c) {
    transfer_words(c, dos_lvo::Write, current_output(c));
}

void open_named(BcplCall& c, u32 mode) {
    CStrings strings(c);
    u32 fh = 0;
    if (call_dos(c, dos_lvo::Open, {strings.bstr(c.arg(0)), mode}, fh)) {
        c.result(fh);
    }
}

void g_findinput(BcplCall& c) {
    open_named(c, MODE_OLDFILE);
}

void g_findoutput(BcplCall& c) {
    open_named(c, MODE_NEWFILE);
}

// endread and endwrite: closes the current stream and selects none. The
// streams the command started with are its caller's and stay open.
void end_stream(BcplCall& c, u32 fh, u32 standard_field, u32 select_lvo) {
    u32 cli = 0;
    u32 ignored = 0;
    if (!call_dos(c, dos_lvo::Cli, {}, cli) || fh == 0) {
        return;
    }
    if (DosOps::bcpl_started_with(c.d, fh) || (cli != 0 && fh == c.b.r32(cli + standard_field))) {
        return;
    }
    if (call_dos(c, dos_lvo::Close, {fh}, ignored)) {
        call_dos(c, select_lvo, {0}, ignored);
    }
}

void g_endread(BcplCall& c) {
    end_stream(c, current_input(c), cli_StandardInput, dos_lvo::SelectInput);
}

void g_endwrite(BcplCall& c) {
    end_stream(c, current_output(c), cli_StandardOutput, dos_lvo::SelectOutput);
}

// A dos function that takes one name, its first argument a BSTR.
template <u32 Lvo, u32 Second = 0>
void g_named(BcplCall& c) {
    CStrings strings(c);
    u32 result = 0;
    if (call_dos(c, Lvo, {strings.bstr(c.arg(0)), Second}, result)) {
        c.result(result);
    }
}

// deleteobj and renameobj give only whether it was done.
void g_deleteobj(BcplCall& c) {
    CStrings strings(c);
    u32 done = 0;
    if (call_dos(c, dos_lvo::DeleteFile, {strings.bstr(c.arg(0))}, done)) {
        c.result(done != 0 ? DOSTRUE : 0);
    }
}

void g_renameobj(BcplCall& c) {
    CStrings strings(c);
    const u32 from = strings.bstr(c.arg(0));
    const u32 to = strings.bstr(c.arg(1));
    u32 done = 0;
    if (call_dos(c, dos_lvo::Rename, {from, to}, done)) {
        c.result(done != 0 ? DOSTRUE : 0);
    }
}

void g_execute(BcplCall& c) {
    CStrings strings(c);
    u32 done = 0;
    if (call_dos(c, dos_lvo::Execute, {strings.bstr(c.arg(0)), c.arg(1), c.arg(2)}, done)) {
        c.result(done);
    }
}

// currentdir(flag, lock): the current directory when flag is 0, else lock
// becomes it and the one before is the result.
void g_currentdir(BcplCall& c) {
    if (c.arg(0) == 0) {
        c.result(c.b.r32(c.process + pr_CurrentDir));
        return;
    }
    u32 old = 0;
    if (call_dos(c, dos_lvo::CurrentDir, {c.arg(1)}, old)) {
        c.result(old);
    }
}

void g_datstamp(BcplCall& c) {
    u32 ignored = 0;
    if (call_dos(c, dos_lvo::DateStamp, {c.arg(0) << 2}, ignored)) {
        c.result(c.arg(0));
    }
}

// fault(code): the code's text and a newline on the output.
void g_fault(BcplCall& c) {
    const u32 code = c.arg(0);
    const u32 buffer = c.exec.alloc_mem(kFaultText, MEMF_PUBLIC | MEMF_CLEAR);
    if (buffer == 0) {
        return;
    }
    u32 length = 0;
    char text[kFaultText];
    if (call_dos(c, dos_lvo::Fault, {code, 0, buffer, kFaultText}, length) &&
        c.b.string(buffer, text, sizeof text)) {
        Output out(c);
        for (u32 i = 0; text[i] != '\0'; ++i) {
            out.put(text[i]);
        }
        out.put('\n');
    }
    c.exec.free_mem(buffer, kFaultText);
}

// errorreport(type, arg, port): 0 when the user says to try again.
void g_errorreport(BcplCall& c) {
    u32 code = 0;
    u32 result = 0;
    if (call_dos(c, dos_lvo::IoErr, {}, code) &&
        call_dos(c, dos_lvo::ErrorReport, {code, c.arg(0), c.arg(1), c.arg(2)}, result)) {
        c.result(result);
    }
}

// findDevInfo(name): the DOS list node of the name, as a BPTR.
void g_finddevinfo(BcplCall& c) {
    char name[kMaxName];
    read_bstr(c, c.arg(0), name);
    const u32 length = length_of(name);
    if (length != 0 && name[length - 1] == ':') {
        name[length - 1] = '\0';
    }
    CStrings strings(c);
    const u32 sought = strings.host(name);
    constexpr u32 kFlags = LDF_ALL | LDF_READ;
    u32 list = 0;
    u32 node = 0;
    u32 ignored = 0;
    if (!call_dos(c, dos_lvo::LockDosList, {kFlags}, list)) {
        return;
    }
    const bool found = call_dos(c, dos_lvo::FindDosEntry, {list, sought, kFlags}, node);
    if (call_dos(c, dos_lvo::UnLockDosList, {kFlags}, ignored) && found) {
        c.result(node >> 2);
    }
}

u32 capital(u32 ch) {
    return ch >= 'a' && ch <= 'z' ? ch - 0x20 : ch;
}

void g_capitalch(BcplCall& c) {
    c.result(capital(c.arg(0)));
}

void g_compch(BcplCall& c) {
    c.result(capital(c.arg(0)) - capital(c.arg(1)));
}

// compstring(a, b): -1, 0 or 1, case aside.
void g_compstring(BcplCall& c) {
    char a[kMaxName];
    char b[kMaxName];
    read_bstr(c, c.arg(0), a);
    read_bstr(c, c.arg(1), b);
    u32 i = 0;
    while (a[i] != '\0' && capital(static_cast<u8>(a[i])) == capital(static_cast<u8>(b[i]))) {
        ++i;
    }
    const u32 left = capital(static_cast<u8>(a[i]));
    const u32 right = capital(static_cast<u8>(b[i]));
    c.result(left == right ? 0 : left < right ? 0xFFFFFFFF : 1);
}

void g_copystring(BcplCall& c) {
    const u32 from = c.arg(0) << 2;
    const u32 to = c.arg(1) << 2;
    const u32 length = c.b.r8(from);
    for (u32 i = 0; i <= length && c.b.ok(); ++i) {
        c.b.w8(to + i, c.b.r8(from + i));
    }
}

// splitname(prefix, ch, s, pos): the characters of s from pos up to the
// first ch go into prefix, at most 30 of them; the position after ch, or 0
// when s has none from pos on.
void g_splitname(BcplCall& c) {
    const u32 prefix = c.arg(0) << 2;
    const u8 ch = static_cast<u8>(c.arg(1));
    const u32 s = c.arg(2) << 2;
    const u32 length = c.b.r8(s);
    u32 n = 0;
    u32 after = 0;
    for (u32 pos = c.arg(3); pos >= 1 && pos <= length && after == 0 && c.b.ok(); ++pos) {
        const u8 next = c.b.r8(s + pos);
        if (next == ch) {
            after = pos + 1;
        } else if (n < kMaxComponent) {
            c.b.w8(prefix + 1 + n++, next);
        }
    }
    c.b.w8(prefix, static_cast<u8>(n));
    c.result(after);
}

void g_getlong(BcplCall& c) {
    c.result(c.b.r32(c.arg(1) + 4 * c.arg(0)));
}

void g_putlong(BcplCall& c) {
    c.b.w32(c.arg(1) + 4 * c.arg(0), c.arg(2));
}

// clearmem(v, upb): zeroes v!0 to v!upb.
void g_clearmem(BcplCall& c) {
    const u32 v = c.arg(0) << 2;
    const u32 upb = c.arg(1);
    for (u32 i = 0; upb <= kMaxUpb && i <= upb && c.b.ok(); ++i) {
        c.b.w32(v + 4 * i, 0);
    }
}

// toBSTR(c, v): the C string as a BSTR in v.
void g_to_bstr(BcplCall& c) {
    const u32 from = c.arg(0);
    const u32 to = c.arg(1) << 2;
    u32 n = 0;
    for (; n < 255 && c.b.ok(); ++n) {
        const u8 next = c.b.r8(from + n);
        if (next == 0) {
            break;
        }
        c.b.w8(to + 1 + n, next);
    }
    c.b.w8(to, static_cast<u8>(n));
    c.result(c.arg(1));
}

// toCStr(s): makes the BSTR a C string where it lies.
void g_to_cstr(BcplCall& c) {
    const u32 at = c.arg(0) << 2;
    const u32 length = c.b.r8(at);
    for (u32 i = 0; i < length && c.b.ok(); ++i) {
        c.b.w8(at + i, c.b.r8(at + 1 + i));
    }
    c.b.w8(at + length, 0);
    c.result(at);
}

// SysBase as programs find it, at address 4.
u32 exec_base(BcplCall& c) {
    return c.b.r32(4);
}

bool call_exec(BcplCall& c, u32 lvo, const LibraryCall& call, u32& d0) {
    return c.exec.call_library(exec_base(c), lvo, call, d0);
}

// findtask(): the task's message port, as 1.x names a process.
void g_findtask(BcplCall& c) {
    u32 task = 0;
    if (call_exec(c, exec_lvo::FindTask, LibraryCall{}, task)) {
        c.result(task + pr_MsgPort);
    }
}

void g_getbyte(BcplCall& c) {
    c.result(c.b.r8((c.arg(0) << 2) + c.arg(1)));
}

void g_putbyte(BcplCall& c) {
    c.b.w8((c.arg(0) << 2) + c.arg(1), static_cast<u8>(c.arg(2)));
}

// level(): the frame of the procedure that called it.
void g_level(BcplCall& c) {
    c.result(c.b.r32(c.m.cpu.a[1] - 12));
}

// longjump(level, label): on at label in the procedure whose frame level
// is. BCPL code leaves A7 alone, so the 68000 stack is right as it is.
void g_longjump(BcplCall& c) {
    const u32 level = c.arg(0);
    const u32 label = c.arg(1);
    const u32 entry = c.b.r32(level - 4);
    if (c.b.ok()) {
        c.m.cpu.a[1] = level;
        c.m.cpu.a[4] = entry;
        // Past the stub's jmp (a6): the call does not return.
        if (!c.m.jit->continue_at(label)) {
            LogLine().text("dos: BCPL longjump from no 68000 code").send();
        }
    }
}

// setflags(port, flags): the 1.x break flags, signals from bit 12, sent to
// the port's task.
void g_setflags(BcplCall& c) {
    LibraryCall call{};
    call.a[1] = c.b.r32(c.arg(0) + mp_SigTask);
    call.d[0] = c.arg(1) << 12;
    u32 ignored = 0;
    if (c.b.ok()) {
        call_exec(c, exec_lvo::Signal, call, ignored);
    }
}

// testflags(flags): whether any has come, clearing them.
void g_testflags(BcplCall& c) {
    LibraryCall call{};
    call.d[1] = c.arg(0) << 12;
    u32 before = 0;
    if (call_exec(c, exec_lvo::SetSignal, call, before)) {
        c.result((before & call.d[1]) != 0 ? DOSTRUE : 0);
    }
}

void g_rootnode(BcplCall& c) {
    c.result(c.b.r32(c.dos_base + dl_Root) >> 2);
}

// packstring(v, s) and unpackstring(s, v): a BSTR and a vector with the
// length in v!0 and a character in each long after it.
void g_packstring(BcplCall& c) {
    const u32 v = c.arg(0) << 2;
    const u32 s = c.arg(1) << 2;
    const u32 length = c.b.r32(v) & 0xFF;
    c.b.w8(s, static_cast<u8>(length));
    for (u32 i = 1; i <= length && c.b.ok(); ++i) {
        c.b.w8(s + i, static_cast<u8>(c.b.r32(v + 4 * i)));
    }
    c.result(length / 4);
}

void g_unpackstring(BcplCall& c) {
    const u32 s = c.arg(0) << 2;
    const u32 v = c.arg(1) << 2;
    const u32 length = c.b.r8(s);
    for (u32 i = 0; i <= length && c.b.ok(); ++i) {
        c.b.w32(v + 4 * i, c.b.r8(s + i));
    }
}

// sendpkt(link, port, type, res1, res2, arg1, ...): the caller's frame is
// laid out as a DosPacket. DoPkt carries its first five arguments; the
// results go where 1.x left them.
void g_sendpkt(BcplCall& c) {
    u32 res1 = 0;
    u32 res2 = 0;
    if (call_dos(c, dos_lvo::DoPkt,
                 {c.arg(1), c.arg(2), c.arg(5), c.arg(6), c.arg(7), c.arg(8), c.arg(9)}, res1) &&
        call_dos(c, dos_lvo::IoErr, {}, res2)) {
        c.b.w32(c.m.cpu.a[1] + 12, res1);
        c.b.w32(c.m.cpu.a[1] + 16, res2);
        c.result(res1);
    }
}

// Any function of a library: the vector's offset, below zero, then d0, d1,
// a0 and a1 from the frame at first on.
void call_vector(BcplCall& c, u32 base, u32 offset, u32 first, LibraryCall& call) {
    const u32 lvo = 0 - offset;
    u32 result = 0;
    if (base == 0 || static_cast<i32>(offset) >= 0 || lvo % LIB_VECTSIZE != 0 || lvo > 0x7FFF) {
        LogLine().text("dos: BCPL call of no library vector").send();
        return;
    }
    call.d[0] = c.arg(first);
    call.d[1] = c.arg(first + 1);
    call.a[0] = c.arg(first + 2);
    call.a[1] = c.arg(first + 3);
    if (c.exec.call_library(base, lvo, call, result)) {
        c.result(result);
    }
}

// execLib(offset, d0, d1, a0, a1, a2).
void g_execlib(BcplCall& c) {
    const u32 offset = c.arg(0);
    LibraryCall call{};
    call.a[2] = c.arg(5);
    call_vector(c, exec_base(c), offset, 1, call);
    // The end of a change of the DOS list made under Forbid.
    if (offset == 0 - exec_lvo::Permit) {
        DosOps::bcpl_adopt_dos_list(c.d);
    }
}

// libcall(base, offset, d0, d1, a0, a1).
void g_libcall(BcplCall& c) {
    LibraryCall call{};
    call_vector(c, c.arg(0), c.arg(1), 2, call);
}

// freeobj(lock): a lock of the path stays until the command
// ends: only then is it known whether its node left the chain.
void g_freeobj(BcplCall& c) {
    if (DosOps::bcpl_path_lock(c.d, c.arg(0))) {
        return;
    }
    u32 ignored = 0;
    if (!DosOps::bcpl_free_assign_lock(c.d, c.arg(0))) {
        call_dos(c, dos_lvo::UnLock, {c.arg(0)}, ignored);
    }
}

// adddevice(name): a node in the DOS list, for the code to fill in.
void g_adddevice(BcplCall& c) {
    char name[kMaxName];
    read_bstr(c, c.arg(0), name);
    u32 error = 0;
    const u32 node = DosOps::bcpl_add_device(c.d, c.b, name, error);
    u32 ignored = 0;
    if (node != 0 || call_dos(c, dos_lvo::SetIoErr, {error}, ignored)) {
        c.result(node >> 2);
    }
}

// The IORequest of a BPTR a program got from getvec or allocMem.
u32 request_of(BcplCall& c) {
    return c.arg(0) << 2;
}

// setIO(io, command, data, length, offset); data is a BPTR too.
void g_setio(BcplCall& c) {
    const u32 request = request_of(c);
    c.b.w16(request + io_Command, static_cast<u16>(c.arg(1)));
    c.b.w32(request + io_Data, c.arg(2) << 2);
    c.b.w32(request + io_Length, c.arg(3));
    c.b.w32(request + io_Offset, c.arg(4));
}

// openDevice(io, name, unit, flags): -1 or 0. A request with no reply port
// replies to the Process's own, the one port BCPL code has.
void g_opendevice(BcplCall& c) {
    const u32 request = request_of(c);
    if (c.b.r32(request + mn_ReplyPort) == 0) {
        c.b.w32(request + mn_ReplyPort, c.process + pr_MsgPort);
    }
    if (c.b.r16(request + mn_Length) == 0) {
        c.b.w16(request + mn_Length, IOSTD_SIZE);
    }
    CStrings strings(c);
    LibraryCall call{};
    call.a[0] = strings.bstr(c.arg(1));
    call.a[1] = request;
    call.d[0] = c.arg(2);
    call.d[1] = c.arg(3);
    u32 error = 0;
    if (c.b.ok() && call_exec(c, exec_lvo::OpenDevice, call, error)) {
        c.result(static_cast<u8>(error) == 0 ? DOSTRUE : 0);
    }
}

// doIO(io): io_Error.
void g_doio(BcplCall& c) {
    LibraryCall call{};
    call.a[1] = request_of(c);
    u32 error = 0;
    if (call_exec(c, exec_lvo::DoIO, call, error)) {
        c.result(static_cast<u32>(static_cast<i8>(error)));
    }
}

void g_closedevice(BcplCall& c) {
    LibraryCall call{};
    call.a[1] = request_of(c);
    u32 ignored = 0;
    call_exec(c, exec_lvo::CloseDevice, call, ignored);
}

// TR_SETSYSTIME through an open timer.device request; false when the
// device did not take it.
bool set_system_time(BcplCall& c, u32 request, u32 seconds, u32 micros) {
    CStrings strings(c);
    LibraryCall open{};
    open.a[0] = strings.host("timer.device");
    open.a[1] = request;
    open.d[0] = UNIT_VBLANK;
    u32 error = 0;
    if (open.a[0] == 0 || !call_exec(c, exec_lvo::OpenDevice, open, error) ||
        static_cast<u8>(error) != 0) {
        return false;
    }
    c.b.w16(request + io_Command, TR_SETSYSTIME);
    c.b.w32(request + tv_secs, seconds);
    c.b.w32(request + tv_micro, micros);
    LibraryCall io{};
    io.a[1] = request;
    const bool done = c.b.ok() && call_exec(c, exec_lvo::DoIO, io, error) &&
                      static_cast<u8>(error) == 0;
    u32 ignored = 0;
    call_exec(c, exec_lvo::CloseDevice, io, ignored);
    return done;
}

// settime(v): sets the system time to the DateStamp in v; -1, or 0 when it
// was not.
void g_settime(BcplCall& c) {
    const u32 v = c.arg(0) << 2;
    const u32 ticks = c.b.r32(v + ds_Tick);
    constexpr u32 kTicksPerSecond = detail::kTicksPerMinute / 60;
    const u32 seconds = (c.b.r32(v + ds_Days) * detail::kMinutesPerDay +
                         c.b.r32(v + ds_Minute)) * 60 + ticks / kTicksPerSecond;
    const u32 micros = ticks % kTicksPerSecond * (1000000 / kTicksPerSecond);
    c.result(0);
    u32 port = 0;
    if (!c.b.ok() || !call_exec(c, exec_lvo::CreateMsgPort, LibraryCall{}, port) || port == 0) {
        return;
    }
    LibraryCall create{};
    create.a[0] = port;
    create.d[0] = TR_SIZE;
    u32 request = 0;
    u32 ignored = 0;
    if (call_exec(c, exec_lvo::CreateIORequest, create, request) && request != 0) {
        if (set_system_time(c, request, seconds, micros)) {
            c.result(DOSTRUE);
        }
        LibraryCall remove{};
        remove.a[0] = request;
        call_exec(c, exec_lvo::DeleteIORequest, remove, ignored);
    }
    LibraryCall remove{};
    remove.a[0] = port;
    call_exec(c, exec_lvo::DeleteMsgPort, remove, ignored);
}

void g_multiply(BcplCall& c) {
    c.result(c.arg(0) * c.arg(1));
}

void g_divide(BcplCall& c) {
    c.result(DosOps::bcpl_quotient(c.d, c.m, c.arg(0), c.arg(1)).quotient);
}

void g_rem(BcplCall& c) {
    c.result(DosOps::bcpl_quotient(c.d, c.m, c.arg(0), c.arg(1)).remainder);
}

constexpr BcplGlobal kBcplGlobals[] = {
    {-32, g_to_cstr},
    {-31, g_to_bstr},
    {-27, g_dos<dos_lvo::Execute>},
    {-26, g_dos<dos_lvo::IsInteractive>},
    {-25, g_dos<dos_lvo::DateStamp>},
    {-24, g_dos<dos_lvo::SetProtection>},
    {-23, g_dos<dos_lvo::SetComment>},
    {-20, g_clearmem},
    {-19, g_dos<dos_lvo::LoadSeg>},
    {-18, g_dos<dos_lvo::CreateProc>},
    {-17, g_dos<dos_lvo::IoErr>},
    {-16, g_dos<dos_lvo::CurrentDir>},
    {-15, g_dos<dos_lvo::CreateDir>},
    {-14, g_dos<dos_lvo::Info>},
    {-13, g_dos<dos_lvo::ExNext>},
    {-12, g_dos<dos_lvo::Examine>},
    {-11, g_dos<dos_lvo::Lock>},
    {-10, g_dos<dos_lvo::Rename>},
    {-9, g_dos<dos_lvo::DeleteFile>},
    {-8, g_dos<dos_lvo::Seek>},
    {-6, g_dos<dos_lvo::Write>},
    {-3, g_dos<dos_lvo::Read>},
    {-1, g_dos<dos_lvo::Open>},
    {2, g_stop},
    {3, g_multiply},
    {4, g_divide},
    {5, g_rem},
    {6, g_setio},
    {10, g_result2},
    {14, g_findtask},
    {15, g_getbyte},
    {16, g_putbyte},
    {17, g_level},
    {18, g_longjump},
    {19, g_allocmem},
    {21, g_doio},
    {28, g_globin},
    {29, g_getvec},
    {30, g_freevec},
    {31, g_opendevice},
    {32, g_closedevice},
    {35, g_dos<dos_lvo::ParentDir>},
    {36, g_setflags},
    {37, g_testflags},
    {39, g_rootnode},
    {40, g_readinput},
    {43, g_writeoutput},
    {44, g_packstring},
    {45, g_unpackstring},
    {47, g_dos<dos_lvo::Delay>},
    {48, g_sendpkt},
    {51, g_currentdir},
    {53, g_writet},
    {54, g_rdch},
    {55, g_unrdch},
    {56, g_wrch},
    {57, g_readwords},
    {58, g_writewords},
    {59, g_findinput},
    {60, g_findoutput},
    {61, g_dos<dos_lvo::SelectInput>},
    {62, g_dos<dos_lvo::SelectOutput>},
    {63, g_endread},
    {64, g_endwrite},
    {65, g_input},
    {66, g_output},
    {67, g_readn},
    {68, g_newline},
    {69, g_writei},
    {70, g_writen},
    {71, g_writehex},
    {72, g_writeoct},
    {73, g_writes},
    {74, g_writef},
    {75, g_capitalch},
    {76, g_compch},
    {77, g_compstring},
    {78, g_rdargs},
    {79, g_rditem},
    {80, g_findarg},
    {81, g_named<dos_lvo::LoadSeg>},
    {82, g_dos<dos_lvo::UnLoadSeg>},
    {84, g_tidyup},
    {85, g_adddevice},
    {86, g_datstamp},
    {87, g_dos<dos_lvo::WaitForChar>},
    {88, g_execlib},
    {89, g_segment_array},
    {90, g_deleteobj},
    {91, g_renameobj},
    {93, g_dos<dos_lvo::Close>},
    {101, g_execute},
    {102, g_named<dos_lvo::DeviceProc>},
    {103, g_libcall},
    {104, g_fault},
    {105, g_dos<dos_lvo::GetConsoleTask>},
    {106, g_dos<dos_lvo::GetFileSysTask>},
    {107, g_splitname},
    {108, g_named<dos_lvo::Lock, SHARED_LOCK>},
    {109, g_freeobj},
    {110, g_getlong},
    {111, g_putlong},
    {113, g_dos<dos_lvo::DupLock>},
    {114, g_errorreport},
    {115, g_copystring},
    {123, g_named<dos_lvo::Lock, SHARED_LOCK>},
    {124, g_finddevinfo},
    {125, g_named<dos_lvo::CreateDir>},
    {128, g_settime},
    {134, g_findcli},
};

struct BcplTable {
    BcplHandler fn[kSlots];
};

constexpr BcplTable kByNumber = [] {
    BcplTable t{};
    for (const BcplGlobal& g : kBcplGlobals) {
        t.fn[g.number + kNegative] = g.fn;
    }
    return t;
}();

}

DosOps::BcplQuotient DosOps::bcpl_quotient(Dos& d, Machine& m, u32 dividend, u32 divisor) {
    const i32 a = static_cast<i32>(dividend);
    const i32 b = static_cast<i32>(divisor);
    if (b == 0) {
        Bus bus(m);
        char name[kMaxName];
        read_cli_bstr_host(bus, d.cur().process, cli_CommandName, name, sizeof name);
        LogLine().text("dos: BCPL divide by zero in ").text(name).send();
        return {0, dividend};
    }
    if (a == INT32_MIN && b == -1) {
        return {dividend, 0};
    }
    // Truncated toward zero with the dividend's sign, as DIVS does.
    return {static_cast<u32>(a / b), static_cast<u32>(a % b)};
}

void DosOps::bcpl_multiply(void*, Machine& m) {
    m.cpu.d[1] *= m.cpu.d[2];
}

void DosOps::bcpl_divide(void* ctx, Machine& m) {
    const BcplQuotient q = bcpl_quotient(of(ctx), m, m.cpu.d[1], m.cpu.d[2]);
    m.cpu.d[1] = q.quotient;
    m.cpu.d[2] = q.remainder;
}

void DosOps::bcpl_unimplemented(Dos& d, Machine& m, i32 global) {
    Dos::ProcContext& p = d.cur();
    Bus b(m);
    char name[kMaxName];
    read_cli_bstr_host(b, p.process, cli_CommandName, name, sizeof name);
    if (name[0] == '\0') {
        copy_cstr(name, "program", sizeof name);
    }
    char line[kMaxName + 64];
    u32 at = 0;
    const auto add = [&line, &at](const char* s) {
        for (; *s != '\0' && at + 1 < sizeof line; ++s) {
            line[at++] = *s;
        }
    };
    char number[12];
    u32 digits = sizeof number - 1;
    number[digits] = '\0';
    u32 magnitude = static_cast<u32>(global < 0 ? -global : global);
    do {
        number[--digits] = static_cast<char>('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude != 0);
    add(name);
    add(global < 0 ? " called BCPL global -" : " called BCPL global ");
    add(number + digits);
    add(", which is not supported");
    line[at] = '\0';
    LogLine().text("dos: ").text(line).send();
    const Dos::ConsoleBinding& c = d.consoles_[d.console_for_process(p.process)];
    if (c.write != nullptr) {
        c.write(c.write_ctx, reinterpret_cast<const u8*>(line), at);
        const u8 newline = '\n';
        c.write(c.write_ctx, &newline, 1);
    }
    p.exited = p.running;
    p.exit_code = kUnsupportedCode;
    d.set_context_error(p, ERROR_ACTION_NOT_KNOWN);
    if (m.cpu.exit == ExitReason::None) {
        m.cpu.d[0] = kUnsupportedCode;
        m.cpu.exit = ExitReason::Halt;
    }
}

// Every global's stub comes here: the stub's place gives the global.
void DosOps::bcpl_global(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 stubs = d.bcpl_.block + kStubsAt;
    const u32 at = m.cpu.pc - 2;
    if (at < stubs || at >= stubs + kSlots * kStubBytes || (at - stubs) % kStubBytes != 0) {
        // Code that copied a stub elsewhere.
        LogLine().text("dos: BCPL global reached from ").hex(at).send();
        m.cpu.exit = ExitReason::Unimplemented;
        return;
    }
    const i32 global = static_cast<i32>((at - stubs) / kStubBytes) - kNegative;
    const BcplHandler fn = kByNumber.fn[global + kNegative];
    if (fn == nullptr) {
        bcpl_unimplemented(d, m, global);
        return;
    }
    // A task that is no process has the boot process's context, which the
    // globals must not end or change for it.
    Dos::ProcContext& p = d.cur();
    const u32 task = d.exec_->this_task();
    if (task != p.process && task != p.command_task) {
        LogLine().text("dos: BCPL global called by a task that is no process ").hex(task).send();
        m.cpu.d[1] = 0;
        return;
    }
    p.bcpl_called = true;
    BcplCall c{d, m, b, *d.exec_, d.base_, d.bcpl_.block, d.cur().process};
    fn(c);
}

bool DosOps::bcpl_init(Dos& d, Machine& m, Exec& exec) {
    d.bcpl_.global_id = m.jit->add_native(bcpl_global, &d, "BCPL global");
    const u16 multiply = m.jit->add_native(bcpl_multiply, &d, "BCPL multiply");
    const u16 divide = m.jit->add_native(bcpl_divide, &d, "BCPL divide");
    d.bcpl_.block = exec.alloc_mem(kBlockBytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (d.bcpl_.global_id == 0 || multiply == 0 || divide == 0 || d.bcpl_.block == 0) {
        return false;
    }
    Bus b(m);
    const u32 block = d.bcpl_.block;
    const auto code = [&b](u32 at, const auto& words) {
        for (const u16 word : words) {
            b.w16(at, word);
            at += 2;
        }
    };
    code(block + kCallAt, kCallRoutine);
    code(block + kReturnAt, kReturnRoutine);
    b.w16(block + kMultiplyAt, kBranchToMultiply);
    b.w16(block + kDivideAt, static_cast<u16>(native::kALine | divide));
    b.w16(block + kDivideAt + 2, native::kRts);
    b.w16(block + kDivideAt + 4, static_cast<u16>(native::kALine | multiply));
    b.w16(block + kDivideAt + 6, native::kRts);
    // The segment: no next one, a section of three longs that ends its
    // empty table with the highest global it has.
    b.w32(block + kSegmentAt + 4, 3);
    b.w32(block + kSegmentAt + 12, kHighest);
    b.w32(block + kSegArrayAt, 1);
    b.w32(block + kSegArrayAt + 4, (block + kSegmentAt) >> 2);
    for (u32 slot = 0; slot < kSlots; ++slot) {
        const u32 stub = block + kStubsAt + slot * kStubBytes;
        b.w16(stub, static_cast<u16>(native::kALine | d.bcpl_.global_id));
        b.w16(stub + 2, kJumpA6);
        const i32 global = static_cast<i32>(slot) - kNegative;
        b.w32(block + kVectorAt + slot * 4, is_data_global(global) ? 0 : stub);
    }
    const u32 globals = block + kGlobalsAt;
    b.w32(globals, kHighest);
    b.w32(d.base_ + dl_GV, globals);
    b.w32(d.base_ + dl_A2, globals);
    b.w32(d.base_ + dl_A5, block + kCallAt);
    b.w32(d.base_ + dl_A6, block + kReturnAt);
    return b.ok();
}

void DosOps::bcpl_fill_process(const Dos& d, Bus& b, u32 process) {
    b.w32(process + pr_GlobVec, d.bcpl_.block + kGlobalsAt);
    b.w32(process + pr_SegList, (d.bcpl_.block + kSegArrayAt) >> 2);
}

void DosOps::bcpl_entry_registers(const Dos& d, CpuState& cpu, u32 lower) {
    cpu.a[1] = lower;  // the BCPL stack grows up from here
    cpu.a[2] = d.bcpl_.block + kGlobalsAt;
    cpu.a[5] = d.bcpl_.block + kCallAt;
    cpu.a[6] = d.bcpl_.block + kReturnAt;
}

namespace {

// A node's name as the list gives it.
void node_name(Bus& b, u32 node, char (&out)[kMaxName]) {
    DosOps::read_bstr_guest(b, b.r32(node + dol_Name), out, sizeof out);
}

}

u32 DosOps::bcpl_add_device(Dos& d, Bus& b, const char* name, u32& error) {
    const u32 length = length_of(name);
    if (length == 0 || length > kMaxComponent) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return 0;
    }
    LockSet locks(*d.exec_);
    if (!take_dos_list(d, true, locks)) {
        error = ERROR_OBJECT_IN_USE;
        return 0;
    }
    const auto taken = [&d, name, length] {
        return d.user_entries_.find_if([&d, name, length](const Dos::UserEntry& u) {
            Bus node(*d.m_);
            char other[kMaxName];
            if (bcpl_node_bytes(d, u.node) == 0) {
                return false;
            }
            node_name(node, u.node, other);
            return same_name(name, length, other);
        }) != nullptr;
    };
    // The code may have taken the name out of the list just before.
    if (taken() || find_assign(d, name, length) != nullptr) {
        bcpl_adopt_dos_list(d);
    }
    if (taken() || is_volume_or_device(d, name, length) ||
        find_assign(d, name, length) != nullptr) {
        error = ERROR_OBJECT_EXISTS;
        return 0;
    }
    // The node first: a patch of AllocMem may change the entries.
    const u32 node = new_dos_entry(d, b, name, DLT_DEVICE);
    Dos::UserEntry* e = node != 0 ? d.user_entries_.add() : nullptr;
    if (e == nullptr) {
        if (node != 0) {
            d.exec_->free_mem(node, made_entry_bytes(b, node));
        }
        error = ERROR_NO_FREE_STORE;
        return 0;
    }
    e->node = node;
    e->dos_made = true;
    relink_dos_list(d, b);
    return node;
}

void DosOps::bcpl_adopt_dos_list(Dos& d) {
    LockSet locks(*d.exec_);
    if (!take_dos_list(d, true, locks)) {
        return;
    }
    // The chain is read once, and without faulting: a node found bad below
    // says nothing about the others.
    const GuestMemory& mem = d.m_->mem;
    const u32 limit = Dos::Bcpl::kMaxChain + 2 * d.archives_.size();
    if (!d.bcpl_.chain.resize(limit, 0)) {
        LogLine().text("dos: no memory to read the DOS list").send();
        return;
    }
    u32* const chain = d.bcpl_.chain.begin();
    u32 count = 0;
    u32 link = 0;
    bool read = mem.read32(dos_list_head(d), link);
    for (; read && link != 0 && count < limit; ++count) {
        chain[count] = link << 2;
        read = mem.read32((link << 2) + dol_Next, link);
    }
    // A chain that does not end says nothing about what was taken out.
    if (!read || link != 0) {
        LogLine().text("dos: the DOS list is broken").send();
        return;
    }
    const auto linked = [chain, count](u32 sought) {
        return std::find(chain, chain + count, sought) != chain + count;
    };
    const auto drop = [&d](u32 node, u32 bytes) {
        Dos::Bcpl::Dropped& slot = d.bcpl_.dropped[d.bcpl_.next_dropped];
        if (slot.node != 0) {
            LogLine().text("dos: DosList node ").hex(slot.node).text(" never freed").send();
        }
        slot = {node, bytes};
        d.bcpl_.next_dropped = (d.bcpl_.next_dropped + 1) % Dos::Bcpl::kMaxDropped;
    };
    bool changed = false;
    // An assign whose node left the chain: the code that unlinked it frees
    // the first lock and the node; the other locks are dos's.
    while (Dos::AssignEntry* e = d.assigns_.find_if([&linked](const Dos::AssignEntry& a) {
               return a.node != 0 && !linked(a.node);
           })) {
        for (u32 i = 1; i < e->dir_count; ++i) {
            release_lock(d, e->locks[i]);
        }
        drop(e->node, e->node_bytes);
        d.assigns_.remove(e);
        changed = true;
    }
    while (Dos::UserEntry* u = d.user_entries_.find_if(
               [&linked](const Dos::UserEntry& entry) { return !linked(entry.node); })) {
        const u32 bytes = u->dos_made ? bcpl_node_bytes(d, u->node) : 0;
        if (bytes != 0) {
            drop(u->node, bytes);
        }
        d.user_entries_.remove(u);
        changed = true;
    }
    // A node of adddevice's that became a directory with a lock is an assign,
    // which owns that lock.
    const auto became_assign = [&d](const Dos::UserEntry& u) {
        Bus b(*d.m_);
        if (!u.dos_made || bcpl_node_bytes(d, u.node) == 0 ||
            b.r32(u.node + dol_Type) != DLT_DIRECTORY) {
            return false;
        }
        const Dos::LockSlot* lock = find_lock_slot(d, b.r32(u.node + dol_Lock));
        char name[kMaxName];
        node_name(b, u.node, name);
        const u32 length = length_of(name);
        return lock != nullptr && lock->entry.is_dir && length <= kMaxComponent &&
               !is_volume_or_device(d, name, length) && find_assign(d, name, length) == nullptr;
    };
    while (Dos::UserEntry* u = d.user_entries_.find_if(became_assign)) {
        Dos::AssignEntry* e = d.assigns_.add();
        if (e == nullptr) {
            Bus b(*d.m_);
            table_full(d, b, "assign", Dos::kMaxAssigns);
            break;
        }
        Bus b(*d.m_);
        const u32 node = u->node;
        const u32 lock = b.r32(node + dol_Lock);
        char name[kMaxName];
        node_name(b, node, name);
        e->type = DLT_DIRECTORY;
        copy_cstr(e->name, name, sizeof e->name);
        e->locks[0] = lock;
        e->dir_count = 1;
        e->path[0] = '\0';
        e->node = node;
        e->node_bytes = made_entry_bytes(b, node);
        const i64 user = lock_slot(d, lock);
        if (user >= 0) {
            d.lock_slots_[user].owner = 0;
        }
        if (b.r32(node + dol_Task) == 0) {
            b.w32(node + dol_Task, port_for_volume(d, find_lock_slot(d, lock)->entry.volume));
        }
        d.user_entries_.remove(u);
        changed = true;
    }
    if (changed) {
        Bus b(*d.m_);
        relink_dos_list(d, b);
    }
}

void DosOps::bcpl_command_ended(Dos& d, Dos::ProcContext& p, bool take_path) {
    if (p.bcpl_called) {
        p.bcpl_called = false;
        bcpl_adopt_dos_list(d);
        if (take_path) {
            bcpl_adopt_path(d, p);
        }
    }
}

void DosOps::bcpl_adopt_path(Dos& d, Dos::ProcContext& p) {
    if (p.cli == 0) {
        return;
    }
    Bus b(*d.m_);
    u32 nodes[Dos::kMaxPathDirs];
    u32 locks[Dos::kMaxPathDirs];
    u32 count = 0;
    u32* const old_nodes = p.path_nodes;
    u32* const old_end = old_nodes + p.path_count;
    u32 node = b.r32(p.cli + cli_CommandDir) << 2;
    // Bounded, as the chain may loop.
    for (u32 n = 0; node != 0 && n < 4 * Dos::kMaxPathDirs; ++n) {
        const u32 next = b.r32(node) << 2;
        const u32 lock = b.r32(node + 4);
        if (!b.ok()) {
            break;
        }
        const u32* const old = std::find(old_nodes, old_end, node);
        const bool ours = old != old_end && p.path_locks[old - old_nodes] == lock;
        const bool listed = std::find(locks, locks + count, lock) != locks + count;
        if (count < Dos::kMaxPathDirs && !listed && (ours || lock_slot(d, lock) >= 0)) {
            u32 kept = node;
            if (!ours) {
                kept = d.exec_->alloc_mem(kPathNodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
                if (kept == 0) {
                    break;
                }
                b.w32(kept + 4, lock);
                (void)free_getvec(*d.exec_, *d.m_, node);
                // The lock may be one the path had; if not, it was the
                // command's and now stays.
                const i64 slot = lock_slot(d, lock);
                if (slot >= 0) {
                    d.lock_slots_[slot].owner = 0;
                }
            }
            nodes[count] = kept;
            locks[count++] = lock;
        }
        node = next;
    }
    for (u32 i = 0; i < p.path_count; ++i) {
        if (std::find(nodes, nodes + count, p.path_nodes[i]) == nodes + count) {
            d.exec_->free_mem(p.path_nodes[i], kPathNodeBytes);
        }
        if (std::find(locks, locks + count, p.path_locks[i]) == locks + count) {
            free_user_lock(d, p.path_locks[i]);
        }
    }
    std::copy(nodes, nodes + count, p.path_nodes);
    std::copy(locks, locks + count, p.path_locks);
    p.path_count = count;
    Bus links(*d.m_);
    links.w32(p.cli + cli_CommandDir, count != 0 ? nodes[0] >> 2 : 0);
    for (u32 i = 0; i < count; ++i) {
        links.w32(nodes[i], i + 1 < count ? nodes[i + 1] >> 2 : 0);
    }
}

bool DosOps::bcpl_path_node(const Dos& d, u32 at) {
    for (u32 i = 0; i < d.procs_.size(); ++i) {
        const Dos::ProcContext& p = d.procs_[i];
        if (p.used && std::find(p.path_nodes, p.path_nodes + p.path_count, at) !=
                          p.path_nodes + p.path_count) {
            return true;
        }
    }
    return false;
}

bool DosOps::bcpl_started_with(Dos& d, u32 fh) {
    const Dos::ProcContext& p = d.cur();
    return fh == p.start_in || fh == p.start_out;
}

bool DosOps::bcpl_path_lock(const Dos& d, u32 bptr) {
    for (u32 i = 0; i < d.procs_.size(); ++i) {
        const Dos::ProcContext& p = d.procs_[i];
        if (p.used && std::find(p.path_locks, p.path_locks + p.path_count, bptr) !=
                          p.path_locks + p.path_count) {
            return true;
        }
    }
    return false;
}

u32 DosOps::bcpl_node_bytes(Dos& d, u32 node) {
    const GuestMemory& mem = d.m_->mem;
    u32 name = 0;
    u32 first = 0;  // the BSTR's length byte and three characters
    if (!mem.read32(node + dol_Name, name) || !mem.read32(name << 2, first)) {
        return 0;
    }
    return DosList_SIZEOF + align4(1 + (first >> 24) + 1);
}

bool DosOps::bcpl_dos_holds(Dos& d, u32 at) {
    const auto within = [at](u32 node, u32 bytes) { return at >= node && at < node + bytes; };
    return std::any_of(std::begin(d.bcpl_.dropped), std::end(d.bcpl_.dropped),
                       [&within](const Dos::Bcpl::Dropped& x) {
                           return x.node != 0 && within(x.node, x.bytes);
                       }) ||
           within(d.block_, d.block_bytes_) || within(d.bcpl_.block, kBlockBytes) ||
           d.assigns_.find_if([&within](const Dos::AssignEntry& e) {
               return e.node != 0 && within(e.node, e.node_bytes);
           }) != nullptr ||
           d.user_entries_.find_if([&d, &within, at](const Dos::UserEntry& u) {
               Bus b(*d.m_);
               return u.dos_made ? within(u.node, bcpl_node_bytes(d, u.node))
                                 : at == u.node || at == b.r32(u.node + dol_Name) << 2;
           }) != nullptr;
}

bool DosOps::bcpl_free_dos_memory(Dos& d, u32 at) {
    // Path frees each node it walks; it goes when the command ends.
    if (bcpl_path_node(d, at)) {
        return true;
    }
    {
        LockSet reading(*d.exec_);
        if (!share_dos_list(d, reading)) {
            return true;
        }
        if (!bcpl_dos_holds(d, at)) {
            return false;
        }
    }
    // The code may have just taken it out of the list.
    bcpl_adopt_dos_list(d);
    LockSet changing(*d.exec_);
    if (!take_dos_list(d, true, changing)) {
        return true;
    }
    for (Dos::Bcpl::Dropped& dropped : d.bcpl_.dropped) {
        if (dropped.node == 0 || at < dropped.node || at >= dropped.node + dropped.bytes) {
            continue;
        }
        // The name lies inside its node and goes with it.
        if (at == dropped.node) {
            const u32 bytes = dropped.bytes;
            dropped = {};
            d.exec_->free_mem(at, bytes);
        }
        return true;
    }
    const bool live = bcpl_dos_holds(d, at);
    if (live) {
        LogLine().text("dos: BCPL freevec of ").hex(at).text(" refused, dos uses it").send();
    }
    return live;
}

bool DosOps::bcpl_assign_may_hold(Dos& d, u32 bptr) {
    return assign_lock_slot(d, bptr) >= 0 ||
           d.assigns_.find_if([bptr](const Dos::AssignEntry& e) {
               return std::find(e.locks, e.locks + e.dir_count, bptr) != e.locks + e.dir_count;
           }) != nullptr ||
           d.user_entries_.find_if([&d, bptr](const Dos::UserEntry& u) {
               Bus b(*d.m_);
               return u.dos_made && b.r32(u.node + dol_Lock) == bptr;
           }) != nullptr;
}

bool DosOps::bcpl_free_assign_lock(Dos& d, u32 bptr) {
    {
        LockSet reading(*d.exec_);
        if (!share_dos_list(d, reading)) {
            return true;
        }
        if (bptr == 0 || !bcpl_assign_may_hold(d, bptr)) {
            return false;
        }
    }
    // The code may have just taken the assign out of the list.
    bcpl_adopt_dos_list(d);
    LockSet changing(*d.exec_);
    if (!take_dos_list(d, true, changing)) {
        return true;
    }
    // An assign made of a lock holds a program's own lock, not one of dos's
    // assign locks.
    const bool held = d.assigns_.find_if([bptr](const Dos::AssignEntry& e) {
        return std::find(e.locks, e.locks + e.dir_count, bptr) != e.locks + e.dir_count;
    }) != nullptr;
    if (held) {
        LogLine().text("dos: BCPL freeobj of the lock of an assign ").hex(bptr).send();
    } else if (assign_lock_slot(d, bptr) >= 0) {
        release_lock(d, bptr);
    } else {
        return false;
    }
    return true;
}

bool DosOps::bcpl_global_within(const Dos& d, u32 lo, u32 hi) {
    for (u32 slot = 0; slot < kSlots; ++slot) {
        u32 value = 0;
        if (d.m_->mem.read32(d.bcpl_.block + kVectorAt + slot * 4, value) && value >= lo &&
            value < hi) {
            return true;
        }
    }
    return false;
}

u32 Dos::bcpl_global_vector() const {
    return bcpl_.block != 0 ? bcpl_.block + kGlobalsAt : 0;
}

}
