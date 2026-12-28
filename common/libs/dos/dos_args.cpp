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

#include "dos_internal.hpp"

namespace hombre {

using namespace dos_detail;

namespace {

constexpr u32 kMaxLine = Dos::kMaxArgs + 1;  // a ReadArgs line, its newline included
constexpr u32 kMaxTemplate = 2048;
constexpr u32 kMaxItems = 100;  // MAX_TEMPLATE_ITEMS of dos/rdargs.h
constexpr u32 kMaxMulti = kMaxLine / 2 + 2;  // items of one line: a byte and a separator each
constexpr u32 kMaxPrompts = 4;

// Parses a ReadArgs number: an optional sign, then decimal digits, or hex
// digits after '$' or "0x". Leading blanks are skipped. The value wraps
// modulo 2^32 as AmigaDOS's does.
bool parse_number(const char* s, u32& out) {
    while (*s == ' ' || *s == '\t') {
        ++s;
    }
    bool negative = false;
    if (*s == '+' || *s == '-') {
        negative = *s == '-';
        ++s;
    }
    u32 base = 10;
    if (*s == '$') {
        base = 16;
        ++s;
    } else if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s += 2;
    }
    u32 value = 0;
    u32 digits = 0;
    for (;; ++s, ++digits) {
        const char c = *s;
        u32 d = 0;
        if (c >= '0' && c <= '9') {
            d = static_cast<u32>(c - '0');
        } else if (base == 16 && upper(c) >= 'A' && upper(c) <= 'F') {
            d = static_cast<u32>(upper(c) - 'A' + 10);
        } else {
            break;
        }
        value = value * base + d;
    }
    if (digits == 0 || *s != '\0') {
        return false;
    }
    out = negative ? 0u - value : value;
    return true;
}

// --- ReadArgs parsing --------------------------------------------------------

// Template item flags.
constexpr u8 kRequired = 0x80;  // /A
constexpr u8 kKeyword = 0x40;   // /K
constexpr u8 kMultiple = 0x20;  // /M
constexpr u8 kTypeMask = 0x07;
constexpr u8 kNormal = 0;
constexpr u8 kSwitch = 1;       // /S, a keyword
constexpr u8 kToggle = 2;       // /T, a keyword
constexpr u8 kNumeric = 3;      // /N
constexpr u8 kRest = 4;         // /F

u8 modifier_flags(char c) {
    switch (upper(c)) {
    case 'A': return kRequired;
    case 'K': return kKeyword;
    case 'M': return kMultiple;
    case 'S': return kSwitch | kKeyword;
    case 'T': return kToggle | kKeyword;
    case 'N': return kNumeric;
    case 'F': return kRest;
    default: return 0;  // unknown modifiers are ignored, as AmigaDOS does
    }
}

// The item of the template a keyword names, or -1. Names are separated by
// '=' within an item and end at '/', ',' or the end.
i64 find_keyword(const char* tmpl, const char* word) {
    i64 item = 0;
    const char* t = tmpl;
    for (;;) {
        const char* w = word;
        while (*w != '\0' && upper(*w) == upper(*t)) {
            ++w;
            ++t;
        }
        if (*w == '\0' && (*t == '\0' || *t == '=' || *t == '/' || *t == ',')) {
            return item;
        }
        // On to the next name: after '=' or ','.
        for (;; ++t) {
            if (*t == '\0') {
                return -1;
            }
            if (*t == '=') {
                ++t;
                break;
            }
            if (*t == ',') {
                ++t;
                ++item;
                break;
            }
        }
    }
}

enum class Item { Nothing, Equal, Quoted, Unquoted, Error };

constexpr i64 kEnd = -1;

}

namespace dos_detail {

// One line being parsed: the text, always ending in '\n', and the strings
// taken from it, each NUL-terminated, in pool.
struct ArgLine {
    char text[kMaxLine + 1];
    u32 length;
    u32 pos;
    char pool[kMaxLine + 2];
    u32 used;
    u32 begin;  // where the last item read began, past its blanks

    i64 next() { return pos < length ? static_cast<u8>(text[pos++]) : kEnd; }

    void unget(i64 c) {
        if (c != kEnd) {
            --pos;
        }
    }

    bool store(i64 c) {
        if (used == sizeof pool) {
            return false;
        }
        pool[used++] = static_cast<char>(c);
        return true;
    }

    // Reads one item as AmigaDOS ReadItem does. Leading blanks are
    // skipped; a newline, NUL, ';' or the end gives Nothing and stays to
    // be read again; '=' alone is Equal. A quoted item takes *" for ",
    // *N for a newline, *E for escape and *x for x, and runs to its
    // closing quote; a line that ends first is an Error. An unquoted item
    // ends at a blank, '=', newline, NUL or the end; the blank or '=' is
    // read with it. The text goes into pool at start.
    Item read(u32& start) {
        start = used;
        i64 c = next();
        while (c == ' ' || c == '\t') {
            c = next();
        }
        begin = pos - (c == kEnd ? 0 : 1);
        if (c == kEnd || c == '\n' || c == 0 || c == ';') {
            unget(c);
            return Item::Nothing;
        }
        if (c == '=') {
            return Item::Equal;
        }
        if (c == '"') {
            for (;;) {
                c = next();
                if (c == '*') {
                    c = next();
                    if (c == kEnd || c == '\n' || c == 0) {
                        unget(c);
                        return Item::Error;
                    }
                    if (c == 'n' || c == 'N') {
                        c = '\n';
                    } else if (c == 'e' || c == 'E') {
                        c = 0x1B;
                    }
                } else if (c == kEnd || c == '\n' || c == 0) {
                    unget(c);
                    return Item::Error;
                } else if (c == '"') {
                    return store(0) ? Item::Quoted : Item::Error;
                }
                if (!store(c)) {
                    return Item::Error;
                }
            }
        }
        for (;;) {
            if (!store(c)) {
                return Item::Error;
            }
            c = next();
            if (c == kEnd || c == 0 || c == ' ' || c == '\t' || c == '\n' || c == '=') {
                if (c == kEnd || c == 0 || c == '\n') {
                    unget(c);
                }
                return store(0) ? Item::Unquoted : Item::Error;
            }
        }
    }

    // The rest of the line from position from, up to its newline,
    // appended to pool.
    bool store_rest(u32 from) {
        for (u32 i = from; i < length && text[i] != '\n' && text[i] != 0; ++i) {
            if (!store(text[i])) {
                return false;
            }
        }
        pos = length;
        return store(0);
    }
};

}

namespace {

// The parse of a line against a template: for each item the pool offset of
// its text (or -1), and the strings of the /M item.
struct ArgResult {
    char tmpl[kMaxTemplate + 1];
    u8 flags[kMaxItems + 1];
    u32 items;
    i64 value[kMaxItems + 1];
    bool set[kMaxItems + 1];  // /S and /T given
    u32 multi[kMaxMulti];
    u32 multi_count;
    i64 multi_item;           // the template's /M item, or -1
};

// Parses the template into the item flags and modifier flags; 0, or
// ERROR_BAD_TEMPLATE. The template may be the one in r already.
u32 compile_template(const char* tmpl, ArgResult& r) {
    r.items = 1;
    u32 length = 0;
    for (;; ++length) {
        if (length == kMaxTemplate) {
            return ERROR_BAD_TEMPLATE;
        }
        const char c = tmpl[length];
        r.tmpl[length] = c;
        if (c == '\0') {
            break;
        }
        r.items += c == ',' ? 1 : 0;
    }
    if (r.items > kMaxItems) {
        return ERROR_BAD_TEMPLATE;
    }
    for (u8& f : r.flags) {
        f = 0;
    }
    for (u32 i = 0, item = 0; i < length; ++i) {
        if (r.tmpl[i] == ',') {
            ++item;
        } else if (r.tmpl[i] == '/') {
            r.flags[item] |= modifier_flags(r.tmpl[i + 1]);  // tmpl[length] is the NUL
        }
    }
    return 0;
}

// Fills result from the line; 0, or the IoErr code.
u32 parse_args(ArgLine& line, ArgResult& r) {
    for (u32 i = 0; i <= r.items; ++i) {
        r.value[i] = -1;
        r.set[i] = false;
    }
    r.multi_count = 0;
    r.flags[r.items] = kMultiple;  // takes what no item does
    for (u32 arg = 0; arg <= r.items;) {
        u32 next = arg + 1;
        if ((r.flags[arg] & kKeyword) != 0 || r.value[arg] >= 0 || r.set[arg]) {
            arg = next;
            continue;
        }
        u32 start = 0;
        Item kind = line.read(start);
        if (kind == Item::Unquoted) {
            const i64 key = find_keyword(r.tmpl, line.pool + start);
            if (key >= 0 && key < r.items && r.value[key] < 0 && !r.set[key]) {
                line.used = start;  // the keyword itself is not kept
                next = arg;
                arg = static_cast<u32>(key);
                const u8 type = r.flags[arg] & kTypeMask;
                if (type != kSwitch && type != kToggle) {
                    kind = line.read(start);
                    if (kind == Item::Equal) {
                        kind = line.read(start);
                    }
                    if (kind != Item::Quoted && kind != Item::Unquoted && kind != Item::Error) {
                        return ERROR_KEY_NEEDS_ARG;
                    }
                }
            }
        }
        if (kind == Item::Equal) {
            return ERROR_BAD_TEMPLATE;
        }
        if (kind == Item::Error) {
            return ERROR_LINE_TOO_LONG;
        }
        if (kind == Item::Nothing) {
            break;
        }
        const u8 type = r.flags[arg] & kTypeMask;
        if (type == kRest) {
            // An unquoted start is taken as it stands in the line, blanks
            // and '=' included; a quoted one keeps its unquoted text and
            // goes on with the line after its closing quote.
            bool stored = false;
            if (kind == Item::Unquoted) {
                line.used = start;
                stored = line.store_rest(line.begin);
            } else {
                --line.used;
                stored = line.store_rest(line.pos);
            }
            if (!stored) {
                return ERROR_LINE_TOO_LONG;
            }
            r.value[arg] = start;
            break;
        }
        if ((r.flags[arg] & kMultiple) != 0) {
            if (r.multi_count == kMaxMulti) {
                return ERROR_LINE_TOO_LONG;
            }
            r.multi[r.multi_count++] = start;
            next = arg;
        } else if (type == kSwitch || type == kToggle) {
            r.set[arg] = true;
        } else {
            r.value[arg] = start;
        }
        arg = next;
    }

    // Required items still empty take the last arguments of the /M item.
    for (u32 arg = r.items; arg-- > 0;) {
        if ((r.flags[arg] & kRequired) == 0 || (r.flags[arg] & kMultiple) != 0 ||
            r.value[arg] >= 0 || r.set[arg]) {
            continue;
        }
        if ((r.flags[arg] & kKeyword) != 0) {
            return ERROR_TOO_MANY_ARGS;  // AmigaDOS's "wrong number of arguments"
        }
        if (r.multi_count == 0) {
            return ERROR_REQUIRED_ARG_MISSING;
        }
        r.value[arg] = r.multi[--r.multi_count];
    }
    r.multi_item = -1;
    for (u32 arg = 0; arg < r.items; ++arg) {
        if ((r.flags[arg] & kMultiple) != 0) {
            r.multi_item = arg;
            if ((r.flags[arg] & kRequired) != 0 && r.multi_count == 0) {
                return ERROR_REQUIRED_ARG_MISSING;
            }
            break;
        }
    }
    if (r.multi_item < 0 && r.multi_count != 0) {
        return ERROR_TOO_MANY_ARGS;
    }
    return 0;
}

}

// --- ReadArgs --------------------------------------------------------------

// The next line of the console's input, its newline included; false if
// it is longer than a line can be (it is read all the same).
bool DosOps::console_line(Dos& d, ArgLine& line) {
    Dos::ProcContext& p = d.cur();
    if (p.input_pos >= p.input_length) {
        refill_console(d);
    }
    u32 n = 0;
    bool fits = true;
    while (p.input_pos < p.input_length) {
        const char c = p.input[p.input_pos++];
        if (n < kMaxLine) {
            line.text[n++] = c;
        } else {
            fits = false;
        }
        if (c == '\n') {
            break;
        }
    }
    if (n == 0 || line.text[n - 1] != '\n') {
        if (n == kMaxLine) {
            fits = false;
        } else {
            line.text[n++] = '\n';
        }
    }
    line.length = n;
    return fits;
}

bool DosOps::is_question(const ArgLine& line) {
    u32 n = line.length;
    while (n > 0 && (line.text[n - 1] == '\n' || line.text[n - 1] == ' ' ||
                     line.text[n - 1] == '\t')) {
        --n;
    }
    u32 i = 0;
    while (i < n && (line.text[i] == ' ' || line.text[i] == '\t')) {
        ++i;
    }
    return n == i + 1 && line.text[i] == '?';
}

// ReadArgs(template, array, rdargs). The line is the RDArgs' CSource
// when it has a buffer, otherwise the next line of the console. The
// strings, numbers and /M lists go into one block from exec that
// FreeArgs gives back, with the RDArgs if ReadArgs made it.
void DosOps::read_args(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 tmpl_addr = m.cpu.d[1];
    const u32 array = m.cpu.d[2];
    u32 rdargs = m.cpu.d[3];

    ArgResult r;
    u32 tl = 0;
    for (;; ++tl) {
        if (tl == kMaxTemplate) {
            fail(d, b, ERROR_BAD_TEMPLATE, 0);
            return;
        }
        const u32 c = b.r8(tmpl_addr + tl);
        if (!b.ok()) {
            return;
        }
        r.tmpl[tl] = static_cast<char>(c);
        if (c == 0) {
            break;
        }
    }
    const u32 template_error = compile_template(r.tmpl, r);
    if (template_error != 0) {
        fail(d, b, template_error, 0);
        return;
    }

    ArgLine line;
    line.pos = 0;
    line.used = 0;
    u32 source = 0;  // the CSource's buffer, 0 for the console
    u32 source_start = 0;
    u32 source_length = 0;
    if (rdargs != 0) {
        source = b.r32(rdargs + RDA_Source + CS_Buffer);
        const u32 length = b.r32(rdargs + RDA_Source + CS_Length);
        const u32 cur = b.r32(rdargs + RDA_Source + CS_CurChr);
        if (!b.ok()) {
            return;
        }
        if (source != 0) {
            source_start = cur;
            source_length = (length & 0x80000000) == 0 && cur < length ? length - cur : 0;
            if (source_length > kMaxLine) {
                fail(d, b, ERROR_LINE_TOO_LONG, 0);
                return;
            }
            for (u32 i = 0; i < source_length; ++i) {
                line.text[i] = static_cast<char>(b.r8(source + cur + i));
            }
            if (!b.ok()) {
                return;
            }
            line.text[source_length] = '\n';
            line.length = source_length + 1;
        }
    }
    if (source == 0) {
        bool fits = console_line(d, line);
        // A lone '?' asks for the template, and then for the line.
        for (u32 n = 0; fits && n < kMaxPrompts && is_question(line); ++n) {
            const u32 fh = b.r32(d.cur().process + pr_COS);
            if (!b.ok()) {
                return;
            }
            const i64 slot = handle_slot(d, fh);
            if (slot >= 0) {
                Sink out(d, b, static_cast<u32>(slot));
                out.text(r.tmpl);
                out.text(": ");
                out.flush();
            }
            fits = console_line(d, line);
        }
        if (!fits) {
            fail(d, b, ERROR_LINE_TOO_LONG, 0);
            return;
        }
    }

    const u32 error = parse_args(line, r);
    if (source != 0) {
        const u32 read = line.pos < source_length ? line.pos : source_length;
        b.w32(rdargs + RDA_Source + CS_CurChr, source_start + read);
    }
    if (!b.ok()) {
        return;
    }
    if (error != 0) {
        fail(d, b, error, 0);
        return;
    }

    // Numbers are checked before anything is allocated.
    u32 numbers = 0;
    for (u32 arg = 0; arg < r.items; ++arg) {
        if ((r.flags[arg] & kTypeMask) != kNumeric) {
            continue;
        }
        u32 v = 0;
        if (static_cast<i64>(arg) == r.multi_item) {
            for (u32 k = 0; k < r.multi_count; ++k) {
                if (!parse_number(line.pool + r.multi[k], v)) {
                    fail(d, b, ERROR_BAD_NUMBER, 0);
                    return;
                }
            }
            numbers += r.multi_count;
        } else if (r.value[arg] >= 0) {
            if (!parse_number(line.pool + r.value[arg], v)) {
                fail(d, b, ERROR_BAD_NUMBER, 0);
                return;
            }
            ++numbers;
        }
    }

    Dos::ArgBlock* result = d.arg_blocks_.add();
    if (result == nullptr) {
        table_full(d, b, "ReadArgs result", Dos::kMaxArgBlocks);
        return;
    }
    const bool make_rdargs = rdargs == 0;
    if (make_rdargs) {
        rdargs = d.exec_->alloc_mem(RDA_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
        if (rdargs == 0) {
            d.arg_blocks_.remove(result);
            fail(d, b, ERROR_NO_FREE_STORE, 0);
            return;
        }
    }
    const bool lists = r.multi_item >= 0 && r.multi_count != 0;
    const u32 strings = align4(line.used);
    const u32 list_bytes = lists ? (r.multi_count + 1) * 4 : 0;
    u32 bytes = strings + numbers * 4 + list_bytes;
    bytes = bytes < 8 ? 8 : bytes;
    const u32 block = d.exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (block == 0) {
        if (make_rdargs) {
            d.exec_->free_mem(rdargs, RDA_SIZEOF);
        }
        d.arg_blocks_.remove(result);
        fail(d, b, ERROR_NO_FREE_STORE, 0);
        return;
    }
    // exec handed the block out, so it is guest memory.
    for (u32 i = 0; i < line.used; ++i) {
        m.mem.base[block + i] = static_cast<u8>(line.pool[i]);
    }
    u32 number_at = block + strings;
    const u32 list_at = block + strings + numbers * 4;

    for (u32 arg = 0; arg < r.items && b.ok(); ++arg) {
        const u8 type = r.flags[arg] & kTypeMask;
        if (static_cast<i64>(arg) == r.multi_item) {
            if (!lists) {
                b.w32(array + arg * 4, 0);
                continue;
            }
            for (u32 k = 0; k < r.multi_count; ++k) {
                u32 item = block + r.multi[k];
                if (type == kNumeric) {
                    u32 v = 0;
                    parse_number(line.pool + r.multi[k], v);
                    b.w32(number_at, v);
                    item = number_at;
                    number_at += 4;
                }
                b.w32(list_at + k * 4, item);
            }
            b.w32(list_at + r.multi_count * 4, 0);
            b.w32(array + arg * 4, list_at);
        } else if (type == kSwitch && r.set[arg]) {
            b.w32(array + arg * 4, DOSTRUE);
        } else if (type == kToggle && r.set[arg]) {
            b.w32(array + arg * 4, b.r32(array + arg * 4) != 0 ? 0 : DOSTRUE);
        } else if (type == kNumeric && r.value[arg] >= 0) {
            u32 v = 0;
            parse_number(line.pool + r.value[arg], v);
            b.w32(number_at, v);
            b.w32(array + arg * 4, number_at);
            number_at += 4;
        } else if (r.value[arg] >= 0) {
            b.w32(array + arg * 4, block + static_cast<u32>(r.value[arg]));
        }
    }
    if (!b.ok()) {
        d.exec_->free_mem(block, bytes);
        if (make_rdargs) {
            d.exec_->free_mem(rdargs, RDA_SIZEOF);
        }
        d.arg_blocks_.remove(result);
        return;
    }
    *result = Dos::ArgBlock{rdargs, block, bytes, make_rdargs, d.cur_owner()};
    native::set_result(m, rdargs);
}

namespace {

// Parses the text line against the template tmpl into arg and r. A lone '?'
// is answered as ReadArgs answers it: ask gets the prompt and gives the next
// line. 0, or the IoErr code.
u32 parse_text(const char* tmpl, const char* line, ArgLine& arg, ArgResult& r,
               bool (*ask)(void* ctx, const char* prompt, char* out, u32 size), void* ctx) {
    if (tmpl == nullptr) {
        return ERROR_BAD_TEMPLATE;
    }
    const u32 template_error = compile_template(tmpl, r);
    if (template_error != 0) {
        return template_error;
    }
    auto set_line = [&](const char* text) -> u32 {
        u32 n = 0;
        while (n < kMaxLine && text[n] != '\0') {
            arg.text[n] = text[n];
            ++n;
        }
        if (n == kMaxLine) {
            return ERROR_LINE_TOO_LONG;
        }
        arg.text[n++] = '\n';
        arg.length = n;
        arg.pos = 0;
        arg.used = 0;
        return 0;
    };
    u32 error = set_line(line == nullptr ? "" : line);
    if (error != 0) {
        return error;
    }
    char prompt[kMaxTemplate + 3];
    u32 prompt_len = 0;
    while (r.tmpl[prompt_len] != '\0') {
        prompt[prompt_len] = r.tmpl[prompt_len];
        ++prompt_len;
    }
    prompt[prompt_len++] = ':';
    prompt[prompt_len++] = ' ';
    prompt[prompt_len] = '\0';
    for (u32 n = 0; n < kMaxPrompts && DosOps::is_question(arg); ++n) {
        char next[kMaxLine + 1];
        next[0] = '\0';
        if (ask != nullptr && ask(ctx, prompt, next, sizeof next)) {
            error = set_line(next);
        } else {
            error = set_line("");
        }
        if (error != 0) {
            return error;
        }
    }
    return parse_args(arg, r);
}

}

u32 Dos::parse_switches(const char* tmpl, const char* line, bool* set, u32 count,
                        bool (*ask)(void* ctx, const char* prompt, char* out, u32 size),
                        void* ctx) {
    ArgLine arg;
    ArgResult r;
    const u32 error = parse_text(tmpl, line, arg, r, ask, ctx);
    if (error != 0) {
        return error;
    }
    for (u32 i = 0; i < count; ++i) {
        set[i] = i < r.items && r.set[i];
    }
    return 0;
}

u32 Dos::parse_items(const char* tmpl, const char* line, ArgVisit visit,
                     bool (*ask)(void* ctx, const char* prompt, char* out, u32 size),
                     void* ctx) {
    ArgLine arg;
    ArgResult r;
    const u32 error = parse_text(tmpl, line, arg, r, ask, ctx);
    if (error != 0) {
        return error;
    }
    // Numbers are checked before anything is told, as ReadArgs does.
    for (u32 i = 0; i < r.items; ++i) {
        if ((r.flags[i] & kTypeMask) != kNumeric) {
            continue;
        }
        u32 number = 0;
        if (static_cast<i64>(i) == r.multi_item) {
            for (u32 k = 0; k < r.multi_count; ++k) {
                if (!parse_number(arg.pool + r.multi[k], number)) {
                    return ERROR_BAD_NUMBER;
                }
            }
        } else if (r.value[i] >= 0 && !parse_number(arg.pool + r.value[i], number)) {
            return ERROR_BAD_NUMBER;
        }
    }
    for (u32 i = 0; i < r.items; ++i) {
        if (static_cast<i64>(i) == r.multi_item) {
            if (r.multi_count != 0) {
                visit(ctx, i, ArgKind::Other, "");
            }
        } else if (r.set[i]) {
            visit(ctx, i, ArgKind::Switch, "");
        } else if (r.value[i] >= 0) {
            const bool number = (r.flags[i] & kTypeMask) == kNumeric;
            visit(ctx, i, number ? ArgKind::Other : ArgKind::Text,
                  number ? "" : arg.pool + r.value[i]);
        }
    }
    return 0;
}

i32 Dos::template_item(const char* tmpl, const char* name) {
    if (tmpl == nullptr || name == nullptr || *name == '\0') {
        return -1;
    }
    for (const char* p = name; *p != '\0'; ++p) {
        if (*p == '/' || *p == ',' || *p == '=') {
            return -1;
        }
    }
    return static_cast<i32>(find_keyword(tmpl, name));
}

void DosOps::free_args(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    const u32 rdargs = m.cpu.d[1];
    if (rdargs == 0) {
        return;
    }
    // Off the list first: a patch on FreeMem may call back in.
    std::vector<Dos::ArgBlock> taken;
    d.arg_blocks_.remove_if([&](Dos::ArgBlock& a) {
        if (a.rdargs != rdargs) {
            return false;
        }
        taken.push_back(a);
        return true;
    });
    bool owned = false;
    for (const Dos::ArgBlock& a : taken) {
        d.exec_->free_mem(a.block, a.bytes);
        owned = owned || a.owns_rdargs;
    }
    if (taken.empty()) {
        LogLine().text("dos: FreeArgs of ").hex(rdargs)
            .text(", which ReadArgs did not return").send();
        return;
    }
    if (owned) {
        d.exec_->free_mem(rdargs, RDA_SIZEOF);
    }
}

// What ReadArgs gave the command owner and FreeArgs did not take back.
// With release it is freed, for a command that was ended before it
// could call FreeArgs; otherwise the command ended by itself and left it
// to whoever still uses it, so it only stops being the command's.
void DosOps::end_args_of(Dos& d, u32 owner, bool release) {
    if (owner == 0) {
        return;
    }
    std::vector<Dos::ArgBlock> taken;
    d.arg_blocks_.remove_if([&](Dos::ArgBlock& a) {
        if (a.owner != owner) {
            return false;
        }
        if (!release) {
            a.owner = 0;
            return false;
        }
        taken.push_back(a);
        return true;
    });
    for (const Dos::ArgBlock& a : taken) {
        d.exec_->free_mem(a.block, a.bytes);
        if (a.owns_rdargs) {
            d.exec_->free_mem(a.rdargs, RDA_SIZEOF);
        }
    }
}

void DosOps::find_arg(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 tmpl_addr = m.cpu.d[1];
    const u32 word_addr = m.cpu.d[2];
    if (tmpl_addr == 0 || word_addr == 0) {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    char tmpl[kMaxTemplate + 1];
    if (!b.string(tmpl_addr, tmpl, sizeof tmpl)) {
        if (b.ok()) {
            fail(d, b, ERROR_BAD_TEMPLATE, 0xFFFFFFFF);
        }
        return;
    }
    char word[kMaxName];
    if (!b.string(word_addr, word, sizeof word)) {
        if (b.ok()) {
            native::set_result(m, 0xFFFFFFFF);
        }
        return;
    }
    if (word[0] == '\0') {
        native::set_result(m, 0xFFFFFFFF);
        return;
    }
    native::set_result(m, static_cast<u32>(find_keyword(tmpl, word)));
}

struct DosOps::ItemSource {
    Dos& d;
    Bus& b;
    bool use_cs;
    u32 cs_addr;
    u32 cs_buf;
    u32 cs_len;
    u32 cs_cur;
    u32 slot;

    i64 next() {
        if (use_cs) {
            if ((cs_len & 0x80000000) != 0 || cs_cur >= cs_len) {
                return kEnd;
            }
            const u32 c = b.r8(cs_buf + cs_cur);
            if (!b.ok()) {
                return kEnd;
            }
            ++cs_cur;
            return static_cast<i64>(c);
        }
        u8 c = 0;
        u32 got = 0;
        if (!read_from_slot(d, b, slot, &c, 1, got) || got == 0) {
            return kEnd;
        }
        return static_cast<i64>(c);
    }

    void unget(i64 c) {
        if (c == kEnd) {
            return;
        }
        if (use_cs) {
            if (cs_cur > 0) {
                --cs_cur;
            }
            return;
        }
        Dos::FileSlot& f = d.files_[slot];
        f.unget = static_cast<u8>(c);
        f.has_unget = true;
        f.has_last = false;
    }

    void commit() {
        if (use_cs) {
            b.w32(cs_addr + CS_CurChr, cs_cur);
        }
    }
};

void DosOps::read_item(void* ctx, Machine& m) {
    Dos& d = of(ctx);
    Bus b(m);
    const u32 buf = m.cpu.d[1];
    const u32 maxchars = m.cpu.d[2];
    const u32 csource = m.cpu.d[3];
    if (buf == 0 || maxchars == 0 || (maxchars & 0x80000000) != 0) {
        fail(d, b, ERROR_LINE_TOO_LONG, ITEM_ERROR);
        return;
    }
    ItemSource src{d, b, false, csource, 0, 0, 0, 0};
    if (csource != 0) {
        src.cs_buf = b.r32(csource + CS_Buffer);
        src.cs_len = b.r32(csource + CS_Length);
        src.cs_cur = b.r32(csource + CS_CurChr);
        if (!b.ok()) {
            return;
        }
        src.use_cs = src.cs_buf != 0;
    }
    if (!src.use_cs) {
        const u32 fh = b.r32(d.cur().process + pr_CIS);
        if (!b.ok()) {
            return;
        }
        const i64 slot = handle_slot(d, fh);
        if (slot < 0) {
            fail(d, b, ERROR_INVALID_LOCK, ITEM_ERROR);
            return;
        }
        src.slot = static_cast<u32>(slot);
    }
    i64 c = src.next();
    while (b.ok() && (c == ' ' || c == '\t')) {
        c = src.next();
    }
    if (!b.ok()) {
        return;
    }
    if (c == kEnd || c == '\n' || c == 0 || c == ';') {
        src.unget(c);
        b.w8(buf, 0);
        src.commit();
        if (b.ok()) {
            native::set_result(m, ITEM_NOTHING);
        }
        return;
    }
    if (c == '=') {
        b.w8(buf, 0);
        src.commit();
        if (b.ok()) {
            native::set_result(m, ITEM_EQUAL);
        }
        return;
    }
    u32 out = 0;
    if (c == '"') {
        for (;;) {
            c = src.next();
            if (!b.ok()) {
                return;
            }
            if (c == '*') {
                c = src.next();
                if (!b.ok()) {
                    return;
                }
                if (c == kEnd || c == '\n' || c == 0) {
                    src.unget(c);
                    b.w8(buf + out, 0);
                    src.commit();
                    fail(d, b, ERROR_UNMATCHED_QUOTES, ITEM_ERROR);
                    return;
                }
                if (c == 'n' || c == 'N') {
                    c = '\n';
                } else if (c == 'e' || c == 'E') {
                    c = 0x1B;
                }
            } else if (c == kEnd || c == '\n' || c == 0) {
                src.unget(c);
                b.w8(buf + out, 0);
                src.commit();
                fail(d, b, ERROR_UNMATCHED_QUOTES, ITEM_ERROR);
                return;
            } else if (c == '"') {
                b.w8(buf + out, 0);
                src.commit();
                if (b.ok()) {
                    native::set_result(m, ITEM_QUOTED);
                }
                return;
            }
            if (out + 1 >= maxchars) {
                b.w8(buf + out, 0);
                src.commit();
                fail(d, b, ERROR_LINE_TOO_LONG, ITEM_ERROR);
                return;
            }
            b.w8(buf + out++, static_cast<u8>(c));
            if (!b.ok()) {
                return;
            }
        }
    }
    for (;;) {
        if (out + 1 >= maxchars) {
            b.w8(buf + out, 0);
            src.commit();
            fail(d, b, ERROR_LINE_TOO_LONG, ITEM_ERROR);
            return;
        }
        b.w8(buf + out++, static_cast<u8>(c));
        if (!b.ok()) {
            return;
        }
        c = src.next();
        if (!b.ok()) {
            return;
        }
        if (c == kEnd || c == 0 || c == ' ' || c == '\t' || c == '\n' || c == '=') {
            if (c == 0 || c == '\n' || c == '=') {
                src.unget(c);
            }
            b.w8(buf + out, 0);
            src.commit();
            if (b.ok()) {
                native::set_result(m, ITEM_UNQUOTED);
            }
            return;
        }
    }
}

}
