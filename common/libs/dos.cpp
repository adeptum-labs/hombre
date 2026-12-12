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

#include "dos.hpp"

#include "../amiga_fs_write.hpp"
#include "../con_spec.hpp"
#include "../hunk.hpp"
#include "con_handler.hpp"
#include "lock_set.hpp"

#include <algorithm>
#include <vector>

namespace hombre {

using m68k::CpuState;
using m68k::ExitReason;
using m68k::GuestMemory;
using m68k::Machine;
using native::Bus;
using native::LogLine;
using namespace ndk;

namespace {

constexpr u32 kConsoleIn = 0;  // the handle slots of pr_CIS and pr_COS
constexpr u32 kConsoleOut = 1;
// How many bytes a CON: or RAW: window counts as having for a read.
constexpr u32 kConReadable = 0x7FFFFFFF;
// A handle BPTR carries the low two bits of the slot generation in its top
// two bits, which the shift of BADDR drops: a program that reads the
// FileHandle through the BPTR finds it.
constexpr u32 kHandleBptrMask = 0x003FFFFF;
constexpr u32 kHandleGenerationShift = 30;
constexpr u32 kHandleGenerationMask = 3;
constexpr u32 kMaxName = 256;                // bytes of a guest name dos reads, NUL included
constexpr u32 kMaxLine = Dos::kMaxArgs + 1;  // a ReadArgs line, its newline included
constexpr u32 kMaxTemplate = 512;
constexpr u32 kMaxItems = 64;
constexpr u32 kMaxMulti = kMaxLine / 2 + 2;  // items of one line: a byte and a separator each
constexpr u32 kMaxPrompts = 4;
constexpr u32 kChunk = 128;
constexpr u32 kMaxComponent = 30;
constexpr u32 kFaultText = 256;
constexpr u32 kFailLevel = 10;
constexpr u32 kMaxVars = 1u << 16;  // nodes a walk of pr_LocalVars visits at most
constexpr u32 kMaxDosEntries = 256;
constexpr u32 kMaxAssignDepth = 8;
constexpr u8 SIGB_DOS = 8;
constexpr char kDosName[] = "dos.library";
constexpr char kIdString[] = "dos 60.0 (Hombre)\r\n";
constexpr char kProcessName[] = "Hombre Shell";
constexpr char kPrompt[] = "%N.%S> ";

constexpr u32 align4(u32 v) {
    return (v + 3) & ~3u;
}

// Where dos's structures sit in its block of guest memory.
constexpr u32 kRootAt = 0;
constexpr u32 kInfoAt = kRootAt + rn_SIZEOF;
constexpr u32 kTaskArrayAt = align4(kInfoAt + di_SIZEOF);
// The first block of CLI numbers: entry 0 is how many it holds, entry n the
// port of CLI n. Its node on rn_CliList follows it.
constexpr u32 kTaskArrayEntries = Dos::kClisPerBlock + 1;
// A CliProcList: a MinNode, cpl_First and cpl_Array.
constexpr u32 kCliNodeFirst = 8;
constexpr u32 kCliNodeArray = 12;
constexpr u32 kCliNodeBytes = 16;
constexpr u32 kCliNodeAt = kTaskArrayAt + kTaskArrayEntries * 4;
// Per drive a volume node with its name (a BSTR of up to 30 characters),
// a device node with its device name (the same), and a file system port.
constexpr u32 kVolumeAt = kCliNodeAt + kCliNodeBytes;
constexpr u32 kVolumeBytes = DosList_SIZEOF + 32;
constexpr u32 kRamVolumeAt = kVolumeAt + Dos::kMaxDrives * kVolumeBytes;
constexpr u32 kRamVolumeNameAt = kRamVolumeAt + DosList_SIZEOF;  // "Ram Disk" BSTR
constexpr u32 kDeviceAt = kRamVolumeNameAt + 12;
constexpr u32 kDeviceBytes = DosList_SIZEOF + 32;
constexpr u32 kRamDeviceAt = kDeviceAt + Dos::kMaxDrives * kDeviceBytes;
constexpr u32 kRamDeviceNameAt = kRamDeviceAt + DosList_SIZEOF;  // "RAM" BSTR
// Per hard disk partition a FileSysStartupMsg followed by its copy of the
// DosEnvec; all of them name scsi.device, as a BSTR, and their own unit.
constexpr char kStartupDevice[] = "scsi.device";
constexpr u32 kStartupAt = kRamDeviceNameAt + 8;
constexpr u32 kStartupBytes = FileSysStartupMsg_SIZEOF + envec::longs * 4;
constexpr u32 kStartupDeviceAt = kStartupAt + kHardVolumes * kStartupBytes;
constexpr u32 kPortAt = kStartupDeviceAt + align4(sizeof kStartupDevice + 1);
constexpr u32 kPortBytes = align4(MP_SIZE);
constexpr u32 kRamPortAt = kPortAt + Dos::kMaxDrives * kPortBytes;
constexpr u32 kProcessAt = align4(kRamPortAt + MP_SIZE);
constexpr u32 kProcessNameAt = kProcessAt + pr_SIZEOF;
constexpr u32 kCliAt = align4(kProcessNameAt + sizeof kProcessName);
constexpr u32 kSetNameAt = kCliAt + cli_SIZEOF;            // up to 255 characters
constexpr u32 kPromptAt = kSetNameAt + 260;                // up to 255 characters
constexpr u32 kCommandFileAt = kPromptAt + 260;
constexpr u32 kCommandNameAt = kCommandFileAt + 4;         // up to 255 characters
constexpr u32 kIdStringAt = kCommandNameAt + 260;
constexpr u32 kHandlesAt = align4(kIdStringAt + sizeof kIdString);
constexpr u32 kLocksAt = kHandlesAt + Dos::kBlockHandles * fh_SIZEOF;
constexpr u32 kAssignLocksAt = kLocksAt + Dos::kBlockLocks * fl_SIZEOF;
constexpr u32 kArgsAt = kAssignLocksAt + Dos::kMaxAssignLocks * fl_SIZEOF;
constexpr u32 kStackAt = (kArgsAt + Dos::kMaxArgs + 2 + 7) & ~7u;
constexpr u32 kBlockBytes = kStackAt + Dos::kStackBytes;

// The messages Fault and PrintFault give, in Hombre's own words.
struct FaultText {
    u32 code;
    const char* text;
};

constexpr FaultText kFaults[] = {
    {ERROR_NO_FREE_STORE, "out of memory"},
    {ERROR_TASK_TABLE_FULL, "no room for another process"},
    {ERROR_BAD_TEMPLATE, "malformed template"},
    {ERROR_BAD_NUMBER, "not a valid number"},
    {ERROR_REQUIRED_ARG_MISSING, "mandatory argument not given"},
    {ERROR_KEY_NEEDS_ARG, "keyword given without its value"},
    {ERROR_TOO_MANY_ARGS, "too many arguments"},
    {ERROR_UNMATCHED_QUOTES, "quote left open"},
    {ERROR_LINE_TOO_LONG, "command line too long or malformed"},
    {ERROR_FILE_NOT_OBJECT, "not a loadable program"},
    {ERROR_INVALID_RESIDENT_LIBRARY, "resident library is unusable"},
    {ERROR_NO_DEFAULT_DIR, "no current directory"},
    {ERROR_OBJECT_IN_USE, "busy, in use elsewhere"},
    {ERROR_OBJECT_EXISTS, "name already taken"},
    {ERROR_DIR_NOT_FOUND, "no such directory"},
    {ERROR_OBJECT_NOT_FOUND, "no such file or directory"},
    {ERROR_BAD_STREAM_NAME, "bad console window specification"},
    {ERROR_OBJECT_TOO_LARGE, "exceeds the size limit"},
    {ERROR_ACTION_NOT_KNOWN, "operation not supported here"},
    {ERROR_INVALID_COMPONENT_NAME, "bad name in path"},
    {ERROR_INVALID_LOCK, "not a valid lock or handle"},
    {ERROR_OBJECT_WRONG_TYPE, "file or directory of the wrong kind"},
    {ERROR_DISK_NOT_VALIDATED, "volume needs validating"},
    {ERROR_DISK_WRITE_PROTECTED, "volume is read-only"},
    {ERROR_RENAME_ACROSS_DEVICES, "cannot rename onto another volume"},
    {ERROR_DIRECTORY_NOT_EMPTY, "directory still has entries"},
    {ERROR_TOO_MANY_LEVELS, "path nests too deep"},
    {ERROR_DEVICE_NOT_MOUNTED, "no such device or volume"},
    {ERROR_SEEK_ERROR, "position outside the file"},
    {ERROR_COMMENT_TOO_BIG, "comment exceeds its limit"},
    {ERROR_DISK_FULL, "no space left on the volume"},
    {ERROR_DELETE_PROTECTED, "deleting not allowed"},
    {ERROR_WRITE_PROTECTED, "writing not allowed"},
    {ERROR_READ_PROTECTED, "reading not allowed"},
    {ERROR_NOT_A_DOS_DISK, "volume format not recognised"},
    {ERROR_NO_DISK, "drive is empty"},
    {ERROR_NO_MORE_ENTRIES, "end of the directory"},
    {ERROR_IS_SOFT_LINK, "name is a soft link"},
    {ERROR_OBJECT_LINKED, "name has hard links"},
    {ERROR_BAD_HUNK, "program file is corrupt"},
    {ERROR_NOT_IMPLEMENTED, "operation not available"},
    {ERROR_RECORD_NOT_LOCKED, "record was not locked"},
    {ERROR_LOCK_COLLISION, "record locked by another"},
    {ERROR_LOCK_TIMEOUT, "gave up waiting for a record lock"},
    {ERROR_UNLOCK_ERROR, "record unlock failed"},
    {ERROR_BUFFER_OVERFLOW, "data does not fit the buffer"},
    {ERROR_BREAK, "interrupted"},
    {ERROR_NOT_EXECUTABLE, "not marked executable"},
};

// Ends the run unless it has ended already.
void end_run(Machine& m, ExitReason why) {
    if (m.cpu.exit == ExitReason::None) {
        m.cpu.exit = why;
    }
}

char upper(char c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c;
}

// Compares count bytes of a with the NUL-terminated b, without regard to case.
bool same_name(const char* a, u32 count, const char* b) {
    for (u32 i = 0; i < count; ++i) {
        if (b[i] == '\0' || upper(a[i]) != upper(b[i])) {
            return false;
        }
    }
    return b[count] == '\0';
}

u32 length_of(const char* s) {
    u32 n = 0;
    while (s[n] != '\0') {
        ++n;
    }
    return n;
}

void copy_cstr(char* dst, const char* src, u32 capacity) {
    u32 i = 0;
    for (; i + 1 < capacity && src[i] != '\0'; ++i) {
        dst[i] = src[i];
    }
    dst[i] = '\0';
}

u32 copy_fault_message(u32 code, char* out, u32 size) {
    if (out == nullptr || size == 0) {
        return 0;
    }
    if (code == 0) {
        out[0] = '\0';
        return 0;
    }
    const char* message = nullptr;
    for (const FaultText& f : kFaults) {
        if (f.code == code) {
            message = f.text;
        }
    }
    u32 n = 0;
    auto add = [&](char c) {
        if (n + 1 < size) {
            out[n++] = c;
        }
    };
    if (message != nullptr) {
        for (const char* p = message; *p != '\0'; ++p) {
            add(*p);
        }
    } else {
        char digits[12];
        const bool negative = (code & 0x80000000) != 0;
        format_u64(digits, sizeof digits, negative ? 0u - code : code, 10);
        for (const char* p = "Error "; *p != '\0'; ++p) {
            add(*p);
        }
        if (negative) {
            add('-');
        }
        for (const char* p = digits; *p != '\0'; ++p) {
            add(*p);
        }
    }
    out[n] = '\0';
    return n;
}

bool format_volume_path(const char* vol_name, const char* path, char* out, u32 size) {
    if (out == nullptr || size == 0) {
        return false;
    }
    const u32 vol_len = length_of(vol_name);
    const u32 path_len = length_of(path);
    const u32 total = vol_len + 1 + path_len;
    u32 at = 0;
    for (u32 i = 0; i < vol_len && at + 1 < size; ++i) {
        out[at++] = vol_name[i];
    }
    if (at + 1 < size) {
        out[at++] = ':';
    }
    for (u32 i = 0; i < path_len && at + 1 < size; ++i) {
        out[at++] = path[i];
    }
    out[at] = '\0';
    return total + 1 <= size;
}

void put_string(Bus& b, u32 at, const char* s) {
    for (u32 i = 0;; ++i) {
        b.w8(at + i, static_cast<u8>(s[i]));
        if (s[i] == '\0') {
            return;
        }
    }
}

// A BSTR at a longword-aligned address: the length byte, at most max
// characters, and a NUL after them for C code that reads it as a string.
void put_bstr(Bus& b, u32 at, const char* s, u32 max) {
    u32 n = 0;
    while (n < max && s[n] != '\0') {
        b.w8(at + 1 + n, static_cast<u8>(s[n]));
        ++n;
    }
    b.w8(at, n);
    b.w8(at + 1 + n, 0);
}

void new_list(Bus& b, u32 list) {
    b.w32(list + LH_HEAD, list + LH_TAIL);
    b.w32(list + LH_TAIL, 0);
    b.w32(list + LH_TAILPRED, list + LH_HEAD);
}

void add_tail(Bus& b, u32 list, u32 node) {
    const u32 pred = b.r32(list + LH_TAILPRED);
    b.w32(node + LN_SUCC, list + LH_TAIL);
    b.w32(node + LN_PRED, pred);
    b.w32(pred + LN_SUCC, node);
    b.w32(list + LH_TAILPRED, node);
}

void remove(Bus& b, u32 node) {
    const u32 succ = b.r32(node + LN_SUCC);
    const u32 pred = b.r32(node + LN_PRED);
    b.w32(pred + LN_SUCC, succ);
    b.w32(succ + LN_PRED, pred);
}

u32 io_error_of(FsError error) {
    switch (error) {
    case FsError::NotFound: return ERROR_OBJECT_NOT_FOUND;
    case FsError::NotDir:
    case FsError::NotFile: return ERROR_OBJECT_WRONG_TYPE;
    case FsError::NameTooLong:
    case FsError::BadName: return ERROR_INVALID_COMPONENT_NAME;
    case FsError::ReadOnly: return ERROR_DISK_WRITE_PROTECTED;
    case FsError::Exists: return ERROR_OBJECT_EXISTS;
    case FsError::DiskFull: return ERROR_DISK_FULL;
    case FsError::NotEmpty: return ERROR_DIRECTORY_NOT_EMPTY;
    default: return ERROR_NOT_A_DOS_DISK;
    }
}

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

// What a hunk load allocated, so that a failed load can give it back.
struct SegmentTracker {
    Exec* exec;
    u32 addr[kMaxHunks];
    u32 bytes[kMaxHunks];
    u32 count;

    static u32 alloc(void* ctx, u32 bytes, u32 flags) {
        SegmentTracker& t = *static_cast<SegmentTracker*>(ctx);
        if (t.count == kMaxHunks) {
            return 0;
        }
        const u32 at = t.exec->alloc_mem(bytes, MEMF_PUBLIC | flags);
        if (at != 0) {
            t.addr[t.count] = at;
            t.bytes[t.count] = bytes;
            ++t.count;
        }
        return at;
    }

    void free_all() {
        while (count > 0) {
            --count;
            exec->free_mem(addr[count], bytes[count]);
        }
    }
};

}

// The dos natives. A member of no instance: each gets the Dos as its
// context.
struct DosOps {
    static Dos& of(void* ctx) { return *static_cast<Dos*>(ctx); }

    static void task_ended(void* ctx, u32 task, bool self) { of(ctx).process_ended(task, self); }

    // --- the Process ---------------------------------------------------------

    static void set_io_err(Dos& d, Bus& b, u32 code) { b.w32(d.cur().process + pr_Result2, code); }

    // Sets IoErr and D0 together.
    static void fail(Dos& d, Bus& b, u32 code, u32 result) {
        set_io_err(d, b, code);
        if (b.ok()) {
            native::set_result(b.machine(), result);
        }
    }

    // --- handles and locks -------------------------------------------------

    // The slot of an open handle, by its BPTR alone; -1 if it is not one or
    // its generation is not the slot's current one.
    static i64 handle_slot(const Dos& d, u32 bptr) {
        const i64 slot = d.handle_chunks_.number_at(static_cast<u64>(bptr & kHandleBptrMask)
                                                    << 2);
        if (slot < 0 || d.files_[slot].stream == Dos::Stream::Closed ||
            (bptr >> kHandleGenerationShift) !=
                (d.files_[slot].generation & kHandleGenerationMask)) {
            return -1;
        }
        return slot;
    }

    static i64 lock_slot(const Dos& d, u32 bptr) {
        const i64 slot = d.lock_chunks_.number_at(static_cast<u64>(bptr) << 2);
        if (slot < 0 || !d.lock_slots_[slot].used) {
            return -1;
        }
        return slot;
    }

    static i64 assign_lock_slot(const Dos& d, u32 bptr) {
        const u64 at = static_cast<u64>(bptr) << 2;
        if (at < d.assign_locks_ || (at - d.assign_locks_) % fl_SIZEOF != 0) {
            return -1;
        }
        const u64 slot = (at - d.assign_locks_) / fl_SIZEOF;
        if (slot >= Dos::kMaxAssignLocks || !d.assign_lock_slots_[slot].used) {
            return -1;
        }
        return static_cast<i64>(slot);
    }

    static Dos::LockSlot* find_lock_slot(Dos& d, u32 bptr) {
        const i64 user = lock_slot(d, bptr);
        if (user >= 0) {
            return &d.lock_slots_[user];
        }
        const i64 assign = assign_lock_slot(d, bptr);
        if (assign >= 0) {
            return &d.assign_lock_slots_[assign];
        }
        return nullptr;
    }

    static u32 handle_bptr(const Dos& d, u32 slot) {
        return (d.handle_chunks_.address(slot) >> 2) |
               ((d.files_[slot].generation & kHandleGenerationMask) << kHandleGenerationShift);
    }
    static u32 lock_bptr(const Dos& d, u32 slot) { return d.lock_chunks_.address(slot) >> 2; }
    static u32 assign_lock_bptr(const Dos& d, u32 slot) {
        return (d.assign_locks_ + slot * fl_SIZEOF) >> 2;
    }

    static void init_handle(Dos& d, Bus& b, u32 slot, bool interactive) {
        const u32 at = d.handle_chunks_.address(slot);
        for (u32 i = 0; i < fh_SIZEOF; i += 4) {
            b.w32(at + i, 0);
        }
        const Dos::FileSlot& f = d.files_[slot];
        const u32 type = f.stream == Dos::Stream::File  ? port_for_volume(d, f.entry.volume)
                         : f.stream == Dos::Stream::Con ? f.con_port
                                                        : d.port_[0];
        b.w32(at + fh_Interactive, interactive ? DOSTRUE : 0);
        b.w32(at + fh_Type, type);
        b.w32(at + fh_Args, slot);
    }

    // Adds a chunk of guest structures, which lies below limit, and their
    // records to a table. False when there is no memory for either.
    template <typename Record>
    static bool grow_table(Dos& d, GuestChunks& chunks, SlotTable<Record>& records, u32 memory,
                           u64 limit) {
        const u32 count = chunks.count() + GuestChunks::kPerChunk;
        if (!chunks.reserve()) {
            return false;
        }
        const u32 bytes = chunks.chunk_bytes();
        const u32 at = d.exec_->raw_alloc(bytes, memory | MEMF_PUBLIC | MEMF_CLEAR);
        if (at == 0) {
            return false;
        }
        if (static_cast<u64>(at) + bytes > limit || !records.reserve(count - 1)) {
            d.exec_->raw_free(at, bytes);
            return false;
        }
        chunks.add(at);
        return true;
    }

    // The lowest closed handle past the two console streams, the table grown
    // for it when all are open; -1 when it cannot grow.
    static i64 free_handle(Dos& d) {
        u32 slot = kConsoleOut + 1;
        while (slot < d.handle_chunks_.count() && d.files_[slot].stream != Dos::Stream::Closed) {
            ++slot;
        }
        // From chip memory, which fills from the bottom: a handle must lie
        // where its BPTR can name it.
        if (slot == d.handle_chunks_.count() &&
            !grow_table(d, d.handle_chunks_, d.files_, MEMF_CHIP,
                        (static_cast<u64>(kHandleBptrMask) + 1) << 2)) {
            return -1;
        }
        return slot;
    }

    // Fails with ERROR_NO_FREE_STORE for want of memory for one more.
    static void no_memory_for(Dos& d, Bus& b, const char* what) {
        log_no_memory_for(what);
        fail(d, b, ERROR_NO_FREE_STORE, 0);
    }

    static void log_no_memory_for(const char* what) {
        LogLine().text("dos: no memory for another ").text(what).send();
    }

    // Fails with ERROR_NO_FREE_STORE because a table of dos is full.
    static void table_full(Dos& d, Bus& b, const char* what, u32 entries) {
        LogLine().text("dos: ").text(what).text(" table full, ").dec(entries)
            .text(" entries in use").send();
        fail(d, b, ERROR_NO_FREE_STORE, 0);
    }

    static void log_bad_handle(const char* what, u32 bptr) {
        LogLine().text("dos: ").text(what).text(" a bad file handle ").hex(bptr).send();
    }

    // Hands bytes to the stream; false, with IoErr set, if it cannot take
    // them.
    static bool write_slot(Dos& d, Bus& b, u32 slot, const u8* data, u32 bytes) {
        Dos::FileSlot& f = d.files_[slot];
        if (f.stream == Dos::Stream::Console) {
            const Dos::ConsoleBinding& c = d.consoles_[f.console];
            if (c.write != nullptr && bytes != 0) {
                c.write(c.write_ctx, data, bytes);
            }
            return true;
        }
        if (f.stream == Dos::Stream::Nil) {
            return true;
        }
        if (f.stream == Dos::Stream::Con) {
            u32 error = 0;
            if (d.con_ == nullptr || d.con_->write(f.con_port, data, bytes, error) < 0) {
                set_io_err(d, b, error != 0 ? error : ERROR_OBJECT_NOT_FOUND);
                return false;
            }
            return true;
        }
        if (overlay_file_of(d, f.entry) != nullptr) {
            set_io_err(d, b, ERROR_WRITE_PROTECTED);
            return false;
        }
        f.written = true;
        if (f.entry.volume != Dos::kVolRam) {
            return write_disk(d, b, f, data, bytes);
        }
        if (f.entry.header_block == 0) {
            set_io_err(d, b, ERROR_OBJECT_NOT_FOUND);
            return false;
        }
        f.has_unget = false;
        f.has_last = false;
        const u32 node = f.entry.header_block - 1;
        if (ram_denies(d, node, kFibfWrite)) {
            set_io_err(d, b, ERROR_WRITE_PROTECTED);
            return false;
        }
        const u32 err = d.ram_.write(node, f.pos, data, bytes);
        if (err != 0) {
            set_io_err(d, b, err);
            return false;
        }
        f.pos += bytes;
        f.entry.size = d.ram_.node(node).size;
        return true;
    }

    // Characters bound for a stream, passed on in pieces.
    struct Sink {
        Dos& d;
        Bus& b;
        u32 slot;
        u8 buffer[kChunk];
        u32 held;
        u32 total;
        bool failed;

        Sink(Dos& dos, Bus& bus, u32 s) : d(dos), b(bus), slot(s), held(0), total(0), failed(false) {}

        bool put(u32 c) {
            if (failed) {
                return false;
            }
            buffer[held++] = static_cast<u8>(c);
            ++total;
            return held < kChunk || flush();
        }

        bool text(const char* s) {
            for (; *s != '\0'; ++s) {
                if (!put(static_cast<u8>(*s))) {
                    return false;
                }
            }
            return true;
        }

        bool flush() {
            if (held != 0 && !failed && !write_slot(d, b, slot, buffer, held)) {
                failed = true;
            }
            held = 0;
            return !failed;
        }
    };

    // Copies a guest string into the sink; false if the guest faulted or
    // the stream failed. The walk ends at the end of guest memory.
    static bool put_guest_string(Bus& b, Sink& out, u32 addr) {
        for (;; ++addr) {
            const u32 c = b.r8(addr);
            if (!b.ok()) {
                out.flush();
                return false;
            }
            if (c == 0) {
                return true;
            }
            if (!out.put(c)) {
                return false;
            }
        }
    }

    // --- volume dispatch ---------------------------------------------------

    static bool is_drive(u8 vol) { return vol < Dos::kMaxDrives; }

    // The name Dos::kVolRomFonts answers to while nothing else does.
    static constexpr char kRomFontsName[] = "Fonts";

    // The one directory of Dos::kVolRomFonts.
    static DirEntry rom_fonts_root() {
        DirEntry root{};
        root.is_dir = true;
        root.volume = Dos::kVolRomFonts;
        return root;
    }

    // The volume of the disk in the drive, null for RAM: or an empty drive.
    static const AdfVolume* disk_of(const Dos& d, u8 vol) {
        return is_drive(vol) && d.drives_[vol].has_disk ? &d.drives_[vol].volume : nullptr;
    }

    // Why a drive without a volume answers nothing: the disk in it is not a
    // DOS disk, or there is none.
    static u32 no_volume_error(const Dos& d, u8 vol) {
        return is_drive(vol) && d.drives_[vol].not_dos ? ERROR_NOT_A_DOS_DISK : ERROR_NO_DISK;
    }

    // Whether the drive's disk can be written: it is read through a source
    // that also writes, and is of a type the writer knows.
    static bool writable_disk(const Dos& d, u8 vol) {
        const AdfVolume* disk = disk_of(d, vol);
        return disk != nullptr && disk->image == nullptr && disk->source.write != nullptr &&
               disk->dos_type <= amiga_fs_write_detail::last_plain_dos_type;
    }

    // RAM: and the disks that can be written; every other volume refuses
    // changes with ERROR_DISK_WRITE_PROTECTED.
    static bool writable(const Dos& d, u8 vol) {
        return vol == Dos::kVolRam || writable_disk(d, vol);
    }

    static const char* volume_name(const Dos& d, u8 vol) {
        if (vol == Dos::kVolRam) {
            return "Ram Disk";
        }
        if (vol == Dos::kVolRomFonts) {
            return kRomFontsName;
        }
        const AdfVolume* disk = disk_of(d, vol);
        return disk != nullptr ? disk->name : "";
    }

    // The volume's DosList node; 0 for an empty drive.
    static u32 volume_node(const Dos& d, u8 vol) {
        if (vol == Dos::kVolRam) {
            return d.ram_volume_node_;
        }
        return disk_of(d, vol) != nullptr ? d.volume_node_[vol] : 0;
    }

    static u32 port_for_volume(const Dos& d, u8 vol) {
        return vol == Dos::kVolRam ? d.ram_port_ : d.port_[is_drive(vol) ? vol : 0];
    }

    // The volume a file system port serves; false for no port of dos's.
    static bool volume_of_port(const Dos& d, u32 port, u8& vol) {
        if (port != 0 && port == d.ram_port_) {
            vol = Dos::kVolRam;
            return true;
        }
        for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
            if (port != 0 && port == d.port_[i]) {
                vol = i;
                return true;
            }
        }
        return false;
    }

    // Whether the drive has a device node: every floppy drive has one, a
    // hard disk slot only while in use.
    static bool has_device(const Dos& d, u8 vol) { return d.drives_[vol].info.device[0] != '\0'; }

    // The drive whose device name, "DF0" to "DF3" or a partition's, is the
    // name; false for any other name.
    static bool drive_of_device(const Dos& d, const char* name, u32 len, u8& vol) {
        for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
            if (has_device(d, i) && same_name(name, len, d.drives_[i].info.device)) {
                vol = i;
                return true;
            }
        }
        return false;
    }

    // The drive whose disk carries the volume name, DF0: first when two
    // disks share a name; false when no disk does.
    static bool drive_of_volume(const Dos& d, const char* name, u32 len, u8& vol) {
        for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
            if (d.drives_[i].has_disk && same_name(name, len, d.drives_[i].volume.name)) {
                vol = i;
                return true;
            }
        }
        return false;
    }

    // The boot priority DF0: counts as when it holds a disk.
    static constexpr i32 kFloppyBootPriority = 5;

    // The drive the system boots from: of the drives with a disk, DF0: and
    // the bootable hard disk partitions, the highest boot priority, the
    // lowest drive among equals. With none of them DF0: stays the boot
    // drive, empty, as an Amiga's is when its disk is taken out.
    static u32 pick_boot_volume(const Dos& d) {
        u32 boot = Dos::kVolDf0;
        bool found = false;
        i32 best = 0;
        for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
            const Dos::Drive& drive = d.drives_[i];
            const bool boots = i == Dos::kVolDf0 || (i >= kFloppyDrives && drive.info.bootable);
            const i32 priority = i == Dos::kVolDf0 ? kFloppyBootPriority : drive.info.boot_pri;
            if (drive.has_disk && boots && (!found || priority > best)) {
                boot = i;
                best = priority;
                found = true;
            }
        }
        return boot;
    }

    // Protection bits that, when set, deny the access (FIBF_DELETE, FIBF_WRITE,
    // FIBF_READ).
    static constexpr u32 kFibfDelete = 1u << 0;
    static constexpr u32 kFibfWrite = 1u << 2;
    static constexpr u32 kFibfRead = 1u << 3;

    static bool ram_denies(const Dos& d, u32 node, u32 bit) {
        return d.ram_.valid(node) && (d.ram_.node(node).protection & bit) != 0;
    }

    static DirEntry ram_entry(const Dos& d, u32 node) {
        const RamFs::Node& n = d.ram_.node(node);
        DirEntry e{};
        copy_cstr(e.name, n.name, sizeof e.name);
        e.is_dir = n.is_dir;
        e.size = n.is_dir ? 0 : n.size;
        e.header_block = node + 1;
        e.volume = Dos::kVolRam;
        return e;
    }

    static bool is_root_entry(const Dos& d, const DirEntry& entry) {
        if (entry.volume == Dos::kVolRam) {
            return entry.header_block == 1;
        }
        const AdfVolume* disk = disk_of(d, entry.volume);
        return disk != nullptr && entry.header_block == disk->root_block;
    }

    static void retain_entry(Dos& d, const DirEntry& entry) {
        if (entry.volume == Dos::kVolRam && entry.header_block > 0) {
            d.ram_.retain(entry.header_block - 1);
        }
    }

    static void release_entry(Dos& d, const DirEntry& entry) {
        if (entry.volume == Dos::kVolRam && entry.header_block > 0) {
            d.ram_.release(entry.header_block - 1);
        }
    }

    // Whether a lock or an open file holds the object at header_block of the
    // volume: any of them with want_exclusive, otherwise only an exclusive one.
    // A holder passed in is the one being changed and does not count.
    static bool object_busy(const Dos& d, u8 vol, u32 header_block, bool want_exclusive,
                            const Dos::LockSlot* changed_lock = nullptr,
                            const Dos::FileSlot* changed_file = nullptr) {
        for (u32 i = 0; i < d.lock_slots_.size(); ++i) {
            const Dos::LockSlot& l = d.lock_slots_[i];
            if (&l != changed_lock && l.used && l.entry.volume == vol &&
                l.entry.header_block == header_block && (want_exclusive || l.exclusive)) {
                return true;
            }
        }
        for (const Dos::LockSlot& l : d.assign_lock_slots_) {
            if (&l != changed_lock && l.used && l.entry.volume == vol &&
                l.entry.header_block == header_block && (want_exclusive || l.exclusive)) {
                return true;
            }
        }
        for (u32 i = kConsoleOut + 1; i < d.files_.size(); ++i) {
            const Dos::FileSlot& f = d.files_[i];
            if (&f != changed_file && f.stream == Dos::Stream::File &&
                f.entry.volume == vol && f.entry.header_block == header_block &&
                (want_exclusive || f.exclusive)) {
                return true;
            }
        }
        return false;
    }

    static bool ram_node_busy(const Dos& d, u32 node, bool want_exclusive) {
        return object_busy(d, Dos::kVolRam, node + 1, want_exclusive);
    }

    static bool ram_is_at_or_below(const RamFs& ram, u32 node, u32 ancestor) {
        for (u32 cur = node; cur != RamFs::kNone && ram.valid(cur); cur = ram.parent(cur)) {
            if (cur == ancestor) {
                return true;
            }
        }
        return false;
    }

    static bool ram_node_path(const RamFs& ram, u32 node, char (&out)[Dos::kMaxPath]) {
        if (!ram.valid(node)) {
            return false;
        }
        if (node == 0) {
            out[0] = '\0';
            return true;
        }
        // Every component takes at least two bytes with its '/', so a path
        // that fits has fewer than kMaxPath / 2 of them.
        constexpr u32 kMaxDepth = Dos::kMaxPath / 2;
        u32 chain[kMaxDepth];
        u32 depth = 0;
        for (u32 cur = node; cur != 0 && cur != RamFs::kNone; cur = ram.parent(cur)) {
            if (depth >= kMaxDepth) {
                out[0] = '\0';
                return false;
            }
            chain[depth++] = cur;
        }
        u32 pos = 0;
        for (u32 i = depth; i-- > 0;) {
            const char* name = ram.node(chain[i]).name;
            if (pos != 0) {
                if (pos + 1 >= Dos::kMaxPath) {
                    out[pos] = '\0';
                    return false;
                }
                out[pos++] = '/';
            }
            for (u32 k = 0; name[k] != '\0'; ++k) {
                if (pos + 1 >= Dos::kMaxPath) {
                    out[pos] = '\0';
                    return false;
                }
                out[pos++] = name[k];
            }
        }
        out[pos] = '\0';
        return true;
    }

    static void split_parent_and_leaf(const char* resolved, char (&parent)[Dos::kMaxPath],
                                      const char*& leaf) {
        u32 slash = 0;
        bool has_slash = false;
        for (u32 i = 0; resolved[i] != '\0'; ++i) {
            if (resolved[i] == '/') {
                slash = i;
                has_slash = true;
            }
        }
        if (has_slash) {
            for (u32 i = 0; i < slash && i + 1 < Dos::kMaxPath; ++i) {
                parent[i] = resolved[i];
            }
            parent[slash < Dos::kMaxPath ? slash : Dos::kMaxPath - 1] = '\0';
            leaf = resolved + slash + 1;
        } else {
            parent[0] = '\0';
            leaf = resolved;
        }
    }

    static u32 ram_alloc(void* ctx, u32 bytes) {
        return of(ctx).exec_->alloc_mem(bytes, MEMF_PUBLIC);
    }

    static void ram_free(void* ctx, u32 addr, u32 bytes) {
        Dos& d = of(ctx);
        if (addr != 0 && d.m_ != nullptr) {
            d.exec_->free_mem(native::guest_address(*d.m_, addr), bytes);
        }
    }

    static void ram_read(void* ctx, u32 addr, u8* dst, u32 n) {
        Dos& d = of(ctx);
        if (n == 0 || d.m_ == nullptr) {
            return;
        }
        Bus b(*d.m_);
        const u8* src = b.bytes_at(addr, n);
        if (src != nullptr) {
            for (u32 i = 0; i < n; ++i) {
                dst[i] = src[i];
            }
        }
    }

    static void ram_write(void* ctx, u32 addr, const u8* src, u32 n) {
        Dos& d = of(ctx);
        if (n == 0 || d.m_ == nullptr) {
            return;
        }
        Bus b(*d.m_);
        u8* dst = b.bytes_at(addr, n);
        if (dst != nullptr) {
            for (u32 i = 0; i < n; ++i) {
                dst[i] = src[i];
            }
        }
    }

    static void ram_now(void* ctx, u32& days, u32& minute, u32& tick) {
        const DosStamp s = current_stamp(of(ctx));
        days = s.days;
        minute = s.minutes;
        tick = s.ticks;
    }

    // --- built-in files ----------------------------------------------------

    static bool is_overlay_key(u32 key) { return key >= Dos::kOverlayKeyBase; }

    // The leaf of path when it names an entry of the overlay directory
    // dir_path; null otherwise. Names compare without regard to case.
    static const char* overlay_leaf(const char* dir_path, const char* path) {
        u32 i = 0;
        for (; dir_path[i] != '\0'; ++i) {
            if (upper(dir_path[i]) != upper(path[i])) {
                return nullptr;
            }
        }
        if (dir_path[0] != '\0') {
            if (path[i] != '/') {
                return nullptr;
            }
            ++i;
        }
        const char* leaf = path + i;
        if (leaf[0] == '\0') {
            return nullptr;
        }
        for (const char* c = leaf; *c != '\0'; ++c) {
            if (*c == '/') {
                return nullptr;
            }
        }
        return leaf;
    }

    static bool overlay_dir_is(const char* dir_path, const char* path) {
        u32 i = 0;
        for (; dir_path[i] != '\0'; ++i) {
            if (upper(dir_path[i]) != upper(path[i])) {
                return false;
            }
        }
        return path[i] == '\0';
    }

    static const Dos::OverlayFile* overlay_file_at(const Dos& d, u8 vol, const char* path) {
        for (u32 i = 0; i < d.overlay_count_; ++i) {
            const Dos::Overlay& o = d.overlays_[i];
            if (!o.present || o.volume != vol) {
                continue;
            }
            const char* leaf = overlay_leaf(o.path, path);
            if (leaf == nullptr) {
                continue;
            }
            const u32 length = length_of(leaf);
            for (u32 f = 0; f < o.count; ++f) {
                if (same_name(leaf, length, o.files[f].name)) {
                    return &o.files[f];
                }
            }
        }
        return nullptr;
    }

    static const Dos::OverlayFile* overlay_file_of(const Dos& d, const DirEntry& entry) {
        if (!is_overlay_key(entry.header_block)) {
            return nullptr;
        }
        const u32 key = entry.header_block - Dos::kOverlayKeyBase;
        const u32 overlay = key / Dos::kMaxOverlayFiles;
        const u32 file = key % Dos::kMaxOverlayFiles;
        if (overlay >= d.overlay_count_ || file >= d.overlays_[overlay].count) {
            return nullptr;
        }
        return &d.overlays_[overlay].files[file];
    }

    static DirEntry overlay_entry(u8 vol, const Dos::OverlayFile& file) {
        DirEntry entry{};
        copy_cstr(entry.name, file.name, sizeof entry.name);
        entry.size = file.size;
        entry.header_block = file.key;
        entry.volume = vol;
        return entry;
    }

    // The volume's own lookup, without the built-in files.
    static u32 base_find(const Dos& d, u8 vol, const char* path, DirEntry& out) {
        if (vol == Dos::kVolRam) {
            u32 node = RamFs::kNone;
            const u32 err = d.ram_.find_path(path, node);
            if (err != 0) {
                return err;
            }
            out = ram_entry(d, node);
            return 0;
        }
        if (vol == Dos::kVolRomFonts) {
            if (path[0] != '\0') {
                return ERROR_OBJECT_NOT_FOUND;
            }
            out = rom_fonts_root();
            return 0;
        }
        const AdfVolume* disk = disk_of(d, vol);
        if (disk == nullptr) {
            return no_volume_error(d, vol);
        }
        const FsError err = adf_find(*disk, path, out);
        out.volume = vol;
        return err == FsError::Ok ? 0 : io_error_of(err);
    }

    // A built-in file that no file or directory of the volume hides.
    static const Dos::OverlayFile* overlay_file_for_change(const Dos& d, u8 vol,
                                                           const char* path) {
        const Dos::OverlayFile* file = overlay_file_at(d, vol, path);
        if (file == nullptr) {
            return nullptr;
        }
        DirEntry entry{};
        return base_find(d, vol, path, entry) == 0 ? nullptr : file;
    }

    // The built-in files of the directory path, after its own entries; one
    // that the directory hides is not among them.
    static void list_overlay(const Dos& d, u8 vol, const char* path, DirVisitor visitor,
                             void* ctx) {
        if (visitor == nullptr) {
            return;
        }
        for (u32 i = 0; i < d.overlay_count_; ++i) {
            const Dos::Overlay& o = d.overlays_[i];
            if (!o.present || o.volume != vol || !overlay_dir_is(o.path, path)) {
                continue;
            }
            for (u32 f = 0; f < o.count; ++f) {
                char full[Dos::kMaxPath];
                DirEntry hidden{};
                if (!join_volume_path(path, o.files[f].name, full) ||
                    base_find(d, vol, full, hidden) == 0) {
                    continue;
                }
                visitor(ctx, overlay_entry(vol, o.files[f]));
            }
        }
    }

    static u32 fs_find(const Dos& d, u8 vol, const char* path, DirEntry& out) {
        const u32 err = base_find(d, vol, path, out);
        if (err != ERROR_OBJECT_NOT_FOUND) {
            return err;
        }
        const Dos::OverlayFile* file = overlay_file_at(d, vol, path);
        if (file == nullptr) {
            return err;
        }
        out = overlay_entry(vol, *file);
        return 0;
    }

    // What adf_list hands a visitor, with the entries marked as being on
    // the drive they were read from.
    struct DriveVisit {
        DirVisitor visitor;
        void* ctx;
        u8 vol;
    };

    static void visit_on_drive(void* at, const DirEntry& entry) {
        const DriveVisit& v = *static_cast<const DriveVisit*>(at);
        if (v.visitor == nullptr) {
            return;
        }
        DirEntry on_drive = entry;
        on_drive.volume = v.vol;
        v.visitor(v.ctx, on_drive);
    }

    static u32 list_drive(const Dos& d, u8 vol, const char* path, DirVisitor visitor, void* ctx) {
        if (vol == Dos::kVolRomFonts) {
            if (path[0] != '\0') {
                return ERROR_OBJECT_NOT_FOUND;
            }
            list_overlay(d, vol, path, visitor, ctx);
            return 0;
        }
        const AdfVolume* disk = disk_of(d, vol);
        if (disk == nullptr) {
            return no_volume_error(d, vol);
        }
        DriveVisit v{visitor, ctx, vol};
        const FsError err = adf_list(*disk, path, visit_on_drive, &v);
        if (err != FsError::Ok) {
            return io_error_of(err);
        }
        list_overlay(d, vol, path, visitor, ctx);
        return 0;
    }

    static u32 fs_list(const Dos& d, u8 vol, const char* path, DirVisitor visitor, void* ctx) {
        if (vol == Dos::kVolRam) {
            u32 dir = RamFs::kNone;
            const u32 err = d.ram_.find_path(path, dir);
            if (err != 0) {
                return err;
            }
            if (!d.ram_.node(dir).is_dir) {
                return ERROR_OBJECT_WRONG_TYPE;
            }
            for (u32 child = d.ram_.next_child(dir, RamFs::kNone); child != RamFs::kNone;
                 child = d.ram_.next_child(dir, child)) {
                if (visitor != nullptr) {
                    visitor(ctx, ram_entry(d, child));
                }
            }
            list_overlay(d, vol, path, visitor, ctx);
            return 0;
        }
        return list_drive(d, vol, path, visitor, ctx);
    }

    static u32 fs_list_from(const Dos& d, const DirEntry& dir, const char* path, u32 after_key,
                            bool from_start, DirVisitor visitor, void* ctx) {
        if (dir.volume == Dos::kVolRam) {
            if (dir.header_block == 0) {
                return ERROR_OBJECT_NOT_FOUND;
            }
            const u32 dir_node = dir.header_block - 1;
            if (!d.ram_.valid(dir_node)) {
                return ERROR_OBJECT_NOT_FOUND;
            }
            if (!d.ram_.node(dir_node).is_dir) {
                return ERROR_OBJECT_WRONG_TYPE;
            }
            const u32 start = (from_start || after_key == 0) ? RamFs::kNone : (after_key - 1);
            for (u32 child = d.ram_.next_child(dir_node, start); child != RamFs::kNone;
                 child = d.ram_.next_child(dir_node, child)) {
                if (visitor != nullptr) {
                    visitor(ctx, ram_entry(d, child));
                }
            }
            list_overlay(d, dir.volume, path, visitor, ctx);
            return 0;
        }
        return list_drive(d, dir.volume, path, visitor, ctx);
    }

    static u32 fs_read(const Dos& d, const DirEntry& entry, u32 pos, u8* dst, u32 n, u32& got) {
        if (const Dos::OverlayFile* file = overlay_file_of(d, entry)) {
            const u32 left = pos < file->size ? file->size - pos : 0;
            const u32 count = n < left ? n : left;
            for (u32 i = 0; i < count; ++i) {
                dst[i] = file->data[pos + i];
            }
            got = count;
            return 0;
        }
        if (entry.volume == Dos::kVolRam) {
            if (entry.header_block == 0) {
                got = 0;
                return ERROR_OBJECT_NOT_FOUND;
            }
            return d.ram_.read(entry.header_block - 1, pos, dst, n, got);
        }
        const AdfVolume* disk = disk_of(d, entry.volume);
        if (disk == nullptr) {
            got = 0;
            return no_volume_error(d, entry.volume);
        }
        const FsError err = adf_read(*disk, entry, pos, dst, n, got);
        return err == FsError::Ok ? 0 : io_error_of(err);
    }

    static u32 fs_size(const Dos& d, const DirEntry& entry) {
        if (const Dos::OverlayFile* file = overlay_file_of(d, entry)) {
            return file->size;
        }
        if (entry.volume == Dos::kVolRam) {
            if (entry.header_block == 0) {
                return 0;
            }
            const u32 node = entry.header_block - 1;
            if (!d.ram_.valid(node) || d.ram_.node(node).is_dir) {
                return 0;
            }
            return d.ram_.node(node).size;
        }
        // A disk that can be written is asked, as another handle may have changed the file.
        if (!entry.is_dir && writable_disk(d, entry.volume)) {
            u8 header_buf[amiga_fs_detail::block_bytes];
            FsError error = FsError::Ok;
            const u8* header =
                amiga_fs_detail::load_header(d.drives_[entry.volume].volume, entry.header_block,
                                             header_buf, error);
            return header != nullptr ? amiga_fs_detail::long_at(header, amiga_fs_detail::l_size)
                                     : entry.size;
        }
        return entry.size;
    }

    static void fs_canonical(const Dos& d, u8 vol, const char* resolved,
                             char (&out)[Dos::kMaxPath]) {
        if (resolved[0] == '\0') {
            out[0] = '\0';
            return;
        }
        char probe[Dos::kMaxPath];
        u32 out_pos = 0;
        u32 i = 0;
        while (resolved[i] != '\0') {
            u32 comp_len = 0;
            while (resolved[i + comp_len] != '\0' && resolved[i + comp_len] != '/') {
                ++comp_len;
            }
            if (out_pos != 0 && out_pos + 1 < Dos::kMaxPath) {
                probe[out_pos] = '/';
                out[out_pos] = '/';
                ++out_pos;
            }
            u32 p_pos = out_pos;
            for (u32 k = 0; k < comp_len && p_pos + 1 < Dos::kMaxPath; ++k) {
                probe[p_pos++] = resolved[i + k];
            }
            probe[p_pos] = '\0';
            DirEntry e{};
            const char* name = probe + out_pos;
            if (fs_find(d, vol, probe, e) == 0 && e.name[0] != '\0') {
                name = e.name;
            }
            for (u32 k = 0; name[k] != '\0' && out_pos + 1 < Dos::kMaxPath; ++k) {
                out[out_pos] = name[k];
                probe[out_pos] = name[k];
                ++out_pos;
            }
            i += comp_len;
            if (resolved[i] == '/') {
                ++i;
            }
        }
        out[out_pos] = '\0';
    }

    struct FsMeta {
        u32 type;
        u32 size;
        u32 num_blocks;
        u32 protection;
        u32 days;
        u32 minute;
        u32 tick;
        char comment[Dos::kMaxComment + 1];
        u32 comment_len;
        u32 owner;
    };

    static u32 fs_meta(const Dos& d, const DirEntry& entry, FsMeta& out) {
        if (const Dos::OverlayFile* file = overlay_file_of(d, entry)) {
            out = FsMeta{};
            out.type = ST_FILE;
            out.size = file->size;
            out.num_blocks = file->size == 0 ? 0 : (file->size - 1) / 512 + 1;
            out.protection = kFibfWrite | kFibfDelete;
            return 0;
        }
        if (entry.volume == Dos::kVolRam) {
            if (entry.header_block == 0) {
                return ERROR_OBJECT_NOT_FOUND;
            }
            const u32 node = entry.header_block - 1;
            if (!d.ram_.valid(node)) {
                return ERROR_OBJECT_NOT_FOUND;
            }
            const RamFs::Node& n = d.ram_.node(node);
            out.type = node == 0 ? ST_ROOT : (n.is_dir ? ST_USERDIR : ST_FILE);
            out.size = n.is_dir ? 0 : n.size;
            out.num_blocks = n.is_dir || n.size == 0 ? 0 : (n.size - 1) / 512 + 1;
            out.protection = n.protection;
            out.days = n.date.days;
            out.minute = n.date.minute;
            out.tick = n.date.tick;
            const u32 clen = length_of(n.comment);
            out.comment_len = clen < Dos::kMaxComment ? clen : Dos::kMaxComment;
            for (u32 i = 0; i < out.comment_len; ++i) {
                out.comment[i] = n.comment[i];
            }
            out.comment[out.comment_len] = '\0';
            out.owner = n.owner;
            return 0;
        }
        if (entry.volume == Dos::kVolRomFonts) {
            out = FsMeta{};
            out.type = ST_ROOT;
            return 0;
        }
        using namespace amiga_fs_detail;
        FsError error = FsError::Ok;
        const AdfVolume* disk = disk_of(d, entry.volume);
        if (disk == nullptr) {
            return no_volume_error(d, entry.volume);
        }
        u8 header_buf[block_bytes];
        const u8* header = load_header(*disk, entry.header_block, header_buf, error);
        if (header == nullptr) {
            return io_error_of(error);
        }
        const u32 payload = disk->ffs ? block_bytes : block_bytes - ofs_header_bytes;
        // The size is the header's own, which a write to the disk may have changed.
        const u32 size = entry.is_dir ? 0 : long_at(header, l_size);
        out.type = long_at(header, l_sec_type);
        out.size = size;
        out.num_blocks = entry.is_dir ? 0 : (size + payload - 1) / payload;
        out.protection = long_at(header, block_longs - 48);
        out.days = long_at(header, block_longs - 23);
        out.minute = long_at(header, block_longs - 22);
        out.tick = long_at(header, block_longs - 21);
        const u8* comment = header + (block_longs - 46) * 4;
        out.comment_len = comment[0] < Dos::kMaxComment ? comment[0] : Dos::kMaxComment;
        for (u32 i = 0; i < out.comment_len; ++i) {
            out.comment[i] = static_cast<char>(comment[1 + i]);
        }
        out.comment[out.comment_len] = '\0';
        out.owner = 0;
        return 0;
    }

    // --- writing disks -----------------------------------------------------

    static AmigaDate amiga_now(const Dos& d) {
        const DosStamp s = current_stamp(d);
        return AmigaDate{s.days, s.minutes, s.ticks};
    }

    // The IoErr code a call that used the writer ends with, 0 for success.
    // The disk is flushed once, whatever the result, unless the writer
    // refused before it wrote anything. A change that is written but cannot
    // be flushed fails too.
    static u32 finish_write(const Dos& d, u8 vol, FsError result) {
        const BlockSource& source = d.drives_[vol].volume.source;
        const bool flushed =
            result == FsError::ReadOnly || source.flush == nullptr || source.flush(source.ctx);
        if (result != FsError::Ok) {
            return io_error_of(result);
        }
        return flushed ? 0 : ERROR_NOT_A_DOS_DISK;
    }

    // Whether the object has the protection bit set that denies an access.
    static bool disk_denies(const Dos& d, const DirEntry& entry, u32 bit) {
        FsMeta meta{};
        return fs_meta(d, entry, meta) == 0 && (meta.protection & bit) != 0;
    }

    // Where a file written to a disk goes: the directory it is in, its leaf
    // name, and the file that has the name already, if any.
    struct DiskTarget {
        DirEntry dir;
        DirEntry file;
        const char* leaf;
        bool exists;
    };

    // Finds the target for the file at the path, to be made or written anew.
    // Fails when the disk cannot be written, the path is the root, its
    // directory is not there, or the name is a directory or a file that is
    // write protected or in use. Returns the IoErr code.
    static u32 find_disk_target(Dos& d, u8 vol, const char* resolved, DiskTarget& t) {
        if (!writable_disk(d, vol)) {
            return ERROR_DISK_WRITE_PROTECTED;
        }
        if (resolved[0] == '\0') {
            return ERROR_OBJECT_WRONG_TYPE;
        }
        char parent[Dos::kMaxPath];
        split_parent_and_leaf(resolved, parent, t.leaf);
        u32 err = fs_find(d, vol, parent, t.dir);
        if (err != 0) {
            return err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : err;
        }
        if (!t.dir.is_dir) {
            return ERROR_DIR_NOT_FOUND;
        }
        // A built-in file of the name is not there to replace: the new
        // file hides it.
        err = base_find(d, vol, resolved, t.file);
        t.exists = err == 0;
        if (!t.exists) {
            return err == ERROR_OBJECT_NOT_FOUND ? 0 : err;
        }
        if (t.file.is_dir) {
            return ERROR_OBJECT_EXISTS;
        }
        if (disk_denies(d, t.file, kFibfWrite)) {
            return ERROR_WRITE_PROTECTED;
        }
        return object_busy(d, vol, t.file.header_block, true) ? ERROR_OBJECT_IN_USE : 0;
    }

    // Makes the target's file, or empties the one that is there.
    static FsError start_disk_file(const Dos& d, u8 vol, DiskTarget& t) {
        const AdfVolume& disk = d.drives_[vol].volume;
        if (t.exists) {
            t.file.size = 0;
            return adf_set_size(disk, t.file.header_block, 0, amiga_now(d));
        }
        const FsError error =
            adf_create_file(disk, t.dir.header_block, t.leaf, amiga_now(d), t.file);
        t.file.volume = vol;
        return error;
    }

    // Writes a whole file to a disk, made or emptied first; one that cannot be
    // written to the end is not left behind. Returns the IoErr code.
    static u32 write_disk_file(Dos& d, u8 vol, const char* resolved, const u8* data, u32 bytes) {
        DiskTarget t{};
        const u32 err = find_disk_target(d, vol, resolved, t);
        if (err != 0) {
            return err;
        }
        const AdfVolume& disk = d.drives_[vol].volume;
        FsError result = start_disk_file(d, vol, t);
        if (result == FsError::Ok) {
            u32 written = 0;
            result = adf_write(disk, t.file.header_block, 0, data, bytes, amiga_now(d), written);
            if (result != FsError::Ok) {
                adf_delete(disk, t.file.header_block, amiga_now(d));
            }
        }
        return finish_write(d, vol, result);
    }

    // Deletes the file at the path, or with allow_dir an empty directory
    // too. Returns the IoErr code.
    static u32 delete_disk_object(Dos& d, u8 vol, const char* resolved, bool allow_dir) {
        if (overlay_file_for_change(d, vol, resolved) != nullptr) {
            return ERROR_WRITE_PROTECTED;
        }
        if (!writable_disk(d, vol)) {
            return ERROR_DISK_WRITE_PROTECTED;
        }
        if (resolved[0] == '\0') {
            return ERROR_OBJECT_WRONG_TYPE;
        }
        DirEntry entry{};
        const u32 err = fs_find(d, vol, resolved, entry);
        if (err != 0) {
            return err;
        }
        if (entry.is_dir && !allow_dir) {
            return ERROR_OBJECT_WRONG_TYPE;
        }
        if (object_busy(d, vol, entry.header_block, true)) {
            return ERROR_OBJECT_IN_USE;
        }
        if (disk_denies(d, entry, kFibfDelete)) {
            return ERROR_DELETE_PROTECTED;
        }
        if (entry.is_dir) {
            ++d.names_changed_;
        }
        return finish_write(d, vol,
                            adf_delete(d.drives_[vol].volume, entry.header_block, amiga_now(d)));
    }

    // Moves the object at old_resolved to new_resolved on one disk. Returns
    // the IoErr code.
    static u32 rename_disk_object(Dos& d, u8 vol, const char* old_resolved,
                                  const char* new_resolved) {
        if (overlay_file_for_change(d, vol, old_resolved) != nullptr) {
            return ERROR_WRITE_PROTECTED;
        }
        if (!writable_disk(d, vol)) {
            return ERROR_DISK_WRITE_PROTECTED;
        }
        DirEntry object{};
        u32 err = fs_find(d, vol, old_resolved, object);
        if (err != 0) {
            return err;
        }
        if (is_root_entry(d, object)) {
            return ERROR_OBJECT_IN_USE;
        }
        if (new_resolved[0] == '\0') {
            return ERROR_OBJECT_EXISTS;
        }
        char parent[Dos::kMaxPath];
        const char* leaf = nullptr;
        split_parent_and_leaf(new_resolved, parent, leaf);
        DirEntry dir{};
        err = fs_find(d, vol, parent, dir);
        if (err != 0) {
            return err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : err;
        }
        if (!dir.is_dir) {
            return ERROR_DIR_NOT_FOUND;
        }
        if (object.is_dir) {
            ++d.names_changed_;
        }
        const FsError result = adf_rename(d.drives_[vol].volume, object.header_block,
                                          dir.header_block, leaf, amiga_now(d));
        const u32 code = finish_write(d, vol, result);
        // A directory moved into itself or below.
        return result == FsError::Loop ? ERROR_OBJECT_IN_USE : code;
    }

    // Makes the directory at the path. Returns the IoErr code.
    static u32 create_disk_dir(Dos& d, u8 vol, const char* resolved, DirEntry& entry) {
        if (!writable_disk(d, vol)) {
            return ERROR_DISK_WRITE_PROTECTED;
        }
        if (resolved[0] == '\0') {
            return ERROR_OBJECT_EXISTS;
        }
        char parent[Dos::kMaxPath];
        const char* leaf = nullptr;
        split_parent_and_leaf(resolved, parent, leaf);
        DirEntry dir{};
        const u32 err = fs_find(d, vol, parent, dir);
        if (err != 0) {
            return err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : err;
        }
        if (!dir.is_dir) {
            return ERROR_DIR_NOT_FOUND;
        }
        ++d.names_changed_;
        const FsError result =
            adf_create_dir(d.drives_[vol].volume, dir.header_block, leaf, amiga_now(d), entry);
        entry.volume = vol;
        return finish_write(d, vol, result);
    }

    // Changes the header of the object at the path with a writer call:
    // change(disk, header block, now) returns its result. Returns the IoErr
    // code.
    template <typename Change>
    static u32 change_disk_object(Dos& d, u8 vol, const char* resolved, Change change) {
        if (overlay_file_for_change(d, vol, resolved) != nullptr) {
            return ERROR_WRITE_PROTECTED;
        }
        if (!writable_disk(d, vol)) {
            return ERROR_DISK_WRITE_PROTECTED;
        }
        DirEntry entry{};
        const u32 err = fs_find(d, vol, resolved, entry);
        if (err != 0) {
            return err;
        }
        return finish_write(d, vol,
                            change(d.drives_[vol].volume, entry.header_block, amiga_now(d)));
    }

    // Ends a call that changed an object of a disk: D0 is DOSTRUE, or the
    // error is the IoErr code.
    static bool finish_change(Dos& d, Bus& b, u32 err) {
        if (err != 0) {
            fail(d, b, err, DOSFALSE);
            return false;
        }
        native::set_result(b.machine(), DOSTRUE);
        return true;
    }

    // The path of the object at header_block from the root, which its
    // headers give on the way up, put together from the end of a buffer.
    // False when a header cannot be read or the path does not fit.
    static bool disk_path_of(const AdfVolume& disk, u32 header_block,
                             char (&out)[Dos::kMaxPath]) {
        using namespace amiga_fs_detail;
        char tmp[Dos::kMaxPath];
        u32 at = Dos::kMaxPath - 1;
        tmp[at] = '\0';
        u8 buf[block_bytes];
        FsError error = FsError::Ok;
        u32 block = header_block;
        for (u32 step = 0; block != disk.root_block; ++step) {
            const u8* header = load_header(disk, block, buf, error);
            const u32 length = header != nullptr ? header[l_name * 4] : 0;
            if (header == nullptr || step >= Dos::kMaxPath / 2 || length > name_max ||
                length + 1 > at) {
                return false;
            }
            if (at != Dos::kMaxPath - 1) {
                tmp[--at] = '/';
            }
            at -= length;
            __builtin_memcpy(tmp + at, header + l_name * 4 + 1, length);
            block = long_at(header, l_parent);
        }
        copy_cstr(out, tmp + at, Dos::kMaxPath);
        return true;
    }

    // After a rename, the locks and files on the disk, and the CLIs' current
    // directory names, have the paths their headers give now.
    static void refresh_disk_paths(Dos& d, Bus& b, u8 vol) {
        const AdfVolume& disk = d.drives_[vol].volume;
        const auto refresh = [&](DirEntry& entry, char (&path)[Dos::kMaxPath]) {
            char fresh[Dos::kMaxPath];
            if (entry.header_block == disk.root_block ||
                !disk_path_of(disk, entry.header_block, fresh)) {
                return;
            }
            copy_cstr(path, fresh, sizeof path);
            const char* leaf = fresh;
            for (const char* c = fresh; *c != '\0'; ++c) {
                leaf = *c == '/' ? c + 1 : leaf;
            }
            copy_cstr(entry.name, leaf, sizeof entry.name);
        };
        for (u32 i = 0; i < d.lock_slots_.size(); ++i) {
            Dos::LockSlot& l = d.lock_slots_[i];
            if (l.used && l.entry.volume == vol) {
                refresh(l.entry, l.path);
            }
        }
        for (Dos::LockSlot& l : d.assign_lock_slots_) {
            if (l.used && l.entry.volume == vol) {
                refresh(l.entry, l.path);
            }
        }
        for (u32 i = kConsoleOut + 1; i < d.files_.size(); ++i) {
            Dos::FileSlot& f = d.files_[i];
            if (f.stream == Dos::Stream::File && f.entry.volume == vol) {
                refresh(f.entry, f.path);
            }
        }
        for (u32 i = 0; i < d.procs_.size(); ++i) {
            Dos::ProcContext& p = d.procs_[i];
            const u32 cur = p.used && p.cli != 0 ? b.r32(p.process + pr_CurrentDir) : 0;
            const Dos::LockSlot* slot = b.ok() && cur != 0 ? find_lock_slot(d, cur) : nullptr;
            if (slot != nullptr && slot->entry.volume == vol) {
                char full_name[kMaxName];
                format_volume_path(volume_name(d, vol), slot->path, full_name, sizeof full_name);
                put_bstr(b, p.set_name, full_name, 255);
                b.w32(p.cli + cli_SetName, p.set_name >> 2);
            }
        }
    }

    // Open for a file on a disk: found, or made or emptied when the mode asks
    // for it and the disk can be written. Disks that can be written keep the
    // protection and exclusive-use rules RAM: has.
    static void open_disk(Dos& d, Bus& b, i64 slot, u8 vol, const char* resolved, u32 mode) {
        const bool tracked = writable_disk(d, vol);
        if (mode != MODE_OLDFILE && !tracked) {
            fail(d, b, ERROR_DISK_WRITE_PROTECTED, 0);
            return;
        }
        DirEntry entry{};
        bool exclusive = false;
        u32 err = fs_find(d, vol, resolved, entry);
        if (mode == MODE_NEWFILE || (mode == MODE_READWRITE && err == ERROR_OBJECT_NOT_FOUND)) {
            if (slot < 0) {
                no_memory_for(d, b, "file handle");
                return;
            }
            DiskTarget target{};
            err = find_disk_target(d, vol, resolved, target);
            if (err == 0) {
                err = finish_write(d, vol, start_disk_file(d, vol, target));
            }
            entry = target.file;
            exclusive = mode == MODE_NEWFILE;
        } else if (err == 0) {
            const u32 needs = mode == MODE_READWRITE ? kFibfWrite : kFibfRead;
            if (entry.is_dir) {
                err = ERROR_OBJECT_WRONG_TYPE;
            } else if (tracked && disk_denies(d, entry, needs)) {
                err = needs == kFibfWrite ? ERROR_WRITE_PROTECTED : ERROR_READ_PROTECTED;
            } else if (tracked && object_busy(d, vol, entry.header_block, false)) {
                err = ERROR_OBJECT_IN_USE;
            } else if (slot < 0) {
                no_memory_for(d, b, "file handle");
                return;
            }
        }
        if (err != 0) {
            fail(d, b, err, 0);
            return;
        }
        char canonical[Dos::kMaxPath];
        fs_canonical(d, vol, resolved, canonical);
        open_slot(d, static_cast<u32>(slot),
                  make_file_slot(Dos::Stream::File, entry, canonical, d.cur_owner(), exclusive));
        init_handle(d, b, static_cast<u32>(slot), false);
        native::set_result(b.machine(), handle_bptr(d, static_cast<u32>(slot)));
    }

    // Writes bytes at the position of a handle on a disk; false, with IoErr
    // set, if they cannot all be stored. A disk that fills up keeps what fitted.
    static bool write_disk(Dos& d, Bus& b, Dos::FileSlot& f, const u8* data, u32 bytes) {
        const u8 vol = f.entry.volume;
        if (!writable_disk(d, vol)) {
            set_io_err(d, b, ERROR_DISK_WRITE_PROTECTED);
            return false;
        }
        f.has_unget = false;
        f.has_last = false;
        if (bytes == 0) {
            return true;
        }
        if (disk_denies(d, f.entry, kFibfWrite)) {
            set_io_err(d, b, ERROR_WRITE_PROTECTED);
            return false;
        }
        u32 written = 0;
        const FsError result = adf_write(d.drives_[vol].volume, f.entry.header_block, f.pos, data,
                                         bytes, amiga_now(d), written);
        // The data is flushed when the handle closes: a flush for every
        // Write would reach the medium once per buffered chunk.
        const u32 err = result == FsError::Ok ? 0 : finish_write(d, vol, result);
        f.pos += written;
        f.entry.size = fs_size(d, f.entry);
        if (err != 0) {
            set_io_err(d, b, err);
            return false;
        }
        return true;
    }

    // --- names and paths ---------------------------------------------------

    // Reads a guest name; false if it faults (b.ok() is then false) or is
    // longer than dos takes, which sets IoErr.
    static bool read_name(Dos& d, Bus& b, u32 addr, char (&name)[kMaxName]) {
        if (b.string(addr, name, kMaxName)) {
            return true;
        }
        if (b.ok()) {
            set_io_err(d, b, ERROR_INVALID_COMPONENT_NAME);
        }
        return false;
    }

    static bool is_console(const char* name) {
        return same_name(name, length_of(name), "*") ||
               same_name(name, length_of(name), "CONSOLE:");
    }

    static bool is_nil(const char* name) {
        return same_name(name, length_of(name), "NIL:") ||
               same_name(name, length_of(name), "NIL");
    }

    static bool is_volume_or_device(const Dos& d, const char* name, u32 len) {
        u8 vol = 0;
        return drive_of_volume(d, name, len, vol) || drive_of_device(d, name, len, vol) ||
               same_name(name, len, "Ram Disk") || same_name(name, len, "RAM");
    }

    static bool is_mounted_device(const Dos& d, const char* name, u32 colon) {
        if (colon == 0 || is_volume_or_device(d, name, colon)) {
            return true;
        }
        return find_assign(d, name, colon) != nullptr || same_name(name, colon, kRomFontsName);
    }

    static Dos::AssignEntry* find_assign(Dos& d, const char* name, u32 count) {
        return d.assigns_.find_if(
            [name, count](const Dos::AssignEntry& e) { return same_name(name, count, e.name); });
    }

    static const Dos::AssignEntry* find_assign(const Dos& d, const char* name, u32 count) {
        return d.assigns_.find_if(
            [name, count](const Dos::AssignEntry& e) { return same_name(name, count, e.name); });
    }

    static void release_lock(Dos& d, u32 bptr) {
        if (bptr == 0) {
            return;
        }
        const i64 user = lock_slot(d, bptr);
        if (user >= 0) {
            release_entry(d, d.lock_slots_[user].entry);
            d.lock_slots_[user].used = false;
            d.lock_slots_[user].owner = 0;
            d.lock_slots_[user].exclusive = false;
            return;
        }
        const i64 assign = assign_lock_slot(d, bptr);
        if (assign >= 0) {
            release_entry(d, d.assign_lock_slots_[assign].entry);
            d.assign_lock_slots_[assign].used = false;
            d.assign_lock_slots_[assign].owner = 0;
            d.assign_lock_slots_[assign].exclusive = false;
        }
    }

    static bool alloc_assign_lock(Dos& d, Bus& b, const char* path, const DirEntry& entry,
                                  u32& out_bptr) {
        if (entry.volume == Dos::kVolRam && entry.header_block > 0 &&
            ram_node_busy(d, entry.header_block - 1, false)) {
            return false;
        }
        for (u32 i = 0; i < Dos::kMaxAssignLocks; ++i) {
            if (!d.assign_lock_slots_[i].used) {
                Dos::LockSlot& l = d.assign_lock_slots_[i];
                l.used = true;
                l.owner = 0;
                l.exclusive = false;
                l.entry = entry;
                char canonical[Dos::kMaxPath];
                fs_canonical(d, entry.volume, path, canonical);
                copy_cstr(l.path, canonical, Dos::kMaxPath);
                retain_entry(d, entry);
                init_lock_at(d, b, d.assign_locks_ + i * fl_SIZEOF, entry.volume,
                             entry.header_block, SHARED_LOCK);
                out_bptr = assign_lock_bptr(d, i);
                return b.ok();
            }
        }
        return false;
    }

    // The volumes of the disks in the drives (floppy drives, then hard disk
    // partitions), the RAM: volume, the devices DF0: to DF3: and of the hard
    // disk partitions, RAM: and the assigns; DosInfo's list starts at the
    // first of them.
    static void relink_dos_list(Dos& d, Bus& b) {
        ++d.names_changed_;
        u32 prev = 0;
        auto link = [&](u32 node) {
            if (prev == 0) {
                b.w32(d.block_ + kInfoAt + di_DevInfo, node >> 2);
            } else {
                b.w32(prev + dol_Next, node >> 2);
            }
            prev = node;
        };
        for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
            if (d.drives_[i].has_disk) {
                link(d.volume_node_[i]);
            }
        }
        link(d.ram_volume_node_);
        for (u8 i = 0; i < Dos::kMaxDrives; ++i) {
            if (has_device(d, i)) {
                link(d.device_node_[i]);
            }
        }
        link(d.ram_device_node_);
        for (const Dos::AssignEntry& e : d.assigns_) {
            if (e.node != 0) {
                b.w32(prev + dol_Next, e.node >> 2);
                prev = e.node;
            }
        }
        for (const Dos::UserEntry& e : d.user_entries_) {
            b.w32(prev + dol_Next, e.node >> 2);
            prev = e.node;
        }
        b.w32(prev + dol_Next, 0);
    }

    static bool build_assign_node(Dos& d, Bus& b, Dos::AssignEntry& e) {
        const u32 name_len = length_of(e.name);
        const u32 bstr_bytes = align4(1 + name_len + 1);
        u32 extra_bytes = 0;
        if (e.type == DLT_LATE || e.type == DLT_NONBINDING) {
            extra_bytes = align4(length_of(e.path) + 1);
        } else if (e.type == DLT_DIRECTORY && e.dir_count > 1) {
            extra_bytes = (e.dir_count - 1) * AssignList_SIZEOF;
        }
        const u32 total = DosList_SIZEOF + bstr_bytes + extra_bytes;
        const u32 node = d.exec_->alloc_mem(total, MEMF_PUBLIC | MEMF_CLEAR);
        if (node == 0) {
            return false;
        }
        b.w32(node + dol_Next, 0);
        b.w32(node + dol_Type, e.type);
        u32 task = d.port_[0];
        if (e.type == DLT_DIRECTORY && e.dir_count > 0) {
            const Dos::LockSlot* slot = find_lock_slot(d, e.locks[0]);
            if (slot != nullptr) {
                task = port_for_volume(d, slot->entry.volume);
            }
        }
        b.w32(node + dol_Task, task);
        const u32 bstr_at = node + DosList_SIZEOF;
        put_bstr(b, bstr_at, e.name, kMaxComponent);
        b.w32(node + dol_Name, bstr_at >> 2);
        if (e.type == DLT_LATE || e.type == DLT_NONBINDING) {
            const u32 path_at = bstr_at + bstr_bytes;
            put_string(b, path_at, e.path);
            b.w32(node + dol_AssignName, path_at);
        } else {
            b.w32(node + dol_Lock, e.locks[0]);
            if (e.dir_count > 1) {
                const u32 list_at = bstr_at + bstr_bytes;
                b.w32(node + dol_List, list_at);
                for (u32 i = 1; i < e.dir_count; ++i) {
                    const u32 al_at = list_at + (i - 1) * AssignList_SIZEOF;
                    const u32 next_al = (i + 1 < e.dir_count) ? (al_at + AssignList_SIZEOF) : 0;
                    b.w32(al_at + al_Next, next_al);
                    b.w32(al_at + al_Lock, e.locks[i]);
                }
            }
        }
        if (!b.ok()) {
            d.exec_->free_mem(node, total);
            return false;
        }
        if (e.node != 0) {
            d.exec_->free_mem(e.node, e.node_bytes);
        }
        e.node = node;
        e.node_bytes = total;
        return true;
    }

    static bool add_default_assign(Dos& d, Bus& b, const char* name, const char* lock_path,
                                   const DirEntry& entry, bool& table_full_out) {
        table_full_out = false;
        Dos::AssignEntry* e = d.assigns_.add();
        if (e == nullptr) {
            table_full_out = true;
            return false;
        }
        u32 lock_bptr = 0;
        if (!alloc_assign_lock(d, b, lock_path, entry, lock_bptr)) {
            d.assigns_.remove(e);
            return false;
        }
        e->type = DLT_DIRECTORY;
        copy_cstr(e->name, name, sizeof e->name);
        e->dir_count = 1;
        e->locks[0] = lock_bptr;
        if (!build_assign_node(d, b, *e)) {
            release_lock(d, lock_bptr);
            d.assigns_.remove(e);
            return false;
        }
        return true;
    }

    static void log_envarc_copy_failure(bool& failed, u32 err) {
        if (!failed) {
            failed = true;
            LogLine().text("dos: failed to copy ENVARC: to ENV: (error ").dec(err).text(")").send();
        }
    }

    static void copy_entry_meta(Dos& d, const DirEntry& entry, u32 dst_node) {
        FsMeta meta{};
        if (fs_meta(d, entry, meta) != 0) {
            return;
        }
        char comment[RamFs::kMaxComment + 1];
        const u32 clen =
            meta.comment_len < RamFs::kMaxComment ? meta.comment_len : RamFs::kMaxComment;
        for (u32 i = 0; i < clen; ++i) {
            comment[i] = meta.comment[i];
        }
        comment[clen] = '\0';
        d.ram_.set_protection(dst_node, meta.protection);
        d.ram_.set_comment(dst_node, comment);
        d.ram_.set_date(dst_node, meta.days, meta.minute, meta.tick);
    }

    static bool copy_envarc_file(Dos& d, const DirEntry& entry, u32 dst_dir, bool& failed) {
        u32 file_node = RamFs::kNone;
        const u32 c_err = d.ram_.create_file(dst_dir, entry.name, file_node);
        if (c_err != 0) {
            log_envarc_copy_failure(failed, c_err);
            return false;
        }
        u8 buf[512];
        u32 offset = 0;
        while (offset < entry.size) {
            u32 want = entry.size - offset;
            if (want > sizeof buf) {
                want = sizeof buf;
            }
            u32 got = 0;
            const FsError r_err =
                adf_read(d.drives_[d.boot_vol_].volume, entry, offset, buf, want, got);
            if (r_err != FsError::Ok || got == 0) {
                d.ram_.remove(file_node);
                log_envarc_copy_failure(
                    failed, r_err != FsError::Ok ? io_error_of(r_err) : ERROR_NOT_A_DOS_DISK);
                return false;
            }
            const u32 w_err = d.ram_.write(file_node, offset, buf, got);
            if (w_err != 0) {
                d.ram_.remove(file_node);
                log_envarc_copy_failure(failed, w_err);
                return false;
            }
            offset += got;
        }
        copy_entry_meta(d, entry, file_node);
        return true;
    }

    struct EnvarcCopy {
        Dos* d;
        const char* src_dir;
        u32 dst_dir;
        u32 depth;
        bool failed;
    };

    static void copy_envarc_visitor(void* ctx, const DirEntry& entry) {
        EnvarcCopy& c = *static_cast<EnvarcCopy*>(ctx);
        if (c.failed) {
            return;
        }
        if (entry.is_dir) {
            if (c.depth + 1 >= 16) {
                log_envarc_copy_failure(c.failed, ERROR_TOO_MANY_LEVELS);
                return;
            }
            char sub_path[Dos::kMaxPath];
            u32 pos = 0;
            for (u32 i = 0; c.src_dir[i] != '\0'; ++i) {
                if (pos + 2 >= Dos::kMaxPath) {
                    log_envarc_copy_failure(c.failed, ERROR_INVALID_COMPONENT_NAME);
                    return;
                }
                sub_path[pos++] = c.src_dir[i];
            }
            if (pos != 0) {
                sub_path[pos++] = '/';
            }
            for (u32 i = 0; entry.name[i] != '\0'; ++i) {
                if (pos + 1 >= Dos::kMaxPath) {
                    log_envarc_copy_failure(c.failed, ERROR_INVALID_COMPONENT_NAME);
                    return;
                }
                sub_path[pos++] = entry.name[i];
            }
            sub_path[pos] = '\0';

            u32 sub_dir = RamFs::kNone;
            const u32 d_err = c.d->ram_.create_dir(c.dst_dir, entry.name, sub_dir);
            if (d_err != 0) {
                log_envarc_copy_failure(c.failed, d_err);
                return;
            }
            copy_entry_meta(*c.d, entry, sub_dir);
            copy_envarc_dir(*c.d, sub_path, sub_dir, c.depth + 1, c.failed);
            return;
        }
        copy_envarc_file(*c.d, entry, c.dst_dir, c.failed);
    }

    static void copy_envarc_dir(Dos& d, const char* src_dir, u32 dst_dir, u32 depth, bool& failed) {
        EnvarcCopy ctx{&d, src_dir, dst_dir, depth, failed};
        const u32 err = list_drive(d, d.boot_vol_, src_dir, copy_envarc_visitor, &ctx);
        failed = ctx.failed;
        if (err != 0 && !failed) {
            log_envarc_copy_failure(failed, err);
        }
    }

    static bool resolve_late_assign(Dos& d, Bus& b, Dos::AssignEntry& e, u32& error, u32 depth,
                                    u32 process = 0) {
        char target[Dos::kMaxPath];
        copy_cstr(target, e.path, Dos::kMaxPath);
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        if (!resolve(d, b, target, vol, resolved, error, depth, process)) {
            return false;
        }
        // Another resolution may have bound the assign while this call
        // resolved its path.
        if (e.type != DLT_LATE) {
            return true;
        }
        DirEntry entry{};
        const u32 err = fs_find(d, vol, resolved, entry);
        if (err != 0) {
            error = err;
            return false;
        }
        if (!entry.is_dir) {
            error = ERROR_OBJECT_WRONG_TYPE;
            return false;
        }
        // The assign binds only where nobody else holds the DOS list, which
        // binding changes; until then it is followed as a nonbinding one.
        LockSet locks(*d.exec_);
        u32 semaphores[3];
        const u32 count = dos_list_semaphores(d, LDF_ALL | LDF_ENTRY, semaphores);
        for (u32 i = 0; i < count; ++i) {
            locks.add(semaphores[i]);
        }
        if (!locks.attempt()) {
            return true;
        }
        u32 lock_bptr = 0;
        if (!alloc_assign_lock(d, b, resolved, entry, lock_bptr)) {
            error = (entry.volume == Dos::kVolRam && entry.header_block > 0 &&
                     ram_node_busy(d, entry.header_block - 1, false))
                        ? ERROR_OBJECT_IN_USE
                        : ERROR_NO_FREE_STORE;
            return false;
        }
        char saved_path[Dos::kMaxPath];
        copy_cstr(saved_path, e.path, Dos::kMaxPath);
        e.type = DLT_DIRECTORY;
        e.dir_count = 1;
        e.locks[0] = lock_bptr;
        e.path[0] = '\0';
        if (!build_assign_node(d, b, e)) {
            release_lock(d, lock_bptr);
            e.type = DLT_LATE;
            e.dir_count = 0;
            copy_cstr(e.path, saved_path, Dos::kMaxPath);
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        relink_dos_list(d, b);
        return b.ok();
    }

    static void file_part(void*, Machine& m) {
        Bus b(m);
        const u32 path = m.cpu.d[1];
        if (path == 0) {
            native::set_result(m, 0);
            return;
        }
        u32 last = path;
        for (u32 i = 0; i < kMaxName * 4; ++i) {
            const u32 c = b.r8(path + i);
            if (!b.ok()) {
                return;
            }
            if (c == 0) {
                break;
            }
            if (c == '/' || c == ':') {
                last = path + i + 1;
            }
        }
        native::set_result(m, last);
    }

    static void path_part(void*, Machine& m) {
        Bus b(m);
        const u32 path = m.cpu.d[1];
        if (path == 0) {
            native::set_result(m, 0);
            return;
        }
        u32 last = path;
        for (u32 i = 0; i < kMaxName * 4; ++i) {
            const u32 c = b.r8(path + i);
            if (!b.ok()) {
                return;
            }
            if (c == 0) {
                break;
            }
            if (c == ':') {
                last = path + i + 1;
            } else if (c == '/') {
                last = path + i;
            }
        }
        native::set_result(m, last);
    }

    // The next component of name from oldpos, cut at separator, in a buffer
    // of size bytes: the position after the separator, or -1 with the rest of
    // the name when there is none. The buffer keeps size-1 bytes of the
    // component at most.
    static void split_name(void*, Machine& m) {
        Bus b(m);
        const u32 name = m.cpu.d[1];
        const u8 separator = static_cast<u8>(m.cpu.d[2]);
        const u32 buf = m.cpu.d[3];
        const i32 size = static_cast<i32>(m.cpu.d[5]);
        if (name == 0 || buf == 0 || size <= 0) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        u32 in = m.cpu.d[4];
        u32 out = 0;
        const u32 room = static_cast<u32>(size) - 1;
        u32 c = 0;
        for (;;) {
            c = b.r8(name + in);
            if (!b.ok()) {
                return;
            }
            if (c == 0 || c == separator) {
                break;
            }
            if (out < room) {
                b.w8(buf + out++, c);
            }
            ++in;
        }
        b.w8(buf + out, 0);
        if (!b.ok()) {
            return;
        }
        native::set_result(m, c == separator ? in + 1 : 0xFFFFFFFF);
    }

    static void add_part(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 dirname = m.cpu.d[1];
        const u32 filename = m.cpu.d[2];
        const u32 size = m.cpu.d[3];
        if (dirname == 0 || filename == 0 || size == 0 || (size & 0x80000000) != 0) {
            fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
            return;
        }
        constexpr u32 kAddPartMax = 1024;
        const u32 limit = size < kAddPartMax ? size : kAddPartMax;
        char fn[kAddPartMax];
        u32 fn_len = 0;
        bool has_colon = false;
        for (;;) {
            if (fn_len >= limit) {
                fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
                return;
            }
            const u32 c = b.r8(filename + fn_len);
            if (!b.ok()) {
                return;
            }
            fn[fn_len] = static_cast<char>(c);
            if (c == 0) {
                break;
            }
            if (c == ':') {
                has_colon = true;
            }
            ++fn_len;
        }
        if (has_colon) {
            for (u32 i = 0; i <= fn_len; ++i) {
                b.w8(dirname + i, static_cast<u8>(fn[i]));
            }
            if (b.ok()) {
                native::set_result(m, DOSTRUE);
            }
            return;
        }
        u32 dir_len = 0;
        u32 last_ch = 0;
        for (;;) {
            if (dir_len >= limit) {
                fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
                return;
            }
            const u32 c = b.r8(dirname + dir_len);
            if (!b.ok()) {
                return;
            }
            if (c == 0) {
                break;
            }
            last_ch = c;
            ++dir_len;
        }
        if (fn_len == 0) {
            native::set_result(m, DOSTRUE);
            return;
        }
        const bool need_slash = dir_len > 0 && last_ch != ':' && last_ch != '/';
        const u32 total = dir_len + (need_slash ? 1 : 0) + fn_len;
        if (total + 1 > size) {
            fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
            return;
        }
        u32 at = dir_len;
        if (need_slash) {
            b.w8(dirname + at++, '/');
        }
        for (u32 i = 0; i <= fn_len; ++i) {
            b.w8(dirname + at + i, static_cast<u8>(fn[i]));
        }
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    static void is_file_system(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        if (m.cpu.d[1] == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            native::set_result(m, DOSFALSE);
            return;
        }
        if (is_console(name) || is_con_name(name)) {
            native::set_result(m, DOSFALSE);
            return;
        }
        u32 colon = 0;
        while (name[colon] != '\0' && name[colon] != ':') {
            ++colon;
        }
        if (name[colon] != ':') {
            native::set_result(m, DOSTRUE);
            return;
        }
        if (is_mounted_device(d, name, colon)) {
            native::set_result(m, DOSTRUE);
            return;
        }
        // PROGDIR: is a device for a process whose program has a home
        // directory, unless an assign of that name is what it means.
        const u32 home = b.r32(d.cur().process + pr_HomeDir);
        if (b.ok() && home != 0 && find_assign(d, name, colon) == nullptr &&
            same_name(name, colon, "PROGDIR")) {
            native::set_result(m, DOSTRUE);
            return;
        }
        fail(d, b, ERROR_DEVICE_NOT_MOUNTED, DOSFALSE);
    }

    static bool apply_relative_path(const char* base, const char* rest,
                                    char (&out)[Dos::kMaxPath], u32& error) {
        u32 at = 0;
        for (; base[at] != '\0'; ++at) {
            if (at + 1 >= Dos::kMaxPath) {
                error = ERROR_INVALID_COMPONENT_NAME;
                return false;
            }
            out[at] = base[at];
        }
        // Each '/' that does not end a name goes up one level.
        u32 i = 0;
        while (rest[i] != '\0') {
            if (rest[i] == '/') {
                if (at == 0) {
                    error = ERROR_OBJECT_NOT_FOUND;  // nothing above the root
                    return false;
                }
                while (at > 0 && out[at - 1] != '/') {
                    --at;
                }
                if (at > 0) {
                    --at;  // the separator before the name dropped
                }
                ++i;
                continue;
            }
            u32 length = 0;
            while (rest[i + length] != '\0' && rest[i + length] != '/') {
                if (rest[i + length] == ':') {
                    error = ERROR_INVALID_COMPONENT_NAME;
                    return false;
                }
                ++length;
            }
            if (length > kMaxComponent || at + 1 + length + 1 > Dos::kMaxPath) {
                error = ERROR_INVALID_COMPONENT_NAME;
                return false;
            }
            if (at != 0) {
                out[at++] = '/';
            }
            for (u32 k = 0; k < length; ++k) {
                out[at++] = rest[i + k];
            }
            i += length;
            if (rest[i] == '/') {
                ++i;  // the separator after a name
            }
        }
        out[at] = '\0';
        return true;
    }

    // Turns an AmigaDOS name into a volume and a path from that volume's root,
    // its components separated by '/'. A name with a device starts where the
    // volume, device or assign points; one without starts at the current
    // directory.
    //
    // With fixed, as the built-in files' directories are looked up, nothing
    // changes on the way and the answer is the same for every process: a
    // late assign is followed without being bound, and a name that starts
    // at a current directory, here or in an assign, is not found.
    static bool resolve(Dos& d, Bus& b, const char* name, u8& vol, char (&out)[Dos::kMaxPath],
                        u32& error, u32 depth = 0, u32 process = 0, bool fixed = false) {
        if (!fixed) {
            d.refresh_overlays(b);
        }
        Dos::ProcContext& p = process != 0 ? d.context_for(process) : d.cur();
        if (depth >= kMaxAssignDepth) {
            error = ERROR_TOO_MANY_LEVELS;
            return false;
        }
        u32 colon = 0;
        while (name[colon] != '\0' && name[colon] != ':') {
            ++colon;
        }
        if (fixed && (name[colon] != ':' || colon == 0)) {
            error = ERROR_OBJECT_NOT_FOUND;
            return false;
        }
        // A window is no directory: CON: and RAW: take no locks.
        if (name[colon] == ':' && is_con_name(name)) {
            error = ERROR_ACTION_NOT_KNOWN;
            return false;
        }
        if (name[colon] == ':') {
            const char* rest = name + colon + 1;
            if (colon == 0) {
                const u32 current = b.r32(p.process + pr_CurrentDir);
                if (!b.ok()) {
                    return false;
                }
                vol = d.boot_vol_;
                if (current != 0) {
                    const Dos::LockSlot* slot = find_lock_slot(d, current);
                    if (slot == nullptr) {
                        error = ERROR_INVALID_LOCK;
                        return false;
                    }
                    vol = slot->entry.volume;
                }
                return apply_relative_path("", rest, out, error);
            }
            u8 drive = 0;
            if (drive_of_volume(d, name, colon, drive) || drive_of_device(d, name, colon, drive)) {
                if (!d.drives_[drive].has_disk) {
                    error = no_volume_error(d, drive);
                    return false;
                }
                vol = drive;
                return apply_relative_path("", rest, out, error);
            }
            if (same_name(name, colon, "Ram Disk") || same_name(name, colon, "RAM")) {
                vol = Dos::kVolRam;
                return apply_relative_path("", rest, out, error);
            }
            Dos::AssignEntry* assign = find_assign(d, name, colon);
            if (assign == nullptr && same_name(name, colon, kRomFontsName)) {
                vol = Dos::kVolRomFonts;
                return apply_relative_path("", rest, out, error);
            }
            // PROGDIR: is the directory of the program pr_HomeDir holds.
            if (assign == nullptr && same_name(name, colon, "PROGDIR")) {
                const u32 home = b.r32(p.process + pr_HomeDir);
                if (!b.ok()) {
                    return false;
                }
                if (home == 0) {
                    error = ERROR_DEVICE_NOT_MOUNTED;
                    return false;
                }
                const Dos::LockSlot* slot = find_lock_slot(d, home);
                if (slot == nullptr) {
                    error = ERROR_INVALID_LOCK;
                    return false;
                }
                vol = slot->entry.volume;
                return apply_relative_path(slot->path, rest, out, error);
            }
            if (assign == nullptr) {
                error = ERROR_DEVICE_NOT_MOUNTED;
                return false;
            }
            Dos::AssignEntry& e = *assign;
            if (e.type == DLT_LATE && !fixed &&
                !resolve_late_assign(d, b, e, error, depth + 1, process)) {
                return false;
            }
            if (e.type == DLT_NONBINDING || e.type == DLT_LATE) {
                u8 base_vol = Dos::kVolDf0;
                char base[Dos::kMaxPath];
                if (!resolve(d, b, e.path, base_vol, base, error, depth + 1, process, fixed)) {
                    return false;
                }
                vol = base_vol;
                return apply_relative_path(base, rest, out, error);
            }
            if (e.dir_count == 0) {
                error = ERROR_DEVICE_NOT_MOUNTED;
                return false;
            }
            if (e.dir_count == 1) {
                const Dos::LockSlot* slot = find_lock_slot(d, e.locks[0]);
                if (slot == nullptr) {
                    error = ERROR_INVALID_LOCK;
                    return false;
                }
                vol = slot->entry.volume;
                return apply_relative_path(slot->path, rest, out, error);
            }
            for (u32 i = 0; i < e.dir_count; ++i) {
                const Dos::LockSlot* slot = find_lock_slot(d, e.locks[i]);
                if (slot == nullptr) {
                    continue;
                }
                char cand[Dos::kMaxPath];
                u32 cand_err = 0;
                if (!apply_relative_path(slot->path, rest, cand, cand_err)) {
                    if (cand_err == ERROR_INVALID_COMPONENT_NAME) {
                        error = cand_err;
                        return false;
                    }
                    continue;
                }
                DirEntry tmp{};
                if (fs_find(d, slot->entry.volume, cand, tmp) == 0) {
                    vol = slot->entry.volume;
                    copy_cstr(out, cand, Dos::kMaxPath);
                    return true;
                }
            }
            const Dos::LockSlot* slot0 = find_lock_slot(d, e.locks[0]);
            if (slot0 == nullptr) {
                error = ERROR_INVALID_LOCK;
                return false;
            }
            vol = slot0->entry.volume;
            return apply_relative_path(slot0->path, rest, out, error);
        }
        const u32 current = b.r32(p.process + pr_CurrentDir);
        if (!b.ok()) {
            return false;
        }
        vol = d.boot_vol_;
        const char* base = "";
        if (current != 0) {
            const Dos::LockSlot* slot = find_lock_slot(d, current);
            if (slot == nullptr) {
                error = ERROR_INVALID_LOCK;
                return false;
            }
            vol = slot->entry.volume;
            base = slot->path;
        }
        return apply_relative_path(base, name, out, error);
    }

    // What name stands for, with its entry for a file or drawer; Missing,
    // kept as IoErr, when there is nothing by that name.
    static Dos::TargetKind find_named(Dos& d, const char* name, DirEntry& entry) {
        if (d.m_ == nullptr || name == nullptr) {
            return Dos::TargetKind::Missing;
        }
        Bus b(*d.m_);
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve_public(d, b, name, vol, resolved, error)) {
            return Dos::TargetKind::Missing;
        }
        if (resolved[0] == '\0') {
            return Dos::TargetKind::VolumeRoot;
        }
        const u32 err = fs_find(d, vol, resolved, entry);
        if (err != 0) {
            if (b.ok()) {
                d.set_last_error(err);
            }
            return Dos::TargetKind::Missing;
        }
        return entry.is_dir ? Dos::TargetKind::Dir : Dos::TargetKind::File;
    }

    // Resolves a name for a public call, keeping a failure as IoErr.
    static bool resolve_public(Dos& d, Bus& b, const char* name, u8& vol,
                               char (&out)[Dos::kMaxPath], u32& error) {
        if (resolve(d, b, name, vol, out, error)) {
            return true;
        }
        if (b.ok()) {
            d.set_last_error(error);
        }
        return false;
    }

    // Ends a public call: true for no error, any other is kept as IoErr.
    static bool end_public(Dos& d, u32 error) {
        if (error != 0) {
            d.set_last_error(error);
        }
        return error == 0;
    }


    // Resolves a name and looks it up on the volume.
    static bool locate(Dos& d, Bus& b, const char* name, u8& vol, char (&path)[Dos::kMaxPath],
                       DirEntry& entry, u32& error, u32 process = 0) {
        if (!resolve(d, b, name, vol, path, error, 0, process)) {
            return false;
        }
        const u32 err = fs_find(d, vol, path, entry);
        if (err != 0) {
            error = err;
            return false;
        }
        char canonical[Dos::kMaxPath];
        fs_canonical(d, vol, path, canonical);
        copy_cstr(path, canonical, Dos::kMaxPath);
        return true;
    }

    // The entry of a file that may be read; sets error and IoErr when name
    // is none.
    static bool locate_readable(Dos& d, const char* name, DirEntry& entry, u32& error) {
        Bus b(*d.m_);
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        if (!locate(d, b, name, vol, resolved, entry, error)) {
            if (b.ok()) {
                d.set_last_error(error);
            }
            return false;
        }
        if (entry.is_dir) {
            error = ERROR_OBJECT_WRONG_TYPE;
        } else if (entry.volume == Dos::kVolRam && entry.header_block > 0 &&
                   ram_denies(d, entry.header_block - 1, kFibfRead)) {
            error = ERROR_READ_PROTECTED;
        } else {
            return true;
        }
        d.set_last_error(error);
        return false;
    }

    // --- console and files -------------------------------------------------

    static Dos::FileSlot make_file_slot(Dos::Stream stream, const DirEntry& entry,
                                          const char* path, u32 owner = 0,
                                          bool exclusive = false, u8 console = 0) {
        Dos::FileSlot s{};
        s.stream = stream;
        s.entry = entry;
        s.pos = 0;
        s.has_unget = false;
        s.unget = 0;
        s.has_last = false;
        s.last_char = 0;
        s.owner = owner;
        s.exclusive = exclusive;
        s.console = console;
        copy_cstr(s.path, path, Dos::kMaxPath);
        return s;
    }

    // Gives the slot a new generation, so the BPTRs of its previous contents
    // no longer resolve.
    static void open_slot(Dos& d, u32 slot, const Dos::FileSlot& f) {
        const u8 generation = static_cast<u8>(d.files_[slot].generation + 1);
        d.files_[slot] = f;
        d.files_[slot].generation = generation;
    }

    static void close_slot(Dos& d, u32 slot) {
        const u8 generation = d.files_[slot].generation;
        const u32 con_port = d.files_[slot].stream == Dos::Stream::Con ? d.files_[slot].con_port : 0;
        d.files_[slot] = make_file_slot(Dos::Stream::Closed, DirEntry{}, "");
        d.files_[slot].generation = generation;
        if (con_port != 0 && d.con_ != nullptr) {
            d.con_->close(con_port);
        }
    }

    // The console input of the current process: its argument line, then its
    // pr_CIS console's reader.
    static bool refill_console(Dos& d) {
        Dos::ProcContext& p = d.cur();
        if (p.input_pos < p.input_length) {
            return true;
        }
        const Dos::ConsoleBinding& c = d.consoles_[d.console_for_process(p.process)];
        if (c.read == nullptr) {
            return false;
        }
        u32 n = c.read(c.read_ctx, reinterpret_cast<u8*>(p.input), Dos::kMaxArgs + 1);
        if (n > Dos::kMaxArgs + 1) {
            n = Dos::kMaxArgs + 1;
        }
        p.input_pos = 0;
        p.input_length = n;
        return n > 0;
    }

    static u32 available_bytes(Dos& d, const Dos::FileSlot& f) {
        const u32 buffered = f.has_unget ? 1u : 0u;
        if (f.stream == Dos::Stream::Console) {
            const Dos::ProcContext& p = d.cur();
            const u32 left = p.input_length > p.input_pos ? p.input_length - p.input_pos : 0u;
            return buffered + left;
        }
        if (f.stream == Dos::Stream::Nil) {
            return buffered;
        }
        if (f.stream == Dos::Stream::Con) {
            // What a window has comes as it is typed: a read asks for all.
            return buffered + kConReadable;
        }
        const u32 size = fs_size(d, f.entry);
        const u32 left = f.pos < size ? size - f.pos : 0u;
        return buffered + left;
    }

    // Reads up to length bytes from slot into to, consuming any pushed-back
    // byte first. False with IoErr set on a disk error.
    static bool read_from_slot(Dos& d, Bus& b, u32 slot, u8* to, u32 length, u32& got) {
        got = 0;
        if (length == 0) {
            return true;
        }
        Dos::FileSlot& f = d.files_[slot];
        Dos::ProcContext& p = d.cur();
        if (f.has_unget) {
            to[0] = f.unget;
            f.has_unget = false;
            got = 1;
            if (length == 1) {
                f.last_char = to[0];
                f.has_last = true;
                return true;
            }
        }
        const u32 rem = length - got;
        if (f.stream == Dos::Stream::Console) {
            if (p.input_pos >= p.input_length && got == 0) {
                refill_console(d);
            }
            const u32 left = p.input_length > p.input_pos ? p.input_length - p.input_pos : 0u;
            const u32 n = rem < left ? rem : left;
            for (u32 i = 0; i < n; ++i) {
                to[got + i] = static_cast<u8>(p.input[p.input_pos + i]);
            }
            p.input_pos += n;
            got += n;
        } else if (f.stream == Dos::Stream::Con) {
            if (got == 0) {
                u32 error = 0;
                const i32 n = d.con_ != nullptr ? d.con_->read(f.con_port, to, rem, error) : -1;
                if (n < 0) {
                    set_io_err(d, b, error != 0 ? error : ERROR_OBJECT_NOT_FOUND);
                    return false;
                }
                got = static_cast<u32>(n);
            }
        } else if (f.stream != Dos::Stream::Nil) {
            const u32 size = fs_size(d, f.entry);
            const u32 left = f.pos < size ? size - f.pos : 0u;
            const u32 n = rem < left ? rem : left;
            if (n != 0) {
                u32 n_got = 0;
                const u32 err = fs_read(d, f.entry, f.pos, to + got, n, n_got);
                if (err != 0) {
                    set_io_err(d, b, f.entry.volume == Dos::kVolRam ? err : ERROR_NOT_A_DOS_DISK);
                    return false;
                }
                f.pos += n_got;
                got += n_got;
            }
        }
        if (got != 0) {
            f.last_char = to[got - 1];
            f.has_last = true;
        } else {
            f.has_last = false;
        }
        return true;
    }

    // Open of a CON: or RAW: name: a window of its own, which the handle's
    // fh_Type is the handler port of.
    static void open_con(Dos& d, Bus& b, i64 slot, const char* name) {
        if (d.con_ == nullptr) {
            fail(d, b, ERROR_DEVICE_NOT_MOUNTED, 0);
            return;
        }
        if (slot < 0) {
            no_memory_for(d, b, "file handle");
            return;
        }
        u32 error = 0;
        const u32 port = d.con_->open(name, error);
        if (port == 0) {
            fail(d, b, error, 0);
            return;
        }
        Dos::FileSlot f = make_file_slot(Dos::Stream::Con, DirEntry{}, "", d.cur_owner());
        f.con_port = port;
        open_slot(d, static_cast<u32>(slot), f);
        init_handle(d, b, static_cast<u32>(slot), true);
        set_io_err(d, b, 0);
        native::set_result(b.machine(), handle_bptr(d, static_cast<u32>(slot)));
    }

    // Open("*") of a process whose console is a CON: window: another handle
    // on that window. False, with nothing done, for any other console.
    static bool open_con_console(Dos& d, Bus& b, i64 slot) {
        const u32 port = d.con_ != nullptr ? b.r32(d.cur().process + pr_ConsoleTask) : 0;
        if (!b.ok() || port == 0 || !d.con_->owns(port)) {
            return false;
        }
        if (slot < 0) {
            no_memory_for(d, b, "file handle");
            return true;
        }
        d.con_->attach(port);
        Dos::FileSlot f = make_file_slot(Dos::Stream::Con, DirEntry{}, "", d.cur_owner());
        f.con_port = port;
        open_slot(d, static_cast<u32>(slot), f);
        init_handle(d, b, static_cast<u32>(slot), true);
        native::set_result(b.machine(), handle_bptr(d, static_cast<u32>(slot)));
        return true;
    }

    static void open(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 mode = m.cpu.d[2];
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            native::set_result(m, 0);
            return;
        }
        const i64 slot = free_handle(d);
        if (is_console(name) && open_con_console(d, b, slot)) {
            return;
        }
        if (is_con_name(name)) {
            open_con(d, b, slot, name);
            return;
        }
        if (is_console(name)) {
            if (slot < 0) {
                no_memory_for(d, b, "file handle");
                return;
            }
            open_slot(d, static_cast<u32>(slot),
                      make_file_slot(Dos::Stream::Console, DirEntry{}, "", d.cur_owner(), false,
                                     d.console_for_process(d.cur().process)));
            init_handle(d, b, static_cast<u32>(slot), true);
            native::set_result(m, handle_bptr(d, static_cast<u32>(slot)));
            return;
        }
        if (is_nil(name)) {
            if (slot < 0) {
                no_memory_for(d, b, "file handle");
                return;
            }
            open_slot(d, static_cast<u32>(slot),
                      make_file_slot(Dos::Stream::Nil, DirEntry{}, "", d.cur_owner()));
            init_handle(d, b, static_cast<u32>(slot), false);
            native::set_result(m, handle_bptr(d, static_cast<u32>(slot)));
            return;
        }
        if (mode != MODE_OLDFILE && mode != MODE_NEWFILE && mode != MODE_READWRITE) {
            fail(d, b, ERROR_ACTION_NOT_KNOWN, 0);
            return;
        }
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve(d, b, name, vol, resolved, error)) {
            if (b.ok()) {
                fail(d, b, error, 0);
            }
            return;
        }
        // MODE_NEWFILE makes a file of the directory, which hides the
        // built-in one; the built-in bytes themselves take no write.
        const Dos::OverlayFile* builtin =
            mode == MODE_NEWFILE ? nullptr : overlay_file_for_change(d, vol, resolved);
        if (builtin != nullptr) {
            if (mode != MODE_OLDFILE) {
                fail(d, b, ERROR_WRITE_PROTECTED, 0);
                return;
            }
            if (slot < 0) {
                no_memory_for(d, b, "file handle");
                return;
            }
            char canonical[Dos::kMaxPath];
            fs_canonical(d, vol, resolved, canonical);
            open_slot(d, static_cast<u32>(slot),
                      make_file_slot(Dos::Stream::File, overlay_entry(vol, *builtin), canonical,
                                     d.cur_owner()));
            init_handle(d, b, static_cast<u32>(slot), false);
            native::set_result(m, handle_bptr(d, static_cast<u32>(slot)));
            return;
        }
        if (vol != Dos::kVolRam) {
            open_disk(d, b, slot, vol, resolved, mode);
            return;
        }

        u32 node = RamFs::kNone;
        bool exclusive = false;
        auto create_ram_leaf = [&]() -> bool {
            if (resolved[0] == '\0') {
                fail(d, b, ERROR_OBJECT_WRONG_TYPE, 0);
                return false;
            }
            char parent[Dos::kMaxPath];
            const char* leaf = nullptr;
            split_parent_and_leaf(resolved, parent, leaf);
            u32 parent_node = RamFs::kNone;
            const u32 p_err = d.ram_.find_path(parent, parent_node);
            if (p_err != 0) {
                fail(d, b, p_err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : p_err, 0);
                return false;
            }
            if (!d.ram_.node(parent_node).is_dir) {
                fail(d, b, ERROR_DIR_NOT_FOUND, 0);
                return false;
            }
            if (slot < 0) {
                no_memory_for(d, b, "file handle");
                return false;
            }
            u32 existing = RamFs::kNone;
            if (d.ram_.find(parent_node, leaf, existing) == 0 &&
                ram_denies(d, existing, kFibfWrite)) {
                fail(d, b, ERROR_WRITE_PROTECTED, 0);
                return false;
            }
            const u32 c_err = d.ram_.create_file(parent_node, leaf, node);
            if (c_err != 0) {
                fail(d, b, c_err, 0);
                return false;
            }
            return true;
        };

        if (mode == MODE_NEWFILE) {
            if (!create_ram_leaf()) {
                return;
            }
            exclusive = true;
        } else {
            const u32 err = d.ram_.find_path(resolved, node);
            if (err == 0) {
                if (d.ram_.node(node).is_dir) {
                    fail(d, b, ERROR_OBJECT_WRONG_TYPE, 0);
                    return;
                }
                const u32 needs = mode == MODE_READWRITE ? kFibfWrite : kFibfRead;
                if (ram_denies(d, node, needs)) {
                    fail(d, b, needs == kFibfWrite ? ERROR_WRITE_PROTECTED : ERROR_READ_PROTECTED,
                         0);
                    return;
                }
                if (ram_node_busy(d, node, false)) {
                    fail(d, b, ERROR_OBJECT_IN_USE, 0);
                    return;
                }
                if (slot < 0) {
                    no_memory_for(d, b, "file handle");
                    return;
                }
            } else if (mode == MODE_READWRITE && err == ERROR_OBJECT_NOT_FOUND) {
                if (!create_ram_leaf()) {
                    return;
                }
            } else {
                fail(d, b, err, 0);
                return;
            }
        }
        const DirEntry entry = ram_entry(d, node);
        char canonical[Dos::kMaxPath];
        ram_node_path(d.ram_, node, canonical);
        open_slot(d, static_cast<u32>(slot),
                  make_file_slot(Dos::Stream::File, entry, canonical, d.cur_owner(), exclusive));
        retain_entry(d, entry);
        init_handle(d, b, static_cast<u32>(slot), false);
        native::set_result(m, handle_bptr(d, static_cast<u32>(slot)));
    }

    // Releases the handle; ignore it, and leave the console streams open.
    static void close_handle(Dos& d, u32 bptr) {
        const i64 slot = handle_slot(d, bptr);
        if (slot > static_cast<i64>(kConsoleOut)) {
            const Dos::FileSlot& f = d.files_[slot];
            if (f.written && f.stream == Dos::Stream::File) {
                char path[Dos::kMaxPath];
                copy_cstr(path, f.path, Dos::kMaxPath);
                const u8 vol = f.entry.volume;
                if (writable_disk(d, vol)) {
                    finish_write(d, vol, FsError::Ok);
                }
                release_entry(d, f.entry);
                close_slot(d, static_cast<u32>(slot));
                notify_changed(d, vol, path);
                if (d.file_closed_ != nullptr) {
                    d.file_closed_(d.file_closed_ctx_, path);
                }
                return;
            }
            release_entry(d, f.entry);
            close_slot(d, static_cast<u32>(slot));
        }
    }

    // True when a request on request hears about a change at changed: the
    // same path, or a directory directly holding it.
    static bool notify_path_matches(const char* request, const char* changed) {
        u32 at = 0;
        for (; request[at] != '\0' && changed[at] != '\0'; ++at) {
            if (upper(request[at]) != upper(changed[at])) {
                return false;
            }
        }
        if (request[at] == '\0' && changed[at] == '\0') {
            return true;
        }
        if (request[at] != '\0') {
            return false;
        }
        if (at != 0) {
            if (changed[at] != '/') {
                return false;
            }
            ++at;
        }
        if (changed[at] == '\0') {
            return false;
        }
        for (; changed[at] != '\0'; ++at) {
            if (changed[at] == '/') {
                return false;
            }
        }
        return true;
    }

    // Sends the notification a request asks for.
    static void send_notification(Dos& d, Dos::NotifySlot& slot) {
        Bus b(*d.m_);
        const u32 request = slot.request;
        const u32 flags = b.r32(request + nr_Flags);
        if (!b.ok()) {
            return;
        }
        if ((flags & NRF_SEND_MESSAGE) != 0) {
            const u32 count = b.r32(request + nr_MsgCount);
            const u32 port = b.r32(request + nr_Port);
            if (!b.ok() || port == 0) {
                return;
            }
            if ((flags & NRF_WAIT_REPLY) != 0 && count > 0) {
                return;
            }
            const u32 message =
                d.exec_->alloc_mem(NotifyMessage_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
            if (message == 0) {
                return;
            }
            b.w8(message + LN_TYPE, NT_MESSAGE);
            b.w16(message + mn_Length, NotifyMessage_SIZEOF);
            b.w32(message + mn_ReplyPort, d.notify_reply_port_);
            b.w32(message + nm_Class, NOTIFY_CLASS);
            b.w16(message + nm_Code, NOTIFY_CODE);
            b.w32(message + nm_NReq, request);
            if (!b.ok() || !d.exec_->post_message(port, message)) {
                d.exec_->free_mem(message, NotifyMessage_SIZEOF);
                return;
            }
            b.w32(request + nr_MsgCount, count + 1);
            return;
        }
        if ((flags & NRF_SEND_SIGNAL) != 0) {
            const u32 task = b.r32(request + nr_Task);
            const u32 bit = b.r8(request + nr_SignalNum);
            if (b.ok() && bit < 32) {
                d.exec_->signal_task(task, 1u << bit);
            }
        }
    }

    // Tells every request that watches the changed path.
    static void notify_changed(Dos& d, u8 vol, const char* path) {
        for (Dos::NotifySlot& slot : d.notifies_) {
            if (slot.vol == vol && notify_path_matches(slot.path, path)) {
                send_notification(d, slot);
            }
        }
    }

    // The reply port's handler: a sent message came back, so the request may
    // send another if it waits for replies.
    // What exec must not free with an ended program: a NotifyRequest dos
    // still watches for, and the port it sends to.
    static void keep_notify_requests(void* ctx) {
        Dos& d = of(ctx);
        for (const Dos::NotifySlot& slot : d.notifies_) {
            d.exec_->keep_block_at(slot.request);
            u32 port = 0;
            if (d.m_->mem.read32(slot.request + nr_Port, port) && port != 0) {
                d.exec_->keep_block_at(port);
            }
        }
    }

    static void notify_reply(void* ctx, u32 message) {
        Dos& d = of(ctx);
        if (d.m_ == nullptr) {
            return;
        }
        Bus b(*d.m_);
        const u32 request = b.r32(message + nm_NReq);
        if (!b.ok()) {
            return;
        }
        for (Dos::NotifySlot& slot : d.notifies_) {
            if (slot.request == request) {
                const u32 count = b.r32(request + nr_MsgCount);
                if (b.ok() && count > 0) {
                    b.w32(request + nr_MsgCount, count - 1);
                }
                break;
            }
        }
        d.exec_->free_mem(message, NotifyMessage_SIZEOF);
    }

    // StartNotify(request D1): remembers the request for the path it names
    // and sends the notification it asks for when that path changes.
    static void start_notify(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 request = native::guest_address(m, m.cpu.d[1]);
        if (request == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        const u32 name = b.r32(request + nr_Name);
        if (!b.ok()) {
            return;
        }
        char path[kMaxName];
        if (name == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        if (!read_name(d, b, name, path)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve(d, b, path, vol, resolved, error)) {
            if (b.ok()) {
                fail(d, b, error, DOSFALSE);
            }
            return;
        }
        Dos::NotifySlot* slot = d.notifies_.add();
        if (slot == nullptr) {
            fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
            return;
        }
        char full[Dos::kMaxPath + 32];
        if (!format_volume_path(volume_name(d, vol), resolved, full, sizeof full)) {
            d.notifies_.remove(slot);
            fail(d, b, ERROR_INVALID_COMPONENT_NAME, DOSFALSE);
            return;
        }
        const u32 bytes = length_of(full) + 1;
        const u32 full_name = d.exec_->alloc_mem(bytes, MEMF_PUBLIC);
        if (full_name == 0) {
            d.notifies_.remove(slot);
            fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
            return;
        }
        for (u32 i = 0; i < bytes; ++i) {
            b.w8(full_name + i, static_cast<u8>(full[i]));
        }
        slot->request = request;
        slot->vol = vol;
        slot->full_name_bytes = bytes;
        copy_cstr(slot->path, resolved, Dos::kMaxPath);
        b.w32(request + nr_FullName, full_name);
        b.w32(request + nr_MsgCount, 0);
        if (!b.ok()) {
            d.exec_->free_mem(full_name, bytes);
            d.notifies_.remove(slot);
            return;
        }
        if ((b.r32(request + nr_Flags) & NRF_NOTIFY_INITIAL) != 0) {
            send_notification(d, *slot);
        }
        native::set_result(m, DOSTRUE);
    }

    // EndNotify(request D1): forgets the request. Messages already sent are
    // freed when they come back.
    static void end_notify(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 request = native::guest_address(m, m.cpu.d[1]);
        Dos::NotifySlot* slot = d.notifies_.find_if(
            [request](const Dos::NotifySlot& s) { return s.request == request; });
        if (slot == nullptr) {
            return;
        }
        const u32 full_name = b.r32(request + nr_FullName);
        if (b.ok() && full_name != 0) {
            d.exec_->free_mem(full_name, slot->full_name_bytes);
        }
        b.w32(request + nr_FullName, 0);
        d.notifies_.remove(slot);
    }

    // Close(0) does nothing; the console streams stay open whatever is
    // closed.
    static void close(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        const u32 fh = m.cpu.d[1];
        if (fh == 0) {
            native::set_result(m, DOSTRUE);
            return;
        }
        if (handle_slot(d, fh) < 0) {
            LogLine().text("dos: Close of a bad file handle ").hex(fh).send();
            native::set_result(m, DOSFALSE);
            return;
        }
        close_handle(d, fh);
        native::set_result(m, DOSTRUE);
    }

    // The checks of Read and the bytes it can return: the handle must be
    // open and length not negative.
    static bool read_setup(Dos& d, Bus& b, u32 fh, u32 length, u32& slot, u32& n, u32& error) {
        n = 0;
        const i64 found = handle_slot(d, fh);
        if (found < 0) {
            log_bad_handle("Read from", fh);
            error = ERROR_INVALID_LOCK;
        } else if ((length & 0x80000000) != 0) {
            error = ERROR_BAD_NUMBER;
        } else {
            slot = static_cast<u32>(found);
            if (length != 0 && d.files_[slot].stream == Dos::Stream::Console &&
                available_bytes(d, d.files_[slot]) == 0) {
                refill_console(d);
            }
            const u32 avail = available_bytes(d, d.files_[slot]);
            n = length < avail ? length : avail;
            if (n == 0) {
                d.files_[slot].has_last = false;
            }
            return true;
        }
        set_io_err(d, b, error);
        return false;
    }

    // Overlay loaders read code over code and jump to it without a cache
    // clear.
    static void wrote_guest(Machine& m, u32 address, u32 bytes) {
        if (m.jit != nullptr) {
            m.jit->memory_written(address, bytes);
        }
    }

    static void read(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        u32 slot = 0;
        u32 n = 0;
        u32 error = 0;
        if (!read_setup(d, b, m.cpu.d[1], m.cpu.d[3], slot, n, error)) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        if (n == 0) {
            native::set_result(m, 0);
            return;
        }
        u8* to = b.bytes_at(m.cpu.d[2], n);
        if (to == nullptr) {
            return;
        }
        u32 got = 0;
        const bool ok = read_from_slot(d, b, slot, to, n, got);
        wrote_guest(m, m.cpu.d[2], ok ? got : n);
        native::set_result(m, ok ? got : 0xFFFFFFFF);
    }

    static void write_to_fh(Dos& d, Bus& b, u32 fh, u32 buffer, u32 length, const char* what) {
        const i64 slot = handle_slot(d, fh);
        if (slot < 0) {
            log_bad_handle(what, fh);
            fail(d, b, ERROR_INVALID_LOCK, 0xFFFFFFFF);
            return;
        }
        if ((length & 0x80000000) != 0) {
            fail(d, b, ERROR_BAD_NUMBER, 0xFFFFFFFF);
            return;
        }
        const u8* from = length != 0 ? b.bytes_at(buffer, length) : nullptr;
        if (length != 0 && from == nullptr) {
            return;
        }
        const bool ok = write_slot(d, b, static_cast<u32>(slot), from, length);
        native::set_result(b.machine(), ok ? length : 0xFFFFFFFF);
    }

    static void write(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        write_to_fh(d, b, m.cpu.d[1], m.cpu.d[2], m.cpu.d[3], "Write to");
    }

    static void write_chars(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = b.r32(d.cur().process + pr_COS);
        if (b.ok()) {
            write_to_fh(d, b, fh, m.cpu.d[1], m.cpu.d[2], "WriteChars to");
        }
    }

    // Seek returns the old position; a position outside the file is an
    // error that leaves it where it was.
    static bool seek_setup(Dos& d, Bus& b, u32 fh, i32 offset, u32 mode, u32& old, u32& error) {
        old = 0;
        const i64 slot = handle_slot(d, fh);
        if (slot < 0) {
            log_bad_handle("Seek on", fh);
            error = ERROR_INVALID_LOCK;
        } else {
            Dos::FileSlot& f = d.files_[slot];
            if (f.stream == Dos::Stream::Console || f.stream == Dos::Stream::Con) {
                error = ERROR_ACTION_NOT_KNOWN;
            } else {
                const u32 size = fs_size(d, f.entry);
                i64 from = 0;
                if (mode == OFFSET_BEGINNING) {
                    from = 0;
                } else if (mode == OFFSET_CURRENT) {
                    from = f.pos;
                } else if (mode == OFFSET_END) {
                    from = size;
                } else {
                    error = ERROR_SEEK_ERROR;
                    set_io_err(d, b, error);
                    return false;
                }
                const i64 to = from + offset;
                if (to < 0 || to > static_cast<i64>(size)) {
                    error = ERROR_SEEK_ERROR;
                    set_io_err(d, b, error);
                    return false;
                }
                old = f.pos;
                f.pos = static_cast<u32>(to);
                f.has_unget = false;
                f.has_last = false;
                return true;
            }
        }
        set_io_err(d, b, error);
        return false;
    }

    static void seek(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        u32 old = 0;
        u32 error = 0;
        if (!seek_setup(d, b, m.cpu.d[1], static_cast<i32>(m.cpu.d[2]), m.cpu.d[3], old,
                        error)) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        native::set_result(m, old);
    }

    static void set_file_size(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = m.cpu.d[1];
        const i64 slot = handle_slot(d, fh);
        if (slot < 0) {
            log_bad_handle("SetFileSize on", fh);
            fail(d, b, ERROR_INVALID_LOCK, 0xFFFFFFFF);
            return;
        }
        Dos::FileSlot& f = d.files_[slot];
        if (f.stream == Dos::Stream::Console || f.stream == Dos::Stream::Con) {
            fail(d, b, ERROR_ACTION_NOT_KNOWN, 0xFFFFFFFF);
            return;
        }
        if (overlay_file_of(d, f.entry) != nullptr) {
            fail(d, b, ERROR_WRITE_PROTECTED, 0xFFFFFFFF);
            return;
        }
        if (!writable(d, f.entry.volume)) {
            fail(d, b, ERROR_DISK_WRITE_PROTECTED, 0xFFFFFFFF);
            return;
        }
        if (f.entry.header_block == 0) {
            fail(d, b, ERROR_OBJECT_NOT_FOUND, 0xFFFFFFFF);
            return;
        }
        const u32 node = f.entry.header_block - 1;
        const u32 cur_size = fs_size(d, f.entry);
        const u32 mode = m.cpu.d[3];
        i64 from = 0;
        if (mode == OFFSET_BEGINNING) {
            from = 0;
        } else if (mode == OFFSET_CURRENT) {
            from = f.pos;
        } else if (mode == OFFSET_END) {
            from = cur_size;
        } else {
            fail(d, b, ERROR_SEEK_ERROR, 0xFFFFFFFF);
            return;
        }
        const i64 new_size = from + static_cast<i64>(static_cast<__INT32_TYPE__>(m.cpu.d[2]));
        if (new_size < 0 || new_size > 0xFFFFFFFFll) {
            fail(d, b, ERROR_SEEK_ERROR, 0xFFFFFFFF);
            return;
        }
        const u32 target = static_cast<u32>(new_size);
        u32 err = 0;
        if (f.entry.volume != Dos::kVolRam) {
            err = disk_denies(d, f.entry, kFibfWrite)
                      ? ERROR_WRITE_PROTECTED
                      : finish_write(d, f.entry.volume,
                                     adf_set_size(d.drives_[f.entry.volume].volume,
                                                  f.entry.header_block, target, amiga_now(d)));
        } else if (ram_denies(d, node, kFibfWrite)) {
            fail(d, b, ERROR_WRITE_PROTECTED, 0xFFFFFFFF);
            return;
        } else {
            err = d.ram_.set_size(node, target);
        }
        if (err != 0) {
            fail(d, b, err, 0xFFFFFFFF);
            return;
        }
        f.entry.size = target;
        if (f.pos > target) {
            f.pos = target;
            f.has_unget = false;
            f.has_last = false;
        }
        native::set_result(m, target);
    }

    static void input(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = b.r32(d.cur().process + pr_CIS);
        native::set_result(m, fh);
    }

    static void output(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = b.r32(d.cur().process + pr_COS);
        native::set_result(m, fh);
    }

    static void select(Machine& m, Dos& d, u32 field) {
        Bus b(m);
        Dos::ProcContext& p = d.cur();
        const u32 old = b.r32(p.process + field);
        b.w32(p.process + field, m.cpu.d[1]);
        native::set_result(m, old);
    }

    static void select_input(void* ctx, Machine& m) { select(m, of(ctx), pr_CIS); }
    static void select_output(void* ctx, Machine& m) { select(m, of(ctx), pr_COS); }

    // The slot of the handle in D1 for an output call, or -1 with IoErr set
    // and the bad handle logged.
    static i64 output_slot(Dos& d, Bus& b, u32 fh, const char* what) {
        const i64 slot = handle_slot(d, fh);
        if (slot < 0) {
            log_bad_handle(what, fh);
            set_io_err(d, b, ERROR_INVALID_LOCK);
        }
        return slot;
    }

    // PutStr returns 0 or the IoErr code.
    static void put_str(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = b.r32(d.cur().process + pr_COS);
        if (!b.ok()) {
            return;
        }
        const i64 slot = output_slot(d, b, fh, "PutStr to");
        if (slot < 0) {
            native::set_result(m, ERROR_INVALID_LOCK);
            return;
        }
        Sink out(d, b, static_cast<u32>(slot));
        const bool ok = put_guest_string(b, out, m.cpu.d[1]) && out.flush();
        if (b.ok()) {
            native::set_result(m, ok ? 0 : b.r32(d.cur().process + pr_Result2));
        }
    }

    static void fput_c(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const i64 slot = output_slot(d, b, m.cpu.d[1], "FPutC to");
        const u8 c = static_cast<u8>(m.cpu.d[2]);
        if (slot < 0 || !write_slot(d, b, static_cast<u32>(slot), &c, 1)) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        native::set_result(m, c);
    }

    static void fputs(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const i64 slot = output_slot(d, b, m.cpu.d[1], "FPuts to");
        if (slot < 0) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        Sink out(d, b, static_cast<u32>(slot));
        const bool ok = put_guest_string(b, out, m.cpu.d[2]) && out.flush();
        native::set_result(m, ok ? 0 : 0xFFFFFFFF);
    }

    // Formats as RawDoFmt does and returns the count of bytes written, -1
    // if the stream failed.
    static void printf_to(Machine& m, Dos& d, u32 fh, u32 format, u32 args, const char* what) {
        Bus b(m);
        const i64 slot = output_slot(d, b, fh, what);
        if (slot < 0) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        Sink out(d, b, static_cast<u32>(slot));
        u32 data = args;
        const bool ok = native::raw_format(b, format, data, out);
        out.flush();
        if (!b.ok()) {
            return;
        }
        native::set_result(m, ok && !out.failed ? out.total : 0xFFFFFFFF);
    }

    static void vfprintf(void* ctx, Machine& m) {
        printf_to(m, of(ctx), m.cpu.d[1], m.cpu.d[2], m.cpu.d[3], "VFPrintf to");
    }

    static void vprintf(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = b.r32(d.cur().process + pr_COS);
        if (b.ok()) {
            printf_to(m, d, fh, m.cpu.d[1], m.cpu.d[2], "VPrintf to");
        }
    }

    static void flush(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        if (handle_slot(d, m.cpu.d[1]) < 0) {
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            return;
        }
        native::set_result(m, DOSTRUE);
    }

    // The console takes raw and cooked mode alike; a file has no mode.
    static void set_mode(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const i64 slot = output_slot(d, b, m.cpu.d[1], "SetMode on");
        if (slot < 0) {
            native::set_result(m, DOSFALSE);
        } else if (d.files_[slot].stream == Dos::Stream::Con) {
            d.con_->set_mode(d.files_[slot].con_port, m.cpu.d[2] != 0);
            native::set_result(m, DOSTRUE);
        } else if (d.files_[slot].stream != Dos::Stream::Console) {
            fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
        } else {
            native::set_result(m, DOSTRUE);
        }
    }

    static void fget_c(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = m.cpu.d[1];
        const i64 slot = handle_slot(d, fh);
        if (slot < 0) {
            log_bad_handle("FGetC from", fh);
            fail(d, b, ERROR_INVALID_LOCK, 0xFFFFFFFF);
            return;
        }
        u8 c = 0;
        u32 got = 0;
        if (!read_from_slot(d, b, static_cast<u32>(slot), &c, 1, got)) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        if (got == 0) {
            set_io_err(d, b, 0);
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        native::set_result(m, c);
    }

    static void unget_c(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = m.cpu.d[1];
        const u32 ch = m.cpu.d[2];
        const i64 slot = handle_slot(d, fh);
        if (slot < 0) {
            log_bad_handle("UnGetC on", fh);
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            return;
        }
        Dos::FileSlot& f = d.files_[slot];
        if (f.has_unget) {
            native::set_result(m, DOSFALSE);
            return;
        }
        if (ch == 0xFFFFFFFF) {
            if (!f.has_last) {
                native::set_result(m, DOSFALSE);
                return;
            }
            f.unget = f.last_char;
        } else {
            f.unget = static_cast<u8>(ch);
        }
        f.has_unget = true;
        f.has_last = false;
        native::set_result(m, DOSTRUE);
    }

    static void fgets(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = m.cpu.d[1];
        const u32 buf = m.cpu.d[2];
        const u32 len = m.cpu.d[3];
        const i64 slot = handle_slot(d, fh);
        if (slot < 0) {
            log_bad_handle("FGets from", fh);
            fail(d, b, ERROR_INVALID_LOCK, 0);
            return;
        }
        if (buf == 0 || len == 0 || (len & 0x80000000) != 0) {
            fail(d, b, ERROR_BAD_NUMBER, 0);
            return;
        }
        u32 i = 0;
        while (i < len - 1) {
            u8 c = 0;
            u32 got = 0;
            if (!read_from_slot(d, b, static_cast<u32>(slot), &c, 1, got)) {
                native::set_result(m, 0);
                return;
            }
            if (got == 0) {
                if (i == 0) {
                    set_io_err(d, b, 0);
                    native::set_result(m, 0);
                    return;
                }
                break;
            }
            b.w8(buf + i, c);
            if (!b.ok()) {
                return;
            }
            ++i;
            if (c == '\n') {
                break;
            }
        }
        b.w8(buf + i, 0);
        if (b.ok()) {
            wrote_guest(m, buf, i + 1);
            native::set_result(m, buf);
        }
    }

    static void fread(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = m.cpu.d[1];
        const u32 buf = m.cpu.d[2];
        const u32 blocklen = m.cpu.d[3];
        const u32 blocks = m.cpu.d[4];
        const i64 slot = handle_slot(d, fh);
        if (slot < 0) {
            log_bad_handle("FRead from", fh);
            fail(d, b, ERROR_INVALID_LOCK, 0);
            return;
        }
        if ((blocklen & 0x80000000) != 0 || (blocks & 0x80000000) != 0) {
            fail(d, b, ERROR_BAD_NUMBER, 0);
            return;
        }
        if (blocklen == 0 || blocks == 0) {
            native::set_result(m, 0);
            return;
        }
        if (d.files_[slot].stream == Dos::Stream::Console &&
            available_bytes(d, d.files_[slot]) == 0) {
            refill_console(d);
        }
        const u64 want = static_cast<u64>(blocklen) * blocks;
        const u32 avail = available_bytes(d, d.files_[slot]);
        const u32 n = want < avail ? static_cast<u32>(want) : avail;
        if (n == 0) {
            d.files_[slot].has_last = false;
            set_io_err(d, b, 0);
            native::set_result(m, 0);
            return;
        }
        u8* to = b.bytes_at(buf, n);
        if (to == nullptr) {
            return;
        }
        u32 got = 0;
        const bool ok = read_from_slot(d, b, static_cast<u32>(slot), to, n, got);
        wrote_guest(m, buf, ok ? got : n);
        native::set_result(m, ok ? got / blocklen : 0);
    }

    static void fwrite(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = m.cpu.d[1];
        const u32 buf = m.cpu.d[2];
        const u32 blocklen = m.cpu.d[3];
        const u32 blocks = m.cpu.d[4];
        const i64 slot = handle_slot(d, fh);
        if (slot < 0) {
            log_bad_handle("FWrite to", fh);
            fail(d, b, ERROR_INVALID_LOCK, 0);
            return;
        }
        if ((blocklen & 0x80000000) != 0 || (blocks & 0x80000000) != 0) {
            fail(d, b, ERROR_BAD_NUMBER, 0);
            return;
        }
        if (blocklen == 0 || blocks == 0) {
            native::set_result(m, 0);
            return;
        }
        const u64 total = static_cast<u64>(blocklen) * blocks;
        const u32 bytes = total > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<u32>(total);
        const u8* from = b.bytes_at(buf, bytes);
        if (from == nullptr) {
            return;
        }
        const bool ok = write_slot(d, b, static_cast<u32>(slot), from, bytes);
        native::set_result(m, ok ? blocks : 0);
    }

    // BCPL-style formatting (%S, %T, %N, %I, %U, %X, %O, %C, %$, %%) from
    // an array of 32-bit values.
    static void vfwritef(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const i64 slot = output_slot(d, b, m.cpu.d[1], "VFWritef to");
        if (slot < 0) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        u32 fmt = m.cpu.d[2];
        u32 argv = m.cpu.d[3];
        Sink sink(d, b, static_cast<u32>(slot));
        native::format_detail::Capped<Sink> out{sink, native::format_detail::kMaxOutput};
        for (;;) {
            u32 c = b.r8(fmt++);
            if (!b.ok()) {
                sink.flush();
                return;
            }
            if (c == 0) {
                break;
            }
            if (c != '%') {
                if (!out.put(c)) {
                    sink.flush();
                    native::set_result(m, 0xFFFFFFFF);
                    return;
                }
                continue;
            }
            u32 width = 0;
            c = b.r8(fmt++);
            while (c >= '0' && c <= '9' && b.ok()) {
                if (width < native::format_detail::kMaxWidth) {
                    width = width * 10 + (c - '0');
                }
                c = b.r8(fmt++);
            }
            if (!b.ok()) {
                sink.flush();
                return;
            }
            bool ok = true;
            const char uc = upper(static_cast<char>(c));
            if (uc == '\0') {
                --fmt;
            } else if (uc == '%') {
                ok = out.put('%');
            } else if (uc == '$') {
                argv += 4;
            } else if (uc == 'C') {
                const u32 v = b.r32(argv);
                argv += 4;
                if (!b.ok()) {
                    sink.flush();
                    return;
                }
                const u32 pad = width > 1 ? width - 1 : 0;
                ok = out.put(v & 0xFF) && native::format_detail::repeat(out, ' ', pad);
            } else if (uc == 'S' || uc == 'T') {
                const u32 ptr = b.r32(argv);
                argv += 4;
                if (!b.ok()) {
                    sink.flush();
                    return;
                }
                u32 len = 0;
                if (ptr != 0) {
                    for (;; ++len) {
                        const u32 ch = b.r8(ptr + len);
                        if (!b.ok()) {
                            sink.flush();
                            return;
                        }
                        if (ch == 0) {
                            break;
                        }
                        if (!out.put(ch)) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (ok && width > len) {
                    ok = native::format_detail::repeat(out, ' ', width - len);
                }
            } else if (uc == 'N' || uc == 'I' || uc == 'U' || uc == 'X') {
                u32 v = b.r32(argv);
                argv += 4;
                if (!b.ok()) {
                    sink.flush();
                    return;
                }
                bool negative = false;
                if ((uc == 'N' || uc == 'I') && (v & 0x80000000) != 0) {
                    negative = true;
                    v = 0u - v;
                }
                char digits[12];
                format_u64(digits, sizeof digits, v, uc == 'X' ? 16 : 10);
                if (uc == 'X') {
                    for (char* p = digits; *p != '\0'; ++p) {
                        *p = *p >= 'a' && *p <= 'f' ? static_cast<char>(*p - 'a' + 'A') : *p;
                    }
                }
                const native::format_detail::Field f{width, false, uc == 'X'};
                ok = native::format_detail::put_number(out, f, negative, digits);
            } else if (uc == 'O') {
                u32 v = b.r32(argv);
                argv += 4;
                if (!b.ok()) {
                    sink.flush();
                    return;
                }
                char buf[12];
                u32 n = 0;
                do {
                    buf[n++] = static_cast<char>('0' + (v & 7));
                    v >>= 3;
                } while (v != 0);
                char digits[12];
                for (u32 i = 0; i < n; ++i) {
                    digits[i] = buf[n - 1 - i];
                }
                digits[n] = '\0';
                const native::format_detail::Field f{width, false, false};
                ok = native::format_detail::put_number(out, f, false, digits);
            } else {
                ok = out.put(c);
            }
            if (!ok) {
                sink.flush();
                native::set_result(m, 0xFFFFFFFF);
                return;
            }
        }
        sink.flush();
        if (b.ok()) {
            native::set_result(m, sink.failed ? 0xFFFFFFFF : sink.total);
        }
    }

    static void is_interactive(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const i64 slot = handle_slot(d, m.cpu.d[1]);
        if (slot < 0) {
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            return;
        }
        const Dos::Stream stream = d.files_[slot].stream;
        native::set_result(m, stream == Dos::Stream::Console || stream == Dos::Stream::Con
                                  ? DOSTRUE
                                  : DOSFALSE);
    }

    static void set_vbuf(void*, Machine& m) { native::set_result(m, 0); }

    // --- errors ------------------------------------------------------------

    static void io_err(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 code = b.r32(d.cur().process + pr_Result2);
        native::set_result(m, code);
    }

    static void set_io_err_lvo(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 old = b.r32(d.cur().process + pr_Result2);
        set_io_err(d, b, m.cpu.d[1]);
        native::set_result(m, old);
    }

    // "header: message", or the message alone, cut to capacity - 1
    // characters, into text. Returns its length; false in ok if the header
    // faulted.
    static u32 fault_text(Bus& b, u32 code, u32 header, char (&text)[kFaultText]) {
        u32 n = 0;
        auto add = [&](char c) {
            if (n + 1 < kFaultText) {
                text[n++] = c;
            }
        };
        if (header != 0) {
            for (u32 i = 0; n + 1 < kFaultText; ++i) {
                const u32 c = b.r8(header + i);
                if (!b.ok() || c == 0) {
                    break;
                }
                add(static_cast<char>(c));
            }
            add(':');
            add(' ');
        }
        n += copy_fault_message(code, text + n, kFaultText - n);
        text[n] = '\0';
        return n;
    }

    // Fault(code, header, buffer, length) puts at most length - 1
    // characters and a NUL into the buffer and returns their count; code 0
    // gives an empty string.
    static void fault(void*, Machine& m) {
        Bus b(m);
        const u32 code = m.cpu.d[1];
        const u32 header = m.cpu.d[2];
        const u32 buffer = m.cpu.d[3];
        const u32 length = m.cpu.d[4];
        if (length == 0 || (length & 0x80000000) != 0) {
            native::set_result(m, 0);
            return;
        }
        char text[kFaultText];
        u32 n = 0;
        if (code != 0) {
            n = fault_text(b, code, header, text);
        }
        if (!b.ok()) {
            return;
        }
        n = n < length - 1 ? n : length - 1;
        for (u32 i = 0; i < n; ++i) {
            b.w8(buffer + i, static_cast<u8>(text[i]));
        }
        b.w8(buffer + n, 0);
        native::set_result(m, n);
    }

    // PrintFault prints to Output() and sets IoErr to the code; code 0
    // prints nothing.
    static void print_fault(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 code = m.cpu.d[1];
        bool ok = true;
        if (code != 0) {
            char text[kFaultText];
            fault_text(b, code, m.cpu.d[2], text);
            const u32 fh = b.r32(d.cur().process + pr_COS);
            if (!b.ok()) {
                return;
            }
            const i64 slot = output_slot(d, b, fh, "PrintFault to");
            if (slot < 0) {
                ok = false;
            } else {
                Sink out(d, b, static_cast<u32>(slot));
                ok = out.text(text) && out.put('\n') && out.flush();
            }
        }
        set_io_err(d, b, code);
        native::set_result(m, ok ? DOSTRUE : DOSFALSE);
    }

    static void error_report(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 code = m.cpu.d[1];
        if (code != 0) {
            char text[kFaultText];
            fault_text(b, code, 0, text);
            const u32 fh = b.r32(d.cur().process + pr_COS);
            if (!b.ok()) {
                return;
            }
            const i64 slot = handle_slot(d, fh);
            const u32 out_slot = slot >= 0 && (d.files_[slot].stream == Dos::Stream::Console ||
                                               d.files_[slot].stream == Dos::Stream::Con)
                                     ? static_cast<u32>(slot)
                                     : kConsoleOut;
            Sink out(d, b, out_slot);
            out.text(text);
            out.put('\n');
            out.flush();
        }
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    // --- variables -------------------------------------------------------------

    // The name of a variable, in D1, into name. False if it is null or too
    // long (IoErr and D0 are then set to code and result) or if reading it
    // faulted.
    static bool var_name(Dos& d, Bus& b, char (&name)[kMaxName], u32 result) {
        const u32 at = b.machine().cpu.d[1];
        if (at == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, result);
            return false;
        }
        if (!b.string(at, name, kMaxName)) {
            if (b.ok()) {
                fail(d, b, ERROR_INVALID_COMPONENT_NAME, result);
            }
            return false;
        }
        return true;
    }

    // The local variable of the type with the name, compared without regard
    // to case; 0 if there is none. A node marked LVF_IGNORE has another
    // type, so it never matches.
    static u32 find_var(Dos& d, Bus& b, const char* name, u32 type) {
        u32 node = b.r32(d.cur().process + pr_LocalVars + LH_HEAD);
        for (u32 n = 0; n < kMaxVars; ++n) {
            const u32 succ = b.r32(node + LN_SUCC);
            if (!b.ok() || succ == 0) {
                return 0;
            }
            if (b.r8(node + LN_TYPE) == type) {
                char other[kMaxName];
                if (b.string(b.r32(node + LN_NAME), other, kMaxName) &&
                    same_name(other, length_of(other), name)) {
                    return node;
                }
                if (!b.ok()) {
                    return 0;
                }
            }
            node = succ;
        }
        LogLine().text("dos: the local variable list has no end").send();
        return 0;
    }

    // Frees what a variable's value takes.
    static void free_value(Dos& d, Bus& b, u32 node) {
        const u32 value = b.r32(node + lv_Value);
        const u32 length = b.r32(node + lv_Len);
        if (b.ok() && value != 0) {
            d.exec_->free_mem(value, length);
        }
    }

    // Takes a variable off the list and frees it: the node, with its name
    // after it, and the value.
    static void delete_var(Dos& d, Bus& b, u32 node) {
        char name[kMaxName];
        if (!b.string(node + LocalVar_SIZEOF, name, kMaxName)) {
            return;
        }
        remove(b, node);
        free_value(d, b, node);
        if (b.ok()) {
            d.exec_->free_mem(node, LocalVar_SIZEOF + length_of(name) + 1);
        }
    }

    // The variable's file in a directory of variables, ENV: or ENVARC:.
    static constexpr char kEnvArea[] = "ENV:";
    static constexpr char kEnvArchive[] = "ENVARC:";

    static bool resolve_env(Dos& d, Bus& b, const char* name, u8& vol,
                            char (&resolved)[Dos::kMaxPath], u32& error,
                            const char* area = kEnvArea) {
        char env_path[kMaxName + sizeof kEnvArchive];
        copy_cstr(env_path, area, sizeof env_path);
        const u32 area_length = length_of(env_path);
        copy_cstr(env_path + area_length, name, sizeof env_path - area_length);
        return resolve(d, b, env_path, vol, resolved, error);
    }

    static bool write_env_var(Dos& d, Bus& b, const char* name, const u8* from, u32 size,
                              const char* area = kEnvArea) {
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve_env(d, b, name, vol, resolved, error, area)) {
            if (b.ok()) {
                set_io_err(d, b, error);
            }
            return false;
        }
        if (vol != Dos::kVolRam) {
            const u32 disk_err = write_disk_file(d, vol, resolved, from, size);
            if (disk_err != 0) {
                set_io_err(d, b, disk_err);
                return false;
            }
            return b.ok();
        }
        if (resolved[0] == '\0') {
            set_io_err(d, b, ERROR_OBJECT_WRONG_TYPE);
            return false;
        }
        char parent[Dos::kMaxPath];
        const char* leaf = nullptr;
        split_parent_and_leaf(resolved, parent, leaf);
        u32 parent_node = RamFs::kNone;
        const u32 p_err = d.ram_.find_path(parent, parent_node);
        if (p_err != 0) {
            set_io_err(d, b, p_err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : p_err);
            return false;
        }
        if (!d.ram_.node(parent_node).is_dir) {
            set_io_err(d, b, ERROR_DIR_NOT_FOUND);
            return false;
        }
        u32 node = RamFs::kNone;
        const u32 c_err = d.ram_.create_file(parent_node, leaf, node);
        if (c_err != 0) {
            set_io_err(d, b, c_err);
            return false;
        }
        if (size != 0) {
            const u32 w_err = d.ram_.write(node, 0, from, size);
            if (w_err != 0) {
                d.ram_.remove(node);
                set_io_err(d, b, w_err);
                return false;
            }
        }
        return b.ok();
    }

    static bool delete_env_var(Dos& d, Bus& b, const char* name, const char* area = kEnvArea) {
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve_env(d, b, name, vol, resolved, error, area)) {
            if (b.ok()) {
                set_io_err(d, b, error);
            }
            return false;
        }
        if (vol != Dos::kVolRam) {
            const u32 disk_err = delete_disk_object(d, vol, resolved, false);
            if (disk_err != 0) {
                set_io_err(d, b, disk_err);
                return false;
            }
            return b.ok();
        }
        if (resolved[0] == '\0') {
            set_io_err(d, b, ERROR_OBJECT_WRONG_TYPE);
            return false;
        }
        u32 node = RamFs::kNone;
        const u32 find_err = d.ram_.find_path(resolved, node);
        if (find_err != 0) {
            set_io_err(d, b, find_err);
            return false;
        }
        if (node == 0 || d.ram_.node(node).is_dir) {
            set_io_err(d, b, ERROR_OBJECT_WRONG_TYPE);
            return false;
        }
        const u32 err = d.ram_.remove(node);
        if (err != 0) {
            set_io_err(d, b, err);
            return false;
        }
        return b.ok();
    }

    struct VarOut {
        Bus* b;
        u32 guest;
        u8* host;

        bool valid() const { return host != nullptr || guest != 0; }

        bool put(u32 idx, u8 ch) const {
            if (host != nullptr) {
                host[idx] = ch;
                return true;
            }
            b->w8(guest + idx, ch);
            return b->ok();
        }
    };

    static i32 read_env_var(Dos& d, Bus& b, const char* name, VarOut out, u32 size, u32 flags) {
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve_env(d, b, name, vol, resolved, error)) {
            out.put(0, 0);
            if (b.ok()) {
                set_io_err(d, b, error);
            }
            return -1;
        }
        DirEntry entry{};
        const u32 f_err = fs_find(d, vol, resolved, entry);
        if (f_err != 0) {
            out.put(0, 0);
            set_io_err(d, b, f_err);
            return -1;
        }
        if (entry.is_dir) {
            out.put(0, 0);
            set_io_err(d, b, ERROR_OBJECT_WRONG_TYPE);
            return -1;
        }
        const u32 length = fs_size(d, entry);
        const bool terminate = (flags & GVF_DONT_NULL_TERM) == 0;
        const bool binary = (flags & GVF_BINARY_VAR) != 0;
        const u32 room = terminate ? size - 1 : size;
        const u32 limit = length < room ? length : room;
        u8 chunk[kChunk];
        u32 n = 0;
        bool stop = false;
        while (n < limit && !stop) {
            u32 want = limit - n;
            if (want > sizeof chunk) {
                want = sizeof chunk;
            }
            u32 got = 0;
            const u32 r_err = fs_read(d, entry, n, chunk, want, got);
            if (r_err != 0) {
                out.put(0, 0);
                set_io_err(d, b, entry.volume == Dos::kVolRam ? r_err : ERROR_NOT_A_DOS_DISK);
                return -1;
            }
            if (got == 0) {
                break;
            }
            for (u32 i = 0; i < got; ++i) {
                if (!binary && chunk[i] == '\n') {
                    stop = true;
                    break;
                }
                if (!out.put(n, chunk[i])) {
                    return -1;
                }
                ++n;
            }
        }
        if (terminate && !out.put(n, 0)) {
            return -1;
        }
        set_io_err(d, b, length);
        return b.ok() ? static_cast<i32>(n) : -1;
    }

    // GVF_SAVE_VAR: the variable is kept in ENVARC: as well, or removed from
    // it. An ENVARC: that cannot be written is no error and leaves IoErr as
    // the ENV: part of the call set it.
    static void archive_env_var(Dos& d, Bus& b, const char* name, const u8* from, u32 size,
                                bool has_value) {
        const u32 io_err = b.r32(d.cur().process + pr_Result2);
        if (has_value) {
            write_env_var(d, b, name, from, size, kEnvArchive);
        } else {
            delete_env_var(d, b, name, kEnvArchive);
        }
        set_io_err(d, b, io_err);
    }

    static bool set_var_impl(Dos& d, Bus& b, const char* name, const u8* from, u32 size,
                             bool has_value, u32 flags) {
        const u32 type = flags & 0xFF;
        if ((flags & GVF_GLOBAL_ONLY) != 0) {
            const bool done = has_value ? write_env_var(d, b, name, from, size)
                                        : delete_env_var(d, b, name);
            if (done && (flags & GVF_SAVE_VAR) != 0) {
                archive_env_var(d, b, name, from, size, has_value);
            }
            return done;
        }
        u32 node = find_var(d, b, name, type);
        if (!b.ok()) {
            return false;
        }
        if (!has_value) {
            if (node == 0) {
                set_io_err(d, b, ERROR_OBJECT_NOT_FOUND);
                return false;
            }
            delete_var(d, b, node);
            return b.ok();
        }
        u32 value = 0;
        if (size != 0) {
            value = d.exec_->alloc_mem(size, MEMF_PUBLIC);
            if (value == 0) {
                set_io_err(d, b, ERROR_NO_FREE_STORE);
                return false;
            }
            // exec handed the block out, so it is guest memory.
            for (u32 i = 0; i < size; ++i) {
                b.machine().mem.base[value + i] = from[i];
            }
        }
        if (node == 0) {
            const u32 bytes = LocalVar_SIZEOF + length_of(name) + 1;
            node = d.exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
            if (node == 0) {
                d.exec_->free_mem(value, size);
                set_io_err(d, b, ERROR_NO_FREE_STORE);
                return false;
            }
            put_string(b, node + LocalVar_SIZEOF, name);
            b.w8(node + LN_TYPE, type);
            b.w32(node + LN_NAME, node + LocalVar_SIZEOF);
            add_tail(b, d.cur().process + pr_LocalVars, node);
        } else {
            free_value(d, b, node);
        }
        b.w16(node + lv_Flags, flags & (GVF_BINARY_VAR | GVF_DONT_NULL_TERM));
        b.w32(node + lv_Value, value);
        b.w32(node + lv_Len, size);
        return b.ok();
    }

    static i32 get_var_impl(Dos& d, Bus& b, const char* name, VarOut out, u32 size, u32 flags) {
        if (!out.valid() || size == 0 || (size & 0x80000000) != 0) {
            set_io_err(d, b, ERROR_BAD_NUMBER);
            return -1;
        }
        const u32 type = flags & 0xFF;
        const bool global_only = (flags & GVF_GLOBAL_ONLY) != 0;
        const bool local_only = (flags & GVF_LOCAL_ONLY) != 0;
        if (!global_only) {
            const u32 node = find_var(d, b, name, type);
            if (!b.ok()) {
                return -1;
            }
            if (node != 0) {
                const u32 value = b.r32(node + lv_Value);
                const u32 length = b.r32(node + lv_Len);
                const bool terminate = (flags & GVF_DONT_NULL_TERM) == 0;
                const u32 room = terminate ? size - 1 : size;
                u32 n = 0;
                for (; n < length && n < room; ++n) {
                    const u32 c = b.r8(value + n);
                    if (!b.ok() || ((flags & GVF_BINARY_VAR) == 0 && c == '\n')) {
                        break;
                    }
                    if (!out.put(n, static_cast<u8>(c))) {
                        return -1;
                    }
                }
                if (terminate && !out.put(n, 0)) {
                    return -1;
                }
                set_io_err(d, b, length);
                return b.ok() ? static_cast<i32>(n) : -1;
            }
        }
        if (!local_only && (global_only || type == LV_VAR)) {
            return read_env_var(d, b, name, out, size, flags);
        }
        out.put(0, 0);
        set_io_err(d, b, ERROR_OBJECT_NOT_FOUND);
        return -1;
    }

    static bool delete_var_impl(Dos& d, Bus& b, const char* name, u32 flags) {
        const u32 type = flags & 0xFF;
        const bool global_only = (flags & GVF_GLOBAL_ONLY) != 0;
        const bool local_only = (flags & GVF_LOCAL_ONLY) != 0;
        if (!global_only) {
            const u32 node = find_var(d, b, name, type);
            if (!b.ok()) {
                return false;
            }
            if (node != 0) {
                delete_var(d, b, node);
                return b.ok();
            }
        }
        if (!local_only && (global_only || type == LV_VAR)) {
            const bool done = delete_env_var(d, b, name);
            if (done && (flags & GVF_SAVE_VAR) != 0) {
                archive_env_var(d, b, name, nullptr, 0, false);
            }
            return done;
        }
        set_io_err(d, b, ERROR_OBJECT_NOT_FOUND);
        return false;
    }

    // SetVar(name, buffer, size, flags): sets a local variable of the type
    // in the low byte of flags (default), or writes ENV:<name> when
    // GVF_GLOBAL_ONLY is set, to size bytes from buffer (up to NUL for -1);
    // a null buffer deletes it. GVF_SAVE_VAR does the same in ENVARC:, where
    // that is on a disk that can be written, and is ignored where it is not.
    static void set_var(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 buffer = m.cpu.d[2];
        u32 size = m.cpu.d[3];
        const u32 flags = m.cpu.d[4];
        char name[kMaxName];
        if (!var_name(d, b, name, DOSFALSE)) {
            return;
        }
        const u8* from = nullptr;
        if (buffer != 0) {
            if (size == 0xFFFFFFFF) {
                size = 0;
                while (b.r8(buffer + size) != 0 && b.ok()) {
                    ++size;
                }
            }
            from = b.ok() && size != 0 ? b.bytes_at(buffer, size) : nullptr;
            if (!b.ok()) {
                return;
            }
        }
        const bool ok = set_var_impl(d, b, name, from, size, buffer != 0, flags);
        if (b.ok()) {
            native::set_result(m, ok ? DOSTRUE : DOSFALSE);
        }
    }

    // GetVar(name, buffer, size, flags): copies the local variable of the
    // type in the low byte of flags, or reads ENV:<name> when no local is
    // found (unless GVF_LOCAL_ONLY) or when GVF_GLOBAL_ONLY is set, into
    // buffer, up to its first newline unless GVF_BINARY_VAR is set, and
    // ends it with a NUL unless GVF_DONT_NULL_TERM is set. D0 is the number
    // of bytes copied, the NUL left out, and IoErr the size of the whole
    // variable. A missing variable gives -1 and an empty buffer; a null
    // buffer or a size that is not positive gives -1 and ERROR_BAD_NUMBER.
    static void get_var(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 buffer = m.cpu.d[2];
        const u32 size = m.cpu.d[3];
        const u32 flags = m.cpu.d[4];
        if (buffer == 0 || size == 0 || (size & 0x80000000) != 0) {
            fail(d, b, ERROR_BAD_NUMBER, 0xFFFFFFFF);
            return;
        }
        char name[kMaxName];
        const bool named = var_name(d, b, name, 0xFFFFFFFF);
        if (!b.ok()) {
            return;
        }
        if (!named) {
            b.w8(buffer, 0);
            return;
        }
        const i32 res = get_var_impl(d, b, name, VarOut{&b, buffer, nullptr}, size, flags);
        if (b.ok()) {
            native::set_result(m, res < 0 ? 0xFFFFFFFFu : static_cast<u32>(res));
        }
    }

    static void find_var_lvo(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        char name[kMaxName];
        if (!var_name(d, b, name, 0)) {
            return;
        }
        const u32 node = find_var(d, b, name, m.cpu.d[2]);
        if (!b.ok()) {
            return;
        }
        if (node == 0) {
            set_io_err(d, b, ERROR_OBJECT_NOT_FOUND);
        }
        if (b.ok()) {
            native::set_result(m, node);
        }
    }

    static void delete_var_lvo(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 flags = m.cpu.d[2];
        char name[kMaxName];
        if (!var_name(d, b, name, DOSFALSE)) {
            return;
        }
        const bool ok = delete_var_impl(d, b, name, flags);
        if (b.ok()) {
            native::set_result(m, ok ? DOSTRUE : DOSFALSE);
        }
    }

    // StrToLong(string, value): the decimal number at the start of string,
    // after spaces and tabs and an optional sign, into the long at value.
    // D0 is the number of characters it took, the blanks included, or -1,
    // with 0 stored, if no digit follows them. The value wraps modulo 2^32.
    static void str_to_long(void*, Machine& m) {
        Bus b(m);
        const u32 s = m.cpu.d[1];
        const u32 out = m.cpu.d[2];
        u32 at = 0;
        u32 c = b.r8(s);
        while ((c == ' ' || c == '\t') && b.ok()) {
            c = b.r8(s + ++at);
        }
        const bool negative = c == '-';
        if (c == '-' || c == '+') {
            c = b.r8(s + ++at);
        }
        u32 value = 0;
        u32 digits = 0;
        while (c >= '0' && c <= '9' && b.ok()) {
            value = value * 10 + (c - '0');
            ++digits;
            c = b.r8(s + ++at);
        }
        if (!b.ok()) {
            return;
        }
        b.w32(out, digits == 0 ? 0 : negative ? 0u - value : value);
        if (b.ok()) {
            native::set_result(m, digits == 0 ? 0xFFFFFFFF : at);
        }
    }

    static void cli(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 bptr = b.r32(d.cur().process + pr_CLI);
        native::set_result(m, bptr << 2);
    }

    static void get_file_sys_task(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 port = b.r32(d.cur().process + pr_FileSystemTask);
        if (b.ok()) {
            native::set_result(m, port);
        }
    }

    static void set_file_sys_task(void* ctx, Machine& m) {
        select(m, of(ctx), pr_FileSystemTask);
    }

    // GetConsoleTask: the process's console handler port, which Open("*")
    // opens.
    static void get_console_task(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 port = b.r32(d.cur().process + pr_ConsoleTask);
        if (b.ok()) {
            native::set_result(m, port);
        }
    }

    // SetConsoleTask(port D1): the old console port comes back.
    static void set_console_task(void* ctx, Machine& m) {
        select(m, of(ctx), pr_ConsoleTask);
    }

    static void max_cli(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        u32 highest = 0;
        for (u32 i = 0; i < d.procs_.size(); ++i) {
            const Dos::ProcContext& p = d.procs_[i];
            if (p.used && p.cli_number > highest) {
                highest = p.cli_number;
            }
        }
        native::set_result(m, highest);
    }

    static void find_cli_proc(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        const u32 number = m.cpu.d[1];
        for (u32 i = 0; i < d.procs_.size(); ++i) {
            const Dos::ProcContext& p = d.procs_[i];
            if (p.used && p.cli_number == number && number != 0) {
                native::set_result(m, p.process);
                return;
            }
        }
        native::set_result(m, 0);
    }

    static void find_segment(void*, Machine& m) { native::set_result(m, 0); }

    static void get_arg_str(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 arg = b.r32(d.cur().process + pr_Arguments);
        if (b.ok()) {
            native::set_result(m, arg);
        }
    }

    static void set_arg_str(void* ctx, Machine& m) { select(m, of(ctx), pr_Arguments); }

    // Reads a CLI BSTR field of the process into a host buffer. False if
    // out/size invalid, no CLI exists, or the string does not fit.
    static bool read_cli_bstr_host(Bus& b, u32 process, u32 field, char* out, u32 size) {
        if (out == nullptr || size == 0) {
            return false;
        }
        out[0] = '\0';
        const u32 cli_bptr = b.r32(process + pr_CLI);
        if (!b.ok() || cli_bptr == 0) {
            return false;
        }
        const u32 bstr_bptr = b.r32((cli_bptr << 2) + field);
        if (!b.ok()) {
            return false;
        }
        if (bstr_bptr == 0) {
            return true;
        }
        const u32 bstr = bstr_bptr << 2;
        const u32 slen = b.r8(bstr);
        if (!b.ok()) {
            return false;
        }
        const u32 copy = slen < size - 1 ? slen : size - 1;
        for (u32 i = 0; i < copy; ++i) {
            out[i] = static_cast<char>(b.r8(bstr + 1 + i));
        }
        out[copy] = '\0';
        return b.ok() && slen + 1 <= size;
    }

    // Copies the BSTR at bptr into out, without its length byte.
    static void read_bstr_guest(Bus& b, u32 bptr, char* out, u32 size) {
        if (size == 0) {
            return;
        }
        out[0] = '\0';
        if (bptr == 0) {
            return;
        }
        const u32 at = bptr << 2;
        const u32 len = b.r8(at);
        const u32 copy = len < size - 1 ? len : size - 1;
        for (u32 i = 0; i < copy; ++i) {
            out[i] = static_cast<char>(b.r8(at + 1 + i));
        }
        out[copy] = '\0';
    }

    // Copies the string into the buffer the process's CLI keeps for the
    // field. A CLI need not be one dos made for the process: a Workbench
    // tool may make its own with AllocDosObject.
    static void set_cli_bstr(Dos& d, Bus& b, u32 field, u32 str_addr) {
        if (str_addr == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        char buf[kMaxName];
        if (!b.string(str_addr, buf, kMaxName)) {
            if (b.ok()) {
                fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
            }
            return;
        }
        const u32 cli_bptr = b.r32(d.cur().process + pr_CLI);
        if (!b.ok()) {
            return;
        }
        if (cli_bptr == 0) {
            fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
            return;
        }
        const u32 dest = b.r32((cli_bptr << 2) + field) << 2;
        if (!b.ok()) {
            return;
        }
        if (dest == 0) {
            fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
            return;
        }
        put_bstr(b, dest, buf, 255);
        if (b.ok()) {
            native::set_result(b.machine(), DOSTRUE);
        }
    }

    static void get_cli_bstr(Dos& d, Bus& b, u32 field, u32 buf_addr, u32 len) {
        if (buf_addr == 0 || len == 0 || (len & 0x80000000) != 0) {
            fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
            return;
        }
        const u32 cli_bptr = b.r32(d.cur().process + pr_CLI);
        if (!b.ok()) {
            return;
        }
        if (cli_bptr == 0) {
            fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
            return;
        }
        const u32 bstr_bptr = b.r32((cli_bptr << 2) + field);
        if (!b.ok()) {
            return;
        }
        if (bstr_bptr == 0) {
            b.w8(buf_addr, 0);
            if (b.ok()) {
                native::set_result(b.machine(), DOSTRUE);
            }
            return;
        }
        const u32 bstr = bstr_bptr << 2;
        const u32 slen = b.r8(bstr);
        if (!b.ok()) {
            return;
        }
        if (slen + 1 > len) {
            fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
            return;
        }
        for (u32 i = 0; i < slen; ++i) {
            b.w8(buf_addr + i, b.r8(bstr + 1 + i));
        }
        b.w8(buf_addr + slen, 0);
        if (b.ok()) {
            native::set_result(b.machine(), DOSTRUE);
        }
    }

    static void set_current_dir_name(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        set_cli_bstr(d, b, cli_SetName, m.cpu.d[1]);
    }

    static void get_current_dir_name(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        get_cli_bstr(d, b, cli_SetName, m.cpu.d[1], m.cpu.d[2]);
    }

    static void set_program_name(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        set_cli_bstr(d, b, cli_CommandName, m.cpu.d[1]);
    }

    // A lock on the directory of the program at path, which the caller
    // frees: the path up to its last '/' or ':', or the current directory
    // for a bare name. A '/' at the start or after another one names a
    // parent and stays, so "/prog" is in the parent of the current
    // directory. 0 if it cannot be had.
    static u32 program_dir_lock(Dos& d, Bus& b, const char* path, u32 process) {
        char dir[Dos::kMaxPath];
        u32 cut = 0;
        u32 length = 0;
        for (; path[length] != '\0' && length + 1 < Dos::kMaxPath; ++length) {
            dir[length] = path[length];
            if (path[length] == ':') {
                cut = length + 1;
            } else if (path[length] == '/') {
                cut = length == 0 || path[length - 1] == '/' ? length + 1 : length;
            }
        }
        dir[cut] = '\0';
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        DirEntry entry{};
        u32 error = 0;
        if (!locate(d, b, dir, vol, resolved, entry, error, process) || !entry.is_dir) {
            return 0;
        }
        char canonical[Dos::kMaxPath];
        fs_canonical(d, vol, resolved, canonical);
        u32 lock = 0;
        return alloc_user_lock(d, b, canonical, entry, SHARED_LOCK, lock, 0) ? lock : 0;
    }

    // GetProgramDir: the lock of the running program's directory.
    static void get_program_dir(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 lock = b.r32(d.cur().process + pr_HomeDir);
        if (b.ok()) {
            native::set_result(m, lock);
        }
    }

    // SetProgramDir: sets it and returns the old one.
    static void set_program_dir(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 old = b.r32(d.cur().process + pr_HomeDir);
        b.w32(d.cur().process + pr_HomeDir, m.cpu.d[1]);
        if (b.ok()) {
            native::set_result(m, old);
        }
    }

    static void get_program_name(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        get_cli_bstr(d, b, cli_CommandName, m.cpu.d[1], m.cpu.d[2]);
    }

    static void set_prompt(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        set_cli_bstr(d, b, cli_Prompt, m.cpu.d[1]);
    }

    static void get_prompt(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        get_cli_bstr(d, b, cli_Prompt, m.cpu.d[1], m.cpu.d[2]);
    }

    static void check_signal(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        Dos::ProcContext& p = d.cur();
        const u32 mask = m.cpu.d[1];
        const u32 recvd = b.r32(p.process + TC_SIGRECVD);
        const u32 hit = recvd & mask;
        if (hit != 0) {
            b.w32(p.process + TC_SIGRECVD, recvd & ~hit);
        }
        if (b.ok()) {
            native::set_result(m, hit);
        }
    }

    // A CLI from AllocDosObject carries its four name buffers, set name,
    // prompt, command name and command file, right after the structure.
    static constexpr u32 kCliNameBytes = 260;
    static constexpr u32 kCliNameFields[] = {cli_SetName, cli_Prompt, cli_CommandName,
                                             cli_CommandFile};

    static u32 dos_object_size(u32 type) {
        switch (type) {
        case DOS_FILEHANDLE: return fh_SIZEOF;
        case DOS_EXALLCONTROL: return eac_SIZEOF;
        case DOS_FIB: return fib_SIZEOF;
        case DOS_STDPKT: return sp_SIZEOF;
        case DOS_CLI: return cli_SIZEOF + 4 * kCliNameBytes;
        case DOS_RDARGS: return RDA_SIZEOF;
        default: return 0;
        }
    }

    static void alloc_dos_object(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 type = m.cpu.d[1];
        const u32 bytes = dos_object_size(type);
        if (bytes == 0) {
            fail(d, b, ERROR_BAD_NUMBER, 0);
            return;
        }
        const u32 at = d.exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
        if (at == 0) {
            fail(d, b, ERROR_NO_FREE_STORE, 0);
            return;
        }
        if (type == DOS_STDPKT) {
            b.w32(at + sp_Msg + LN_NAME, at + sp_Pkt);
            b.w16(at + sp_Msg + mn_Length, dp_SIZEOF);
            b.w32(at + sp_Pkt + dp_Link, at + sp_Msg);
        }
        if (type == DOS_CLI) {
            u32 name_at = at + cli_SIZEOF;
            for (const u32 field : kCliNameFields) {
                b.w32(at + field, name_at >> 2);
                name_at += kCliNameBytes;
            }
            b.w32(at + cli_FailLevel, kFailLevel);
        }
        if (b.ok()) {
            native::set_result(m, at);
        }
    }

    static void free_dos_object(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        const u32 ptr = m.cpu.d[2];
        if (ptr == 0) {
            return;
        }
        const u32 bytes = dos_object_size(m.cpu.d[1]);
        if (bytes == 0) {
            return;
        }
        d.exec_->free_mem(native::guest_address(m, ptr), bytes);
    }

    // --- time ----------------------------------------------------------------

    static DosStamp current_stamp(const Dos& d) {
        if (d.now_ticks_ == nullptr) {
            return DosStamp{0u, 0u, 0u};
        }
        const u64 total = d.now_ticks_();
        constexpr u64 kTicksPerMin = detail::kTicksPerMinute;
        constexpr u64 kTicksPerDay = static_cast<u64>(detail::kMinutesPerDay) * kTicksPerMin;
        const u32 days = static_cast<u32>(total / kTicksPerDay);
        const u64 rem = total % kTicksPerDay;
        const u32 minutes = static_cast<u32>(rem / kTicksPerMin);
        const u32 ticks = static_cast<u32>(rem % kTicksPerMin);
        return DosStamp{days, minutes, ticks};
    }

    static void date_stamp(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 ds = m.cpu.d[1];
        const DosStamp s = current_stamp(d);
        b.w32(ds + ds_Days, s.days);
        b.w32(ds + ds_Minute, s.minutes);
        b.w32(ds + ds_Tick, s.ticks);
        native::set_result(m, ds);
    }

    // Returns < 0 if date1 is later than date2, 0 if equal, > 0 if earlier.
    static void compare_dates(void*, Machine& m) {
        Bus b(m);
        const u32 a1 = m.cpu.d[1];
        const u32 a2 = m.cpu.d[2];
        const i64 d1 = static_cast<i32>(b.r32(a1 + ds_Days));
        const i64 m1 = static_cast<i32>(b.r32(a1 + ds_Minute));
        const i64 t1 = static_cast<i32>(b.r32(a1 + ds_Tick));
        const i64 d2 = static_cast<i32>(b.r32(a2 + ds_Days));
        const i64 m2 = static_cast<i32>(b.r32(a2 + ds_Minute));
        const i64 t2 = static_cast<i32>(b.r32(a2 + ds_Tick));
        if (!b.ok()) {
            return;
        }
        i32 cmp = 0;
        if (d1 != d2) {
            cmp = d1 < d2 ? 1 : -1;
        } else if (m1 != m2) {
            cmp = m1 < m2 ? 1 : -1;
        } else if (t1 != t2) {
            cmp = t1 < t2 ? 1 : -1;
        }
        native::set_result(m, static_cast<u32>(cmp));
    }

    static void date_to_str(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 dt = m.cpu.d[1];
        if (dt == 0) {
            native::set_result(m, DOSFALSE);
            return;
        }
        const DosStamp stamp{
            b.r32(dt + dat_Stamp + ds_Days),
            b.r32(dt + dat_Stamp + ds_Minute),
            b.r32(dt + dat_Stamp + ds_Tick),
        };
        const u8 format = static_cast<u8>(b.r8(dt + dat_Format));
        const u8 flags = static_cast<u8>(b.r8(dt + dat_Flags));
        const u32 str_day = b.r32(dt + dat_StrDay);
        const u32 str_date = b.r32(dt + dat_StrDate);
        const u32 str_time = b.r32(dt + dat_StrTime);
        if (!b.ok()) {
            return;
        }
        char day_buf[LEN_DATSTRING]{};
        char date_buf[LEN_DATSTRING]{};
        char time_buf[LEN_DATSTRING]{};
        const u32 today = current_stamp(d).days;
        const u32 ok = dos_format_date(
            stamp, format, flags, today,
            str_date != 0 ? date_buf : nullptr, str_date != 0 ? LEN_DATSTRING : 0u,
            str_day != 0 ? day_buf : nullptr, str_day != 0 ? LEN_DATSTRING : 0u,
            str_time != 0 ? time_buf : nullptr, str_time != 0 ? LEN_DATSTRING : 0u);
        if (ok == 0u) {
            native::set_result(m, DOSFALSE);
            return;
        }
        if (str_day != 0) {
            put_string(b, str_day, day_buf);
        }
        if (str_date != 0) {
            put_string(b, str_date, date_buf);
        }
        if (str_time != 0) {
            put_string(b, str_time, time_buf);
        }
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    static void str_to_date(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 dt = m.cpu.d[1];
        if (dt == 0) {
            native::set_result(m, DOSFALSE);
            return;
        }
        DosStamp stamp{
            b.r32(dt + dat_Stamp + ds_Days),
            b.r32(dt + dat_Stamp + ds_Minute),
            b.r32(dt + dat_Stamp + ds_Tick),
        };
        const u8 format = static_cast<u8>(b.r8(dt + dat_Format));
        const u32 str_day = b.r32(dt + dat_StrDay);
        const u32 str_date = b.r32(dt + dat_StrDate);
        const u32 str_time = b.r32(dt + dat_StrTime);
        if (!b.ok()) {
            return;
        }
        char day_buf[LEN_DATSTRING]{};
        char date_buf[LEN_DATSTRING]{};
        char time_buf[LEN_DATSTRING]{};
        if (str_day != 0) {
            b.string(str_day, day_buf, LEN_DATSTRING);
            if (!b.ok()) {
                return;
            }
        }
        if (str_date != 0 && !b.string(str_date, date_buf, LEN_DATSTRING)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        if (str_time != 0 && !b.string(str_time, time_buf, LEN_DATSTRING)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        const u32 today = current_stamp(d).days;
        const u8 flags = static_cast<u8>(b.r8(dt + dat_Flags));
        if (!b.ok()) {
            return;
        }
        if (!dos_parse_date(str_date != 0 ? date_buf : nullptr,
                            str_time != 0 ? time_buf : nullptr, format, today, stamp, flags)) {
            native::set_result(m, DOSFALSE);
            return;
        }
        b.w32(dt + dat_Stamp + ds_Days, stamp.days);
        b.w32(dt + dat_Stamp + ds_Minute, stamp.minutes);
        b.w32(dt + dat_Stamp + ds_Tick, stamp.ticks);
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    // Blocks the calling task for d1 ticks (1/50 s each) and returns 0.
    static void delay(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        const i32 ticks = static_cast<i32>(m.cpu.d[1]);
        if (ticks > 0 && d.exec_ != nullptr) {
            d.exec_->sleep_us(static_cast<u64>(ticks) * 20000ull);
        }
        native::set_result(m, 0);
    }

    // Reports whether the stream has a byte ready or becomes ready within the
    // timeout (microseconds).
    static void wait_for_char(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 fh = m.cpu.d[1];
        const u32 timeout = m.cpu.d[2];
        const i64 slot = handle_slot(d, fh);
        if (slot < 0) {
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            return;
        }
        const Dos::FileSlot& f = d.files_[slot];
        if (f.stream == Dos::Stream::Con) {
            const bool ready = f.has_unget || d.con_->wait_char(f.con_port, timeout);
            native::set_result(m, ready ? DOSTRUE : DOSFALSE);
            return;
        }
        if (f.stream == Dos::Stream::Console) {
            if (available_bytes(d, f) > 0) {
                native::set_result(m, DOSTRUE);
                return;
            }
            const Dos::ConsoleBinding& c = d.consoles_[f.console];
            if (c.ready != nullptr && c.ready(c.read_ctx, timeout)) {
                native::set_result(m, DOSTRUE);
                return;
            }
        }
        native::set_result(m, DOSFALSE);
    }

    // --- the command -----------------------------------------------------------

    // Exit ends the command with D1 as its result. The run ends with Halt,
    // which every call into 68000 code passes on, and run_command takes it
    // as the command's end.
    static void exit(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Dos::ProcContext& p = d.cur();
        if (!p.running) {
            LogLine().text("dos: Exit with no command running").send();
        }
        p.exited = p.running;
        p.exit_code = m.cpu.d[1];
        if (m.cpu.exit == ExitReason::None) {
            m.cpu.d[0] = m.cpu.d[1];
        }
        end_run(m, ExitReason::Halt);
    }

    // A BCPL command's initial A5 points at this: its startup jumps through
    // A5 before it does anything else, and there is no BCPL runtime here.
    // The command ends with a message and return code 5, a warning, so that
    // a script such as a Startup-Sequence goes on past it.
    static void bcpl_program(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Dos::ProcContext& p = d.cur();
        Bus b(m);
        char name[kMaxName];
        read_cli_bstr_host(b, p.process, cli_CommandName, name, sizeof name);
        if (name[0] == '\0') {
            copy_cstr(name, "program", sizeof name);
        }
        constexpr char kSuffix[] = " is a BCPL program, which is not supported";
        char line[kMaxName + sizeof kSuffix];
        u32 at = 0;
        for (u32 i = 0; name[i] != '\0' && at + 1 < sizeof line; ++i) {
            line[at++] = name[i];
        }
        for (u32 i = 0; kSuffix[i] != '\0' && at + 1 < sizeof line; ++i) {
            line[at++] = kSuffix[i];
        }
        line[at] = '\0';
        LogLine().text("dos: ").text(line).send();
        const Dos::ConsoleBinding& c = d.consoles_[d.console_for_process(p.process)];
        if (c.write != nullptr) {
            c.write(c.write_ctx, reinterpret_cast<const u8*>(line), at);
            const u8 newline = '\n';
            c.write(c.write_ctx, &newline, 1);
        }
        p.exited = p.running;
        p.exit_code = 5;
        if (m.cpu.exit == ExitReason::None) {
            m.cpu.d[0] = static_cast<u32>(p.exit_code);
        }
        end_run(m, ExitReason::Halt);
    }

    // --- locks -----------------------------------------------------------------

    static void init_lock_at(Dos& d, Bus& b, u32 at, u8 vol, u32 key, u32 access) {
        b.w32(at + fl_Link, 0);
        b.w32(at + fl_Key, key);
        b.w32(at + fl_Access, access == EXCLUSIVE_LOCK ? EXCLUSIVE_LOCK : SHARED_LOCK);
        b.w32(at + fl_Task, port_for_volume(d, vol));
        b.w32(at + fl_Volume, volume_node(d, vol) >> 2);
    }

    static void init_lock(Dos& d, Bus& b, u32 slot, u8 vol, u32 key, u32 access) {
        init_lock_at(d, b, d.lock_chunks_.address(slot), vol, key, access);
    }

    // The lowest user lock not in use, the table grown for it when all are;
    // -1 when it cannot grow.
    static i64 free_lock(Dos& d) {
        u32 slot = 0;
        while (slot < d.lock_chunks_.count() && d.lock_slots_[slot].used) {
            ++slot;
        }
        if (slot == d.lock_chunks_.count() &&
            !grow_table(d, d.lock_chunks_, d.lock_slots_, 0, u64{1} << 32)) {
            return -1;
        }
        return slot;
    }

    static bool alloc_user_lock(Dos& d, Bus& b, const char* path, const DirEntry& entry,
                                u32 access, u32& bptr_out, u32 owner) {
        const bool exclusive = access == EXCLUSIVE_LOCK;
        if (writable(d, entry.volume) && entry.header_block > 0 &&
            object_busy(d, entry.volume, entry.header_block, exclusive)) {
            fail(d, b, ERROR_OBJECT_IN_USE, 0);
            return false;
        }
        const i64 slot = free_lock(d);
        if (slot < 0) {
            no_memory_for(d, b, "lock");
            return false;
        }
        Dos::LockSlot& l = d.lock_slots_[slot];
        l.used = true;
        l.owner = owner;
        l.exclusive = exclusive;
        l.entry = entry;
        char canonical[Dos::kMaxPath];
        fs_canonical(d, entry.volume, path, canonical);
        copy_cstr(l.path, canonical, Dos::kMaxPath);
        retain_entry(d, entry);
        init_lock(d, b, static_cast<u32>(slot), entry.volume, l.entry.header_block, access);
        bptr_out = lock_bptr(d, static_cast<u32>(slot));
        return b.ok();
    }

    static bool alloc_user_lock(Dos& d, Bus& b, const char* path, const DirEntry& entry,
                                u32 access, u32& bptr_out) {
        return alloc_user_lock(d, b, path, entry, access, bptr_out, d.cur_owner());
    }

    static bool free_user_lock(Dos& d, u32 bptr) {
        if (bptr == 0) {
            return true;
        }
        const i64 slot = lock_slot(d, bptr);
        if (slot < 0) {
            return false;
        }
        release_entry(d, d.lock_slots_[slot].entry);
        d.lock_slots_[slot].used = false;
        d.lock_slots_[slot].owner = 0;
        d.lock_slots_[slot].exclusive = false;
        return true;
    }

    static void lock(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            native::set_result(m, 0);
            return;
        }
        u8 vol = Dos::kVolDf0;
        char path[Dos::kMaxPath];
        DirEntry entry{};
        u32 error = 0;
        if (!locate(d, b, name, vol, path, entry, error)) {
            if (b.ok()) {
                fail(d, b, error, 0);
            }
            return;
        }
        u32 bptr = 0;
        if (alloc_user_lock(d, b, path, entry, m.cpu.d[2], bptr)) {
            native::set_result(m, bptr);
        }
    }

    static void unlock(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        const u32 bptr = m.cpu.d[1];
        if (!free_user_lock(d, bptr)) {
            LogLine().text("dos: UnLock of a bad lock ").hex(bptr).send();
        }
    }

    static bool dup_lock_impl(Dos& d, Bus& b, u32 bptr) {
        if (bptr == 0) {
            native::set_result(b.machine(), 0);
            return true;
        }
        const Dos::LockSlot* from = find_lock_slot(d, bptr);
        if (from == nullptr) {
            fail(d, b, ERROR_INVALID_LOCK, 0);
            return false;
        }
        u32 copy_bptr = 0;
        if (alloc_user_lock(d, b, from->path, from->entry, SHARED_LOCK, copy_bptr)) {
            native::set_result(b.machine(), copy_bptr);
            return true;
        }
        return false;
    }

    static void dup_lock(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        dup_lock_impl(d, b, m.cpu.d[1]);
    }

    static void dup_lock_from_fh(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const i64 fslot = handle_slot(d, m.cpu.d[1]);
        if (fslot < 0) {
            fail(d, b, ERROR_INVALID_LOCK, 0);
            return;
        }
        const Dos::FileSlot& f = d.files_[fslot];
        if (f.stream != Dos::Stream::File) {
            fail(d, b, ERROR_ACTION_NOT_KNOWN, 0);
            return;
        }
        u32 bptr = 0;
        if (alloc_user_lock(d, b, f.path, f.entry, SHARED_LOCK, bptr)) {
            native::set_result(m, bptr);
        }
    }

    static void open_from_lock(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const i64 lslot = lock_slot(d, m.cpu.d[1]);
        if (lslot < 0) {
            fail(d, b, ERROR_INVALID_LOCK, 0);
            return;
        }
        Dos::LockSlot& l = d.lock_slots_[lslot];
        if (l.entry.is_dir) {
            fail(d, b, ERROR_OBJECT_WRONG_TYPE, 0);
            return;
        }
        const i64 fslot = free_handle(d);
        if (fslot < 0) {
            no_memory_for(d, b, "file handle");
            return;
        }
        open_slot(d, static_cast<u32>(fslot),
                  make_file_slot(Dos::Stream::File, l.entry, l.path, d.cur_owner(),
                                 l.exclusive));
        init_handle(d, b, static_cast<u32>(fslot), false);
        l.used = false;
        l.owner = 0;
        l.exclusive = false;
        native::set_result(m, handle_bptr(d, static_cast<u32>(fslot)));
    }

    static void parent_path_of(const char* path, char (&out)[Dos::kMaxPath]) {
        u32 slash = 0;
        bool has_slash = false;
        for (u32 i = 0; path[i] != '\0'; ++i) {
            if (path[i] == '/') {
                slash = i;
                has_slash = true;
            }
        }
        if (has_slash) {
            for (u32 i = 0; i < slash && i + 1 < Dos::kMaxPath; ++i) {
                out[i] = path[i];
            }
            out[slash < Dos::kMaxPath ? slash : Dos::kMaxPath - 1] = '\0';
        } else {
            out[0] = '\0';
        }
    }

    static bool lock_parent_of_path(Dos& d, Bus& b, u8 vol, const char* path) {
        char parent[Dos::kMaxPath];
        parent_path_of(path, parent);
        DirEntry entry{};
        const u32 err = fs_find(d, vol, parent, entry);
        if (err != 0) {
            fail(d, b, err, 0);
            return false;
        }
        u32 bptr = 0;
        if (alloc_user_lock(d, b, parent, entry, SHARED_LOCK, bptr)) {
            native::set_result(b.machine(), bptr);
            return true;
        }
        return false;
    }

    static bool parent_dir_impl(Dos& d, Bus& b, u32 bptr) {
        if (bptr == 0) {
            set_io_err(d, b, 0);
            native::set_result(b.machine(), 0);
            return true;
        }
        const Dos::LockSlot* from = find_lock_slot(d, bptr);
        if (from == nullptr) {
            fail(d, b, ERROR_INVALID_LOCK, 0);
            return false;
        }
        if (from->path[0] == '\0') {
            set_io_err(d, b, 0);
            native::set_result(b.machine(), 0);
            return true;
        }
        return lock_parent_of_path(d, b, from->entry.volume, from->path);
    }

    static void parent_dir(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        parent_dir_impl(d, b, m.cpu.d[1]);
    }

    static void parent_of_fh(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const i64 fslot = handle_slot(d, m.cpu.d[1]);
        if (fslot < 0) {
            fail(d, b, ERROR_INVALID_LOCK, 0);
            return;
        }
        const Dos::FileSlot& f = d.files_[fslot];
        if (f.stream != Dos::Stream::File) {
            fail(d, b, ERROR_ACTION_NOT_KNOWN, 0);
            return;
        }
        if (f.path[0] == '\0') {
            set_io_err(d, b, 0);
            native::set_result(m, 0);
            return;
        }
        lock_parent_of_path(d, b, f.entry.volume, f.path);
    }

    static bool same_lock_impl(Dos& d, Bus& b, u32 lock1, u32 lock2,
                               u8 zero_vol = kBootVolume) {
        DirEntry e1{};
        DirEntry e2{};
        const char* p1 = nullptr;
        const char* p2 = nullptr;
        if (!lock_entry(d, b, lock1, e1, p1, zero_vol) ||
            !lock_entry(d, b, lock2, e2, p2, zero_vol)) {
            native::set_result(b.machine(), LOCK_DIFFERENT);
            return false;
        }
        u32 res = LOCK_DIFFERENT;
        if (e1.volume == e2.volume) {
            res = e1.header_block == e2.header_block ? LOCK_SAME : LOCK_SAME_VOLUME;
        }
        native::set_result(b.machine(), res);
        return true;
    }

    static void same_lock(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        same_lock_impl(d, b, m.cpu.d[1], m.cpu.d[2]);
    }

    // The volumes share a handler, or are partitions of one device unit.
    static bool same_device_volumes(const Dos& d, u8 a, u8 b) {
        if (a == b) {
            return true;
        }
        if (!is_drive(a) || !is_drive(b)) {
            return false;
        }
        const u32 unit = d.drives_[a].info.unit;
        return unit != ~0u && unit == d.drives_[b].info.unit;
    }

    static void same_device(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        DirEntry e1{};
        DirEntry e2{};
        const char* p1 = nullptr;
        const char* p2 = nullptr;
        if (!lock_entry(d, b, m.cpu.d[1], e1, p1) ||
            !lock_entry(d, b, m.cpu.d[2], e2, p2)) {
            native::set_result(m, DOSFALSE);
            return;
        }
        native::set_result(m, same_device_volumes(d, e1.volume, e2.volume) ? DOSTRUE : DOSFALSE);
    }

    // Turns a lock or a file handle from shared to exclusive, or back: an
    // exclusive use cannot be granted while another lock or file holds the
    // object.
    static void change_mode(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 type = m.cpu.d[1];
        const u32 object = m.cpu.d[2];
        const u32 newmode = m.cpu.d[3];
        if (newmode != SHARED_LOCK && newmode != EXCLUSIVE_LOCK) {
            fail(d, b, ERROR_BAD_NUMBER, DOSFALSE);
            return;
        }
        const bool exclusive = newmode == EXCLUSIVE_LOCK;
        if (type == CHANGE_LOCK) {
            const i64 slot = lock_slot(d, object);
            if (slot < 0) {
                fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
                return;
            }
            Dos::LockSlot& l = d.lock_slots_[slot];
            if (exclusive &&
                object_busy(d, l.entry.volume, l.entry.header_block, true, &l)) {
                fail(d, b, ERROR_OBJECT_IN_USE, DOSFALSE);
                return;
            }
            l.exclusive = exclusive;
            native::set_result(m, DOSTRUE);
            return;
        }
        if (type == CHANGE_FH) {
            const i64 slot = handle_slot(d, object);
            if (slot < 0) {
                fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
                return;
            }
            Dos::FileSlot& f = d.files_[slot];
            if (f.stream != Dos::Stream::File) {
                fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
                return;
            }
            if (exclusive &&
                object_busy(d, f.entry.volume, f.entry.header_block, true, nullptr, &f)) {
                fail(d, b, ERROR_OBJECT_IN_USE, DOSFALSE);
                return;
            }
            f.exclusive = exclusive;
            native::set_result(m, DOSTRUE);
            return;
        }
        fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
    }

    static void write_volume_path(Dos& d, Bus& b, u8 vol, const char* path, u32 buffer, u32 len) {
        if (buffer == 0 || len == 0 || (len & 0x80000000) != 0) {
            fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
            return;
        }
        const char* vname = volume_name(d, vol);
        const u32 vol_len = length_of(vname);
        const u32 path_len = length_of(path);
        const u32 total = vol_len + 1 + path_len;
        if (total + 1 > len) {
            fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
            return;
        }
        u32 at = 0;
        for (u32 i = 0; i < vol_len; ++i) {
            b.w8(buffer + at++, static_cast<u8>(vname[i]));
        }
        b.w8(buffer + at++, ':');
        for (u32 i = 0; i < path_len; ++i) {
            b.w8(buffer + at++, static_cast<u8>(path[i]));
        }
        b.w8(buffer + at, 0);
        if (b.ok()) {
            native::set_result(b.machine(), DOSTRUE);
        }
    }

    static void name_from_lock(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        DirEntry entry{};
        const char* path = nullptr;
        if (!lock_entry(d, b, m.cpu.d[1], entry, path)) {
            native::set_result(m, DOSFALSE);
            return;
        }
        write_volume_path(d, b, entry.volume, path, m.cpu.d[2], m.cpu.d[3]);
    }

    static void name_from_fh(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const i64 slot = handle_slot(d, m.cpu.d[1]);
        if (slot < 0) {
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            return;
        }
        const Dos::FileSlot& f = d.files_[slot];
        if (f.stream != Dos::Stream::File) {
            fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
            return;
        }
        write_volume_path(d, b, f.entry.volume, f.path, m.cpu.d[2], m.cpu.d[3]);
    }

    static void current_dir(void* ctx, Machine& m) { select(m, of(ctx), pr_CurrentDir); }

    // The zero_vol of a call that did not come to a drive's own port: lock 0
    // is the root of the boot volume.
    static constexpr u8 kBootVolume = 0xFF;

    static u8 zero_volume(const Dos& d, u8 zero_vol) {
        return zero_vol == kBootVolume ? d.boot_vol_ : zero_vol;
    }

    // The entry and path of a lock; 0 is the root of zero_vol. False with IoErr
    // set if it is not a lock.
    static bool lock_entry(Dos& d, Bus& b, u32 bptr, DirEntry& entry, const char*& path,
                           u8 zero_vol = kBootVolume) {
        d.refresh_overlays(b);
        if (bptr == 0) {
            path = "";
            const u32 err = fs_find(d, zero_volume(d, zero_vol), "", entry);
            if (err != 0) {
                set_io_err(d, b, err);
                return false;
            }
            return true;
        }
        const Dos::LockSlot* slot = find_lock_slot(d, bptr);
        if (slot == nullptr) {
            set_io_err(d, b, ERROR_INVALID_LOCK);
            return false;
        }
        entry = slot->entry;
        path = slot->path;
        return true;
    }

    // --- assigns and DosList -------------------------------------------------

    // The semaphores of DosInfo that LockDosList takes for the flags, as on
    // AmigaOS: the device lock for the list's entries, and the entry and
    // delete locks when asked for. The number of them in out.
    static u32 dos_list_semaphores(const Dos& d, u32 flags, u32 (&out)[3]) {
        const u32 info = d.block_ + kInfoAt;
        u32 count = 0;
        if ((flags & LDF_ALL) != 0 || (flags & (LDF_ENTRY | LDF_DELETE)) == 0) {
            out[count++] = info + di_DevLock;
        }
        if ((flags & LDF_ENTRY) != 0) {
            out[count++] = info + di_EntryLock;
        }
        if ((flags & LDF_DELETE) != 0) {
            out[count++] = info + di_DeleteLock;
        }
        return count;
    }

    // The semaphores a task's own Forbid waits for while another task holds
    // one of them for writing (see Exec::add_forbid_gate): every one of
    // DosInfo's that LockDosList takes. No other lock delays the Forbid.
    static u32 forbid_gate_semaphores(void* ctx, u32* out, u32 max) {
        const Dos& d = of(ctx);
        if (d.m_ == nullptr || d.block_ == 0) {
            return 0;
        }
        u32 semaphores[3];
        const u32 count =
            std::min(dos_list_semaphores(d, LDF_ALL | LDF_ENTRY | LDF_DELETE, semaphores), max);
        for (u32 i = 0; i < count; ++i) {
            out[i] = semaphores[i];
        }
        return count;
    }

    // The locks a change of the list takes, one that takes nodes away the
    // delete lock too. A program's call leaves out those its task holds
    // already, as one that locked the list to change it does. Code that
    // cannot wait runs as the task it interrupts, whose hold keeps it out.
    static void list_change_locks(const Dos& d, bool removes, LockSet& locks) {
        const bool own = d.exec_->may_wait();
        u32 semaphores[3];
        const u32 count = dos_list_semaphores(
            d, LDF_ALL | LDF_ENTRY | (removes ? LDF_DELETE : 0), semaphores);
        for (u32 i = 0; i < count; ++i) {
            if (!own || !d.exec_->holds_semaphore(semaphores[i])) {
                locks.add(semaphores[i]);
            }
        }
    }

    // Takes them as a call of a program, which waits for them.
    static bool take_dos_list(const Dos& d, bool removes, LockSet& locks) {
        list_change_locks(d, removes, locks);
        return locks.obtain();
    }

    static bool read_assign_name(Dos& d, Bus& b, u32 addr, char (&name)[32]) {
        if (addr == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return false;
        }
        char buf[kMaxName];
        if (!read_name(d, b, addr, buf)) {
            if (b.ok()) {
                native::set_result(b.machine(), DOSFALSE);
            }
            return false;
        }
        const u32 len = length_of(buf);
        if (len == 0 || len > kMaxComponent) {
            fail(d, b, ERROR_INVALID_COMPONENT_NAME, DOSFALSE);
            return false;
        }
        for (u32 i = 0; i < len; ++i) {
            if (buf[i] == ':' || buf[i] == '/') {
                fail(d, b, ERROR_INVALID_COMPONENT_NAME, DOSFALSE);
                return false;
            }
        }
        copy_cstr(name, buf, sizeof name);
        return true;
    }

    static void assign_lock(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        char name[32];
        if (!read_assign_name(d, b, m.cpu.d[1], name)) {
            return;
        }
        const u32 lock_bptr = m.cpu.d[2];
        const u32 name_len = length_of(name);
        LockSet locks(*d.exec_);
        if (!take_dos_list(d, true, locks)) {
            return;
        }
        Dos::AssignEntry* existing = find_assign(d, name, name_len);
        if (lock_bptr == 0) {
            if (existing != nullptr) {
                for (u32 i = 0; i < existing->dir_count; ++i) {
                    release_lock(d, existing->locks[i]);
                }
                if (existing->node != 0) {
                    d.exec_->free_mem(existing->node, existing->node_bytes);
                }
                d.assigns_.remove(existing);
                relink_dos_list(d, b);
            }
            if (b.ok()) {
                native::set_result(m, DOSTRUE);
            }
            return;
        }
        if (is_volume_or_device(d, name, name_len)) {
            fail(d, b, ERROR_OBJECT_EXISTS, DOSFALSE);
            return;
        }
        const Dos::LockSlot* slot = find_lock_slot(d, lock_bptr);
        if (slot == nullptr) {
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            return;
        }
        if (!slot->entry.is_dir) {
            fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
            return;
        }
        Dos::AssignEntry* target = existing;
        if (target == nullptr) {
            target = d.assigns_.add();
            if (target == nullptr) {
                table_full(d, b, "assign", Dos::kMaxAssigns);
                return;
            }
        }
        Dos::AssignEntry& e = *target;
        const Dos::AssignEntry saved = e;
        e.type = DLT_DIRECTORY;
        copy_cstr(e.name, name, sizeof e.name);
        e.dir_count = 1;
        e.locks[0] = lock_bptr;
        e.path[0] = '\0';
        if (!build_assign_node(d, b, e)) {
            if (existing != nullptr) {
                e = saved;
            } else {
                d.assigns_.remove(&e);
            }
            fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
            return;
        }
        const i64 user_lock = lock_slot(d, lock_bptr);
        if (user_lock >= 0) {
            d.lock_slots_[user_lock].owner = 0;
        }
        if (existing != nullptr) {
            for (u32 i = 0; i < saved.dir_count; ++i) {
                if (saved.locks[i] != lock_bptr) {
                    release_lock(d, saved.locks[i]);
                }
            }
        }
        relink_dos_list(d, b);
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
        locks.release();
        if (b.ok() && is_env_name(name)) {
            seed_screenmode_prefs(d);
        }
    }

    static bool is_env_name(const char* name) {
        const auto upper = [](char c) { return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c; };
        return upper(name[0]) == 'E' && upper(name[1]) == 'N' && upper(name[2]) == 'V' &&
               name[3] == '\0';
    }

    // The Workbench screen opens in NTSC High Res Laced with 256 colours,
    // not in the High Res, four colours ScreenMode prefs assumes when no
    // screenmode.prefs exists. Once ENV: is assigned, and if no saved
    // prefs were copied there, a screenmode.prefs describing the screen as
    // it is goes in, so ScreenMode and IPrefs see the real mode.
    static void seed_screenmode_prefs(Dos& d) {
        constexpr char kPath[] = "ENV:Sys/screenmode.prefs";
        const u32 saved_error = d.last_error();
        if (d.examine(kPath).kind != Dos::TargetKind::Missing) {
            d.set_last_error(saved_error);
            return;
        }
        // FORM PREF: a PRHD header and a SCRM chunk (struct
        // ScreenModePrefs: four reserved longs, DisplayID, Width, Height,
        // Depth, Control). Width and Height ~0 are the mode's standard size.
        constexpr u32 kDisplayId = 0x00019004;
        constexpr u16 kStandard = 0xFFFF;
        constexpr u16 kDepth = 8;
        constexpr u16 kAutoScroll = 1;
        u8 data[4 + 4 + 4 + 8 + 6 + 8 + 28] = {};
        u32 at = 0;
        const auto put8 = [&](u32 v) { data[at++] = static_cast<u8>(v); };
        const auto put16 = [&](u32 v) {
            put8(v >> 8);
            put8(v);
        };
        const auto put32 = [&](u32 v) {
            put16(v >> 16);
            put16(v & 0xFFFF);
        };
        const auto id = [&](const char* four) {
            for (u32 i = 0; i < 4; ++i) {
                put8(static_cast<u8>(four[i]));
            }
        };
        id("FORM");
        put32(sizeof data - 8);
        id("PREF");
        id("PRHD");
        put32(6);
        at += 6;
        id("SCRM");
        put32(28);
        at += 16;
        put32(kDisplayId);
        put16(kStandard);
        put16(kStandard);
        put16(kDepth);
        put16(kAutoScroll);
        u32 error = 0;
        if (!d.write_file(kPath, data, sizeof data, error) && error == ERROR_DIR_NOT_FOUND) {
            // ENV: without a Sys drawer: make it, as the Startup-Sequence would.
            Bus b(*d.m_);
            u8 vol = Dos::kVolDf0;
            char resolved[Dos::kMaxPath];
            u32 parent_node = RamFs::kNone;
            u32 sys_node = RamFs::kNone;
            char parent[Dos::kMaxPath];
            const char* leaf = nullptr;
            if (resolve(d, b, "ENV:Sys", vol, resolved, error) && vol == Dos::kVolRam) {
                split_parent_and_leaf(resolved, parent, leaf);
                if (d.ram_.find_path(parent, parent_node) == 0 &&
                    d.ram_.create_dir(parent_node, leaf, sys_node) == 0) {
                    d.write_file(kPath, data, sizeof data, error);
                }
            }
        }
        d.set_last_error(saved_error);
    }

    static void assign_path_impl(Dos& d, Machine& m, u32 type) {
        Bus b(m);
        char name[32];
        if (!read_assign_name(d, b, m.cpu.d[1], name)) {
            return;
        }
        const u32 path_addr = m.cpu.d[2];
        if (path_addr == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        char path[Dos::kMaxPath];
        if (!b.string(path_addr, path, sizeof path)) {
            if (b.ok()) {
                fail(d, b, ERROR_INVALID_COMPONENT_NAME, DOSFALSE);
            }
            return;
        }
        const u32 name_len = length_of(name);
        LockSet locks(*d.exec_);
        if (!take_dos_list(d, true, locks)) {
            return;
        }
        if (is_volume_or_device(d, name, name_len)) {
            fail(d, b, ERROR_OBJECT_EXISTS, DOSFALSE);
            return;
        }
        Dos::AssignEntry* existing = find_assign(d, name, name_len);
        Dos::AssignEntry* target = existing;
        if (target == nullptr) {
            target = d.assigns_.add();
            if (target == nullptr) {
                table_full(d, b, "assign", Dos::kMaxAssigns);
                return;
            }
        }
        Dos::AssignEntry& e = *target;
        const Dos::AssignEntry saved = e;
        e.type = type;
        copy_cstr(e.name, name, sizeof e.name);
        e.dir_count = 0;
        copy_cstr(e.path, path, sizeof e.path);
        if (!build_assign_node(d, b, e)) {
            if (existing != nullptr) {
                e = saved;
            } else {
                d.assigns_.remove(&e);
            }
            fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
            return;
        }
        if (existing != nullptr) {
            for (u32 i = 0; i < saved.dir_count; ++i) {
                release_lock(d, saved.locks[i]);
            }
        }
        relink_dos_list(d, b);
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    static void assign_late(void* ctx, Machine& m) {
        assign_path_impl(of(ctx), m, DLT_LATE);
    }

    static void assign_path(void* ctx, Machine& m) {
        assign_path_impl(of(ctx), m, DLT_NONBINDING);
    }

    static void assign_add(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        char name[32];
        if (!read_assign_name(d, b, m.cpu.d[1], name)) {
            return;
        }
        const u32 lock_bptr = m.cpu.d[2];
        LockSet locks(*d.exec_);
        if (!take_dos_list(d, false, locks)) {
            return;
        }
        const Dos::LockSlot* slot = find_lock_slot(d, lock_bptr);
        if (slot == nullptr) {
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            return;
        }
        if (!slot->entry.is_dir) {
            fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
            return;
        }
        Dos::AssignEntry* found = find_assign(d, name, length_of(name));
        if (found == nullptr) {
            fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
            return;
        }
        Dos::AssignEntry& e = *found;
        if (e.type == DLT_LATE) {
            u32 error = 0;
            if (!resolve_late_assign(d, b, e, error, 1)) {
                if (b.ok()) {
                    fail(d, b, error, DOSFALSE);
                }
                return;
            }
        }
        if (e.type != DLT_DIRECTORY) {
            fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
            return;
        }
        for (u32 i = 0; i < e.dir_count; ++i) {
            if (e.locks[i] == lock_bptr) {
                native::set_result(m, DOSTRUE);
                return;
            }
        }
        if (e.dir_count >= Dos::kMaxAssignDirs) {
            table_full(d, b, "assign directory", Dos::kMaxAssignDirs);
            return;
        }
        e.locks[e.dir_count++] = lock_bptr;
        if (!build_assign_node(d, b, e)) {
            --e.dir_count;
            fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
            return;
        }
        const i64 user_lock = lock_slot(d, lock_bptr);
        if (user_lock >= 0) {
            d.lock_slots_[user_lock].owner = 0;
        }
        relink_dos_list(d, b);
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    static void rem_assign_list(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        char name[32];
        if (!read_assign_name(d, b, m.cpu.d[1], name)) {
            return;
        }
        LockSet locks(*d.exec_);
        if (!take_dos_list(d, true, locks)) {
            return;
        }
        const Dos::LockSlot* target = find_lock_slot(d, m.cpu.d[2]);
        if (target == nullptr) {
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            return;
        }
        const u32 target_key = target->entry.header_block;
        const u8 target_vol = target->entry.volume;
        Dos::AssignEntry* found = find_assign(d, name, length_of(name));
        if (found == nullptr) {
            fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
            return;
        }
        Dos::AssignEntry& e = *found;
        if (e.type != DLT_DIRECTORY) {
            fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
            return;
        }
        i64 match = -1;
        for (u32 i = 0; i < e.dir_count; ++i) {
            const Dos::LockSlot* s = find_lock_slot(d, e.locks[i]);
            if (s != nullptr && s->entry.volume == target_vol &&
                s->entry.header_block == target_key) {
                match = static_cast<i64>(i);
                break;
            }
        }
        if (match < 0) {
            fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
            return;
        }
        const u32 removed_lock = e.locks[match];
        if (e.dir_count == 1) {
            release_lock(d, removed_lock);
            if (e.node != 0) {
                d.exec_->free_mem(e.node, e.node_bytes);
            }
            d.assigns_.remove(&e);
            relink_dos_list(d, b);
            if (b.ok()) {
                native::set_result(m, DOSTRUE);
            }
            return;
        }
        const Dos::AssignEntry saved = e;
        for (u32 i = static_cast<u32>(match); i + 1 < e.dir_count; ++i) {
            e.locks[i] = e.locks[i + 1];
        }
        --e.dir_count;
        if (!build_assign_node(d, b, e)) {
            e = saved;
            fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
            return;
        }
        release_lock(d, removed_lock);
        relink_dos_list(d, b);
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    static void free_dev_proc_ptr(Dos& d, Bus& b, u32 dvp) {
        if (dvp == 0) {
            return;
        }
        const u32 flags = b.r32(dvp + dvp_Flags);
        const u32 lock = b.r32(dvp + dvp_Lock);
        if (!b.ok()) {
            return;
        }
        if ((flags & DVPF_UNLOCK) != 0 && lock != 0) {
            release_lock(d, lock);
        }
        d.exec_->free_mem(native::guest_address(b.machine(), dvp), DevProc_SIZEOF);
    }

    static void free_device_proc(void* ctx, Machine& m) {
        Bus b(m);
        free_dev_proc_ptr(of(ctx), b, m.cpu.d[1]);
    }

    // DeviceProc(name D1): the old call. The port of the handler for the
    // name, 0 for none; for a name in an assign IoErr is the assign's lock,
    // else 0. D2 goes back as the caller had it once GetDeviceProc has
    // taken it as no previous entry.
    static void device_proc(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 saved_d2 = m.cpu.d[2];
        m.cpu.d[2] = 0;
        get_device_proc(ctx, m);
        m.cpu.d[2] = saved_d2;
        const u32 dvp = m.cpu.d[0];
        if (dvp == 0 || !b.ok()) {
            native::set_result(m, 0);
            return;
        }
        const u32 port = b.r32(dvp + dvp_Port);
        const u32 flags = b.r32(dvp + dvp_Flags);
        const u32 lock = b.r32(dvp + dvp_Lock);
        const bool keep_lock = (flags & DVPF_ASSIGN) != 0 && (flags & DVPF_UNLOCK) == 0;
        free_dev_proc_ptr(d, b, dvp);
        if (!b.ok()) {
            return;
        }
        set_io_err(d, b, keep_lock ? lock : 0);
        native::set_result(m, port);
    }

    static void get_device_proc(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        Dos::ProcContext& p = d.cur();
        const u32 last = m.cpu.d[2];
        if (last != 0) {
            const u32 flags = b.r32(last + dvp_Flags);
            const u32 lock = b.r32(last + dvp_Lock);
            const u32 dev_node = b.r32(last + dvp_DevNode);
            if (!b.ok()) {
                return;
            }
            if ((flags & DVPF_ASSIGN) != 0) {
                for (const Dos::AssignEntry& e : d.assigns_) {
                    if (e.node != dev_node || e.type != DLT_DIRECTORY) {
                        continue;
                    }
                    for (u32 k = 0; k + 1 < e.dir_count; ++k) {
                        if (e.locks[k] == lock) {
                            const Dos::LockSlot* next_slot = find_lock_slot(d, e.locks[k + 1]);
                            const u8 next_vol =
                                next_slot != nullptr ? next_slot->entry.volume : Dos::kVolDf0;
                            b.w32(last + dvp_Port, port_for_volume(d, next_vol));
                            b.w32(last + dvp_Lock, e.locks[k + 1]);
                            if (b.ok()) {
                                native::set_result(m, last);
                            }
                            return;
                        }
                    }
                    break;
                }
            }
            free_dev_proc_ptr(d, b, last);
            if (b.ok()) {
                fail(d, b, ERROR_NO_MORE_ENTRIES, 0);
            }
            return;
        }
        if (m.cpu.d[1] == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, 0);
            return;
        }
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            if (b.ok()) {
                native::set_result(m, 0);
            }
            return;
        }
        u32 colon = 0;
        while (name[colon] != '\0' && name[colon] != ':') {
            ++colon;
        }
        u32 dvp_port = d.port_[0];
        u32 dvp_lock = 0;
        u32 dvp_flags = 0;
        u32 dvp_node = 0;
        if (name[colon] != ':') {
            const u32 current = b.r32(p.process + pr_CurrentDir);
            if (!b.ok()) {
                return;
            }
            u8 cur_vol = d.boot_vol_;
            if (current != 0) {
                const Dos::LockSlot* slot = find_lock_slot(d, current);
                if (slot == nullptr) {
                    fail(d, b, ERROR_INVALID_LOCK, 0);
                    return;
                }
                cur_vol = slot->entry.volume;
            }
            dvp_port = port_for_volume(d, cur_vol);
            dvp_lock = current;
            dvp_node = volume_node(d, cur_vol);
        } else if (is_console(name)) {
            fail(d, b, ERROR_DEVICE_NOT_MOUNTED, 0);
            return;
        } else if (is_con_name(name)) {
            fail(d, b, ERROR_ACTION_NOT_KNOWN, 0);
            return;
        } else if (colon == 0) {
            const u32 current = b.r32(p.process + pr_CurrentDir);
            if (!b.ok()) {
                return;
            }
            u8 cur_vol = d.boot_vol_;
            if (current != 0) {
                const Dos::LockSlot* slot = find_lock_slot(d, current);
                if (slot == nullptr) {
                    fail(d, b, ERROR_INVALID_LOCK, 0);
                    return;
                }
                cur_vol = slot->entry.volume;
            }
            dvp_port = port_for_volume(d, cur_vol);
            dvp_node = volume_node(d, cur_vol);
        } else if (u8 drive = 0; drive_of_volume(d, name, colon, drive)) {
            dvp_port = d.port_[drive];
            dvp_node = d.volume_node_[drive];
        } else if (drive_of_device(d, name, colon, drive)) {
            dvp_port = d.port_[drive];
            dvp_node = d.device_node_[drive];
        } else if (same_name(name, colon, "Ram Disk")) {
            dvp_port = d.ram_port_;
            dvp_node = d.ram_volume_node_;
        } else if (same_name(name, colon, "RAM")) {
            dvp_port = d.ram_port_;
            dvp_node = d.ram_device_node_;
        } else if (find_assign(d, name, colon) == nullptr && same_name(name, colon, kRomFontsName)) {
            // No file system port serves the ROM's FONTS:, so the lock on
            // its directory tells whoever sends packets where they go.
            if (!alloc_assign_lock(d, b, "", rom_fonts_root(), dvp_lock)) {
                fail(d, b, ERROR_NO_FREE_STORE, 0);
                return;
            }
            dvp_port = port_for_volume(d, Dos::kVolRomFonts);
            dvp_flags = DVPF_UNLOCK;
        } else {
            Dos::AssignEntry* found = find_assign(d, name, colon);
            if (found == nullptr) {
                fail(d, b, ERROR_DEVICE_NOT_MOUNTED, 0);
                return;
            }
            Dos::AssignEntry& e = *found;
            if (e.type == DLT_LATE) {
                u32 error = 0;
                if (!resolve_late_assign(d, b, e, error, 1)) {
                    if (b.ok()) {
                        fail(d, b, error, 0);
                    }
                    return;
                }
            }
            // A late assign that could not bind is followed as nonbinding.
            if (e.type == DLT_NONBINDING || e.type == DLT_LATE) {
                u8 vol = Dos::kVolDf0;
                char resolved[Dos::kMaxPath];
                u32 error = 0;
                if (!resolve(d, b, e.path, vol, resolved, error, 1)) {
                    if (b.ok()) {
                        fail(d, b, error, 0);
                    }
                    return;
                }
                DirEntry entry{};
                const u32 err = fs_find(d, vol, resolved, entry);
                if (err != 0) {
                    fail(d, b, err, 0);
                    return;
                }
                if (!entry.is_dir) {
                    fail(d, b, ERROR_OBJECT_WRONG_TYPE, 0);
                    return;
                }
                if (!alloc_assign_lock(d, b, resolved, entry, dvp_lock)) {
                    const u32 lock_err = (entry.volume == Dos::kVolRam && entry.header_block > 0 &&
                                          ram_node_busy(d, entry.header_block - 1, false))
                                             ? ERROR_OBJECT_IN_USE
                                             : ERROR_NO_FREE_STORE;
                    fail(d, b, lock_err, 0);
                    return;
                }
                dvp_port = port_for_volume(d, vol);
                dvp_flags = DVPF_ASSIGN | DVPF_UNLOCK;
                dvp_node = e.node;
            } else {
                dvp_lock = e.locks[0];
                const Dos::LockSlot* slot = find_lock_slot(d, dvp_lock);
                dvp_port = port_for_volume(d, slot != nullptr ? slot->entry.volume : Dos::kVolDf0);
                dvp_flags = DVPF_ASSIGN;
                dvp_node = e.node;
            }
        }
        const u32 dvp = d.exec_->alloc_mem(DevProc_SIZEOF, MEMF_PUBLIC | MEMF_CLEAR);
        if (dvp == 0) {
            if ((dvp_flags & DVPF_UNLOCK) != 0) {
                release_lock(d, dvp_lock);
            }
            fail(d, b, ERROR_NO_FREE_STORE, 0);
            return;
        }
        b.w32(dvp + dvp_Port, dvp_port);
        b.w32(dvp + dvp_Lock, dvp_lock);
        b.w32(dvp + dvp_Flags, dvp_flags);
        b.w32(dvp + dvp_DevNode, dvp_node);
        if (!b.ok()) {
            if ((dvp_flags & DVPF_UNLOCK) != 0) {
                release_lock(d, dvp_lock);
            }
            d.exec_->free_mem(dvp, DevProc_SIZEOF);
            return;
        }
        native::set_result(m, dvp);
    }

    static u32 dos_list_head(const Dos& d) { return d.block_ + kInfoAt + di_DevInfo; }

    static bool dos_type_matches(u32 type, u32 flags) {
        switch (type) {
        case DLT_DEVICE: return (flags & LDF_DEVICES) != 0;
        case DLT_VOLUME: return (flags & LDF_VOLUMES) != 0;
        case DLT_DIRECTORY:
        case DLT_LATE:
        case DLT_NONBINDING: return (flags & LDF_ASSIGNS) != 0;
        default: return false;
        }
    }

    static u32 step_dos_entry(Bus& b, u32 dlist, u32 flags) {
        if (dlist == 0) {
            return 0;
        }
        u32 cur = dlist;
        for (u32 n = 0; n < kMaxDosEntries; ++n) {
            const u32 next_bptr = b.r32(cur + dol_Next);
            if (!b.ok() || next_bptr == 0) {
                return 0;
            }
            cur = next_bptr << 2;
            const u32 type = b.r32(cur + dol_Type);
            if (!b.ok()) {
                return 0;
            }
            if (dos_type_matches(type, flags)) {
                return cur;
            }
        }
        LogLine().text("dos: DosList has no end").send();
        return 0;
    }

    // LockDosList(flags D1) and AttemptLockDosList(flags D1): the list's
    // semaphores, all of them or none, shared unless the flags ask to write;
    // the list's head for NextDosEntry, or 0.
    static void take_list_lock(void* ctx, Machine& m, bool wait) {
        Dos& d = of(ctx);
        const u32 flags = m.cpu.d[1];
        u32 semaphores[3];
        const u32 count = dos_list_semaphores(d, flags, semaphores);
        LockSet locks(*d.exec_);
        for (u32 i = 0; i < count; ++i) {
            locks.add(semaphores[i], (flags & LDF_WRITE) == 0);
        }
        if (!(wait ? locks.obtain() : locks.attempt())) {
            native::set_result(m, 0);
            return;
        }
        locks.keep();
        native::set_result(m, dos_list_head(d));
    }

    static void lock_dos_list(void* ctx, Machine& m) { take_list_lock(ctx, m, true); }

    static void attempt_lock_dos_list(void* ctx, Machine& m) { take_list_lock(ctx, m, false); }

    // UnLockDosList(flags D1): what the caller holds of the flags' locks.
    static void unlock_dos_list(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        u32 semaphores[3];
        const u32 count = dos_list_semaphores(d, m.cpu.d[1], semaphores);
        for (u32 i = 0; i < count; ++i) {
            d.exec_->release_semaphore(semaphores[i]);
        }
    }

    static void next_dos_entry(void*, Machine& m) {
        Bus b(m);
        const u32 next = step_dos_entry(b, m.cpu.d[1], m.cpu.d[2]);
        if (b.ok()) {
            native::set_result(m, next);
        }
    }

    // The bytes of a node MakeDosEntry made: the DosList and its name.
    static u32 made_entry_bytes(Bus& b, u32 node) {
        const u32 bstr = b.r32(node + dol_Name) << 2;
        const u32 len = b.r8(bstr);
        return DosList_SIZEOF + align4(1 + len + 1);
    }

    // MakeDosEntry(name D1, type D2): a DosList node of the type with a
    // copy of the name as its BSTR; 0 with no memory.
    static void make_dos_entry(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        char name[kMaxName];
        if (m.cpu.d[1] == 0 || !b.string(m.cpu.d[1], name, sizeof name)) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, 0);
            return;
        }
        const u32 len = length_of(name);
        const u32 total = DosList_SIZEOF + align4(1 + len + 1);
        const u32 node = d.exec_->alloc_mem(total, MEMF_PUBLIC | MEMF_CLEAR);
        if (node == 0) {
            fail(d, b, ERROR_NO_FREE_STORE, 0);
            return;
        }
        put_bstr(b, node + DosList_SIZEOF, name, kMaxName);
        b.w32(node + dol_Type, m.cpu.d[2]);
        b.w32(node + dol_Name, (node + DosList_SIZEOF) >> 2);
        if (b.ok()) {
            native::set_result(m, node);
        }
    }

    static void forget_user_entry(Dos& d, Bus& b, u32 node) {
        Dos::UserEntry* e =
            d.user_entries_.find_if([node](const Dos::UserEntry& u) { return u.node == node; });
        if (e != nullptr) {
            d.user_entries_.remove(e);
            relink_dos_list(d, b);
        }
    }

    // AddDosEntry(dlist D1): puts the node in the list.
    static void add_dos_entry(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 node = native::guest_address(m, m.cpu.d[1]);
        if (node == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        LockSet locks(*d.exec_);
        if (!take_dos_list(d, false, locks)) {
            return;
        }
        if (d.user_entries_.find_if([node](const Dos::UserEntry& u) { return u.node == node; }) !=
            nullptr) {
            fail(d, b, ERROR_OBJECT_EXISTS, DOSFALSE);
            return;
        }
        Dos::UserEntry* e = d.user_entries_.add();
        if (e == nullptr) {
            fail(d, b, ERROR_NO_FREE_STORE, DOSFALSE);
            return;
        }
        e->node = node;
        b.w32(node + dol_Next, 0);
        relink_dos_list(d, b);
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    // RemDosEntry(dlist D1): takes a node AddDosEntry put in out again.
    static void rem_dos_entry(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 node = native::guest_address(m, m.cpu.d[1]);
        LockSet locks(*d.exec_);
        if (!take_dos_list(d, true, locks)) {
            return;
        }
        if (d.user_entries_.find_if([node](const Dos::UserEntry& u) { return u.node == node; }) ==
            nullptr) {
            fail(d, b, ERROR_OBJECT_NOT_FOUND, DOSFALSE);
            return;
        }
        forget_user_entry(d, b, node);
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    // FreeDosEntry(dlist D1): gives a MakeDosEntry node back.
    static void free_dos_entry(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 node = native::guest_address(m, m.cpu.d[1]);
        if (node == 0) {
            return;
        }
        LockSet locks(*d.exec_);
        if (d.user_entries_.find_if([node](const Dos::UserEntry& u) { return u.node == node; }) !=
                nullptr &&
            !take_dos_list(d, true, locks)) {
            return;
        }
        forget_user_entry(d, b, node);
        const u32 bytes = made_entry_bytes(b, node);
        if (b.ok()) {
            d.exec_->free_mem(node, bytes);
        }
    }

    // AddBuffers(name D1, number D2): changes the cache of the drive the
    // name tells by number buffers, never below one; the new total is in
    // IoErr.
    static void add_buffers(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        u32 colon = 0;
        while (name[colon] != '\0' && name[colon] != ':') {
            ++colon;
        }
        u8 drive = 0;
        if (name[colon] != ':' || (!drive_of_device(d, name, colon, drive) &&
                                   !drive_of_volume(d, name, colon, drive))) {
            fail(d, b, ERROR_DEVICE_NOT_MOUNTED, DOSFALSE);
            return;
        }
        const i32 total = static_cast<i32>(d.buffers_[drive]) + static_cast<i32>(m.cpu.d[2]);
        d.buffers_[drive] = total < 1 ? 1u : static_cast<u32>(total);
        set_io_err(d, b, d.buffers_[drive]);
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    // Gives the volume of a drive a new name, on the disk and in the list;
    // the caller holds the list's locks. Returns the IoErr code. Another
    // volume or device with the name refuses it, the case of its own name
    // alone may change.
    static u32 relabel_drive(Dos& d, Bus& b, u8 drive, const char* name) {
        if (!is_drive(drive) || !writable_disk(d, drive)) {
            return ERROR_DISK_WRITE_PROTECTED;
        }
        const u32 len = length_of(name);
        for (u32 i = 0; i < len; ++i) {
            if (name[i] == ':' || name[i] == '/') {
                return ERROR_INVALID_COMPONENT_NAME;
            }
        }
        if (len == 0 || len > amiga_fs_detail::name_max) {
            return ERROR_INVALID_COMPONENT_NAME;
        }
        if (!same_name(name, len, d.drives_[drive].volume.name) &&
            is_volume_or_device(d, name, len)) {
            return ERROR_OBJECT_EXISTS;
        }
        const FsError result = adf_relabel(d.drives_[drive].volume, name, amiga_now(d));
        const u32 code = finish_write(d, drive, result);
        if (result != FsError::Ok) {
            return code;
        }
        for (u32 i = 0; i <= len; ++i) {
            d.drives_[drive].volume.name[i] = name[i];
        }
        d.write_volume_node(b, drive);
        ++d.names_changed_;
        return code;
    }

    // Relabel(drive D1, new name D2): the volume the drive's device or
    // volume name tells is renamed, the name given without its colon.
    static void relabel(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        char drive_name[kMaxName];
        char new_name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], drive_name) || !read_name(d, b, m.cpu.d[2], new_name)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        u32 colon = 0;
        while (drive_name[colon] != '\0' && drive_name[colon] != ':') {
            ++colon;
        }
        LockSet locks(*d.exec_);
        if (!take_dos_list(d, true, locks)) {
            return;
        }
        u8 drive = 0;
        if (drive_name[colon] != ':' || (!drive_of_device(d, drive_name, colon, drive) &&
                                         !drive_of_volume(d, drive_name, colon, drive))) {
            fail(d, b, ERROR_DEVICE_NOT_MOUNTED, DOSFALSE);
            return;
        }
        const u32 err = relabel_drive(d, b, drive, new_name);
        if (err != 0) {
            fail(d, b, err, DOSFALSE);
            return;
        }
        set_io_err(d, b, 0);
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    // Holds the disk of a drive out of use, so that it reads as no disk, or
    // takes it in again: a disk tool may have made anything of it meanwhile,
    // so it is read from the start. A disk that is no DOS disk then reads
    // as one. False when the disk could not be changed.
    static bool inhibit_drive(Dos& d, u8 drive, bool on) {
        Dos::Drive& held = d.drives_[drive];
        if (on == held.inhibited) {
            return true;
        }
        if (on) {
            if (!held.has_disk) {
                return true;
            }
            const AdfVolume kept = held.volume;
            if (!d.swap_disk(drive, nullptr, false)) {
                return false;
            }
            held.held = kept;
            held.inhibited = true;
            return true;
        }
        const AdfVolume was = held.held;
        AdfVolume fresh{};
        const FsError result =
            was.image != nullptr
                ? adf_mount(was.image, static_cast<usize>(was.block_count) * 512, fresh)
                : adf_mount_partition(was.source, was.first_block, was.block_count,
                                      was.reserved, fresh);
        const bool mounted = result == FsError::Ok;
        if (!d.swap_disk(drive, mounted ? &fresh : nullptr, !mounted)) {
            return false;
        }
        held.held = AdfVolume{};
        return true;
    }

    // Inhibit(name D1, state D2): the drive the device or volume name tells
    // is held out of use for TRUE and taken in again for FALSE.
    static void inhibit(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        u32 colon = 0;
        while (name[colon] != '\0' && name[colon] != ':') {
            ++colon;
        }
        u8 drive = 0;
        if (name[colon] != ':' || (!drive_of_device(d, name, colon, drive) &&
                                   !drive_of_volume(d, name, colon, drive))) {
            fail(d, b, ERROR_DEVICE_NOT_MOUNTED, DOSFALSE);
            return;
        }
        if (!inhibit_drive(d, drive, m.cpu.d[2] != 0)) {
            fail(d, b, ERROR_OBJECT_IN_USE, DOSFALSE);
            return;
        }
        set_io_err(d, b, 0);
        if (b.ok()) {
            native::set_result(m, DOSTRUE);
        }
    }

    static void find_dos_entry(void*, Machine& m) {
        Bus b(m);
        u32 cur = m.cpu.d[1];
        const u32 name_addr = m.cpu.d[2];
        const u32 flags = m.cpu.d[3];
        if (cur == 0 || name_addr == 0) {
            native::set_result(m, 0);
            return;
        }
        char target[kMaxName];
        if (!b.string(name_addr, target, sizeof target)) {
            if (b.ok()) {
                native::set_result(m, 0);
            }
            return;
        }
        for (u32 n = 0; n < kMaxDosEntries; ++n) {
            cur = step_dos_entry(b, cur, flags);
            if (!b.ok() || cur == 0) {
                break;
            }
            const u32 bstr_bptr = b.r32(cur + dol_Name);
            if (!b.ok()) {
                return;
            }
            if (bstr_bptr == 0) {
                continue;
            }
            const u32 bstr = bstr_bptr << 2;
            const u32 len = b.r8(bstr);
            if (!b.ok()) {
                return;
            }
            if (len >= kMaxName) {
                continue;
            }
            char entry_name[kMaxName];
            for (u32 i = 0; i < len; ++i) {
                entry_name[i] = static_cast<char>(b.r8(bstr + 1 + i));
            }
            if (!b.ok()) {
                return;
            }
            if (same_name(entry_name, len, target)) {
                native::set_result(m, cur);
                return;
            }
        }
        if (b.ok()) {
            native::set_result(m, 0);
        }
    }

    // Fills a FileInfoBlock from an entry and its metadata.
    // A filesystem answers an examine packet with BCPL strings: the name
    // and comment in the FileInfoBlock get their length in front.
    static void fib_to_bstrs(Bus& b, u32 fib) {
        const u32 fields[] = {fib_FileName, fib_Comment};
        const u32 room[] = {107, 79};
        for (u32 f = 0; f < 2; ++f) {
            const u32 at = fib + fields[f];
            u32 length = 0;
            while (length < room[f] && b.r8(at + length) != 0) {
                ++length;
            }
            for (u32 i = length; i > 0; --i) {
                b.w8(at + i, b.r8(at + i - 1));
            }
            b.w8(at, length);
        }
    }

    static bool fill_fib(Dos& d, Bus& b, u32 fib, const DirEntry& entry) {
        FsMeta meta{};
        const u32 err = fs_meta(d, entry, meta);
        if (err != 0) {
            set_io_err(d, b, err);
            return false;
        }
        b.w32(fib + fib_DiskKey, entry.header_block);
        b.w32(fib + fib_DirEntryType, meta.type);
        u32 i = 0;
        for (; entry.name[i] != '\0' && i < 107; ++i) {
            b.w8(fib + fib_FileName + i, static_cast<u8>(entry.name[i]));
        }
        b.w8(fib + fib_FileName + i, 0);
        b.w32(fib + fib_Protection, meta.protection);
        b.w32(fib + fib_EntryType, meta.type);
        b.w32(fib + fib_Size, meta.size);
        b.w32(fib + fib_NumBlocks, meta.num_blocks);
        b.w32(fib + fib_DateStamp + ds_Days, meta.days);
        b.w32(fib + fib_DateStamp + ds_Minute, meta.minute);
        b.w32(fib + fib_DateStamp + ds_Tick, meta.tick);
        for (u32 k = 0; k < meta.comment_len; ++k) {
            b.w8(fib + fib_Comment + k, static_cast<u8>(meta.comment[k]));
        }
        b.w8(fib + fib_Comment + meta.comment_len, 0);
        b.w16(fib + fib_OwnerUID, meta.owner >> 16);
        b.w16(fib + fib_OwnerGID, meta.owner & 0xFFFF);
        return b.ok();
    }

    static bool examine_impl(Dos& d, Bus& b, u32 lock_bptr, u32 fib,
                             u8 zero_vol = kBootVolume) {
        DirEntry entry{};
        const char* path = nullptr;
        if (!lock_entry(d, b, lock_bptr, entry, path, zero_vol)) {
            native::set_result(b.machine(), DOSFALSE);
            return false;
        }
        const bool ok = fill_fib(d, b, fib, entry);
        native::set_result(b.machine(), ok ? DOSTRUE : DOSFALSE);
        return ok;
    }

    static void examine(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        examine_impl(d, b, m.cpu.d[1], m.cpu.d[2]);
    }

    static void examine_fh(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const i64 slot = handle_slot(d, m.cpu.d[1]);
        if (slot < 0) {
            fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            return;
        }
        const Dos::FileSlot& f = d.files_[slot];
        if (f.stream != Dos::Stream::File) {
            fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
            return;
        }
        const bool ok = fill_fib(d, b, m.cpu.d[2], f.entry);
        native::set_result(m, ok ? DOSTRUE : DOSFALSE);
    }

    // Finds the entry after the one with header block `after` in listing
    // order, or the first when `after` is the directory itself.
    struct NextEntry {
        u32 after;
        bool first;
        bool seen;
        bool found;
        DirEntry entry;

        static void visit(void* ctx, const DirEntry& e) {
            NextEntry& n = *static_cast<NextEntry*>(ctx);
            if (n.found) {
                return;
            }
            if (n.first || n.seen) {
                n.entry = e;
                n.found = true;
                return;
            }
            n.seen = e.header_block == n.after;
        }
    };

    static bool ex_next_impl(Dos& d, Bus& b, u32 lock_bptr, u32 fib,
                             u8 zero_vol = kBootVolume) {
        DirEntry dir{};
        const char* path = nullptr;
        if (!lock_entry(d, b, lock_bptr, dir, path, zero_vol)) {
            native::set_result(b.machine(), DOSFALSE);
            return false;
        }
        const u32 after = b.r32(fib + fib_DiskKey);
        if (!b.ok()) {
            return false;
        }
        if (!dir.is_dir) {
            fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
            return false;
        }
        const bool first = after == dir.header_block ||
                           (dir.volume == Dos::kVolRam && !is_overlay_key(after));
        NextEntry next{after, first, false, false, DirEntry{}};
        const u32 err = fs_list_from(d, dir, path, after,
                                     after == dir.header_block || after == 0,
                                     NextEntry::visit, &next);
        if (err != 0) {
            fail(d, b, err, DOSFALSE);
            return false;
        }
        if (!next.found) {
            fail(d, b, ERROR_NO_MORE_ENTRIES, DOSFALSE);
            return false;
        }
        const bool ok = fill_fib(d, b, fib, next.entry);
        native::set_result(b.machine(), ok ? DOSTRUE : DOSFALSE);
        return ok;
    }

    static void ex_next(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        ex_next_impl(d, b, m.cpu.d[1], m.cpu.d[2]);
    }

    static u32 ex_all_header_size(u32 type) {
        switch (type) {
        case ED_NAME: return 8;
        case ED_TYPE: return 12;
        case ED_SIZE: return 16;
        case ED_PROTECTION: return 20;
        case ED_DATE: return 32;
        case ED_COMMENT: return 36;
        default: return 0;
        }
    }

    // --- pattern matching and directory anchors --------------------------------

    // Reads a NUL-terminated tokenised pattern from guest memory. False if it
    // faults (b.ok() is false) or exceeds kDosPatMaxTokens bytes.
    static bool read_pattern_tokens(Bus& b, u32 addr,
                                    u8 (&tokens)[detail::kDosPatMaxTokens + 1]) {
        for (u32 i = 0; i <= detail::kDosPatMaxTokens; ++i) {
            const u32 c = b.r8(addr + i);
            if (!b.ok()) {
                return false;
            }
            tokens[i] = static_cast<u8>(c);
            if (c == 0) {
                return true;
            }
        }
        return false;
    }

    static void parse_pattern_impl(Dos& d, Machine& m, bool no_case) {
        Bus b(m);
        const u32 pat_addr = m.cpu.d[1];
        const u32 buf_addr = m.cpu.d[2];
        const u32 buflen = m.cpu.d[3];
        if (pat_addr == 0) {
            fail(d, b, ERROR_BAD_TEMPLATE, 0xFFFFFFFF);
            return;
        }
        if (buf_addr == 0 || buflen == 0 || (buflen & 0x80000000) != 0) {
            fail(d, b, ERROR_LINE_TOO_LONG, 0xFFFFFFFF);
            return;
        }
        char src[detail::kDosPatMaxPat + 1];
        if (!b.string(pat_addr, src, sizeof src)) {
            if (b.ok()) {
                fail(d, b, ERROR_LINE_TOO_LONG, 0xFFFFFFFF);
            }
            return;
        }
        u8 tokens[detail::kDosPatMaxTokens]{};
        const u32 src_len = length_of(src);
        const i32 wild = dos_parse_pattern(reinterpret_cast<const u8*>(src), src_len, tokens,
                                           sizeof tokens, no_case);
        if (wild < 0) {
            fail(d, b, ERROR_BAD_TEMPLATE, 0xFFFFFFFF);
            return;
        }
        u32 tok_len = 0;
        while (tok_len < sizeof tokens && tokens[tok_len] != '\0') {
            ++tok_len;
        }
        if (tok_len + 1 > buflen) {
            fail(d, b, ERROR_LINE_TOO_LONG, 0xFFFFFFFF);
            return;
        }
        for (u32 i = 0; i <= tok_len; ++i) {
            b.w8(buf_addr + i, tokens[i]);
        }
        if (b.ok()) {
            native::set_result(m, static_cast<u32>(wild));
        }
    }

    static void match_pattern_impl(Dos& d, Machine& m, bool no_case) {
        Bus b(m);
        const u32 pat_addr = m.cpu.d[1];
        const u32 str_addr = m.cpu.d[2];
        if (pat_addr == 0 || str_addr == 0) {
            native::set_result(m, DOSFALSE);
            return;
        }
        u8 tokens[detail::kDosPatMaxTokens + 1];
        if (!read_pattern_tokens(b, pat_addr, tokens)) {
            if (b.ok()) {
                fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
            }
            return;
        }
        char str[detail::kDosPatMaxStr + 1];
        if (!b.string(str_addr, str, sizeof str)) {
            if (b.ok()) {
                fail(d, b, ERROR_LINE_TOO_LONG, DOSFALSE);
            }
            return;
        }
        const bool matched =
            dos_match_pattern(tokens, reinterpret_cast<const u8*>(str), length_of(str), no_case);
        native::set_result(m, matched ? DOSTRUE : DOSFALSE);
    }

    static void parse_pattern(void* ctx, Machine& m) { parse_pattern_impl(of(ctx), m, false); }
    static void match_pattern(void* ctx, Machine& m) { match_pattern_impl(of(ctx), m, false); }
    static void parse_pattern_nc(void* ctx, Machine& m) { parse_pattern_impl(of(ctx), m, true); }
    static void match_pattern_nc(void* ctx, Machine& m) { match_pattern_impl(of(ctx), m, true); }

    struct MatchVisitor {
        u32 after;
        bool first;
        bool seen;
        bool found;
        const u8* tokens;
        DirEntry entry;

        static void visit(void* ctx, const DirEntry& e) {
            MatchVisitor& v = *static_cast<MatchVisitor*>(ctx);
            if (v.found) {
                return;
            }
            if (!v.first && !v.seen) {
                v.seen = e.header_block == v.after;
                return;
            }
            if (dos_match_pattern(v.tokens, reinterpret_cast<const u8*>(e.name),
                                  length_of(e.name), true)) {
                v.entry = e;
                v.found = true;
            }
        }
    };

    static Dos::AnchorSlot* find_anchor_slot(Dos& d, u32 key) {
        return d.anchors_.find_if(
            [key](const Dos::AnchorSlot& s) { return s.anchor_addr == key; });
    }

    static bool check_anchor_break(Dos& d, Bus& b, u32 anchor) {
        Dos::ProcContext& p = d.cur();
        const u32 break_bits = b.r32(anchor + ap_BreakBits);
        b.w32(anchor + ap_FoundBreak, 0);
        if (!b.ok() || break_bits == 0) {
            return false;
        }
        const u32 recvd = b.r32(p.process + TC_SIGRECVD);
        if (!b.ok()) {
            return false;
        }
        const u32 hit = recvd & break_bits;
        if (hit != 0) {
            b.w32(p.process + TC_SIGRECVD, recvd & ~hit);
            b.w32(anchor + ap_FoundBreak, hit);
            fail(d, b, ERROR_BREAK, ERROR_BREAK);
            return true;
        }
        return false;
    }

    static void join_path(const char* a, const char* b, char* out, u32 cap) {
        u32 pos = 0;
        for (u32 i = 0; a[i] != '\0' && pos + 1 < cap; ++i) {
            out[pos++] = a[i];
        }
        for (u32 i = 0; b[i] != '\0' && pos + 1 < cap; ++i) {
            out[pos++] = b[i];
        }
        out[pos] = '\0';
    }

    static bool join_volume_path(const char* parent, const char* child,
                                 char (&out)[Dos::kMaxPath]) {
        u32 pos = 0;
        for (u32 i = 0; parent[i] != '\0'; ++i) {
            if (pos + 1 >= Dos::kMaxPath) {
                return false;
            }
            out[pos++] = parent[i];
        }
        if (pos > 0 && child[0] != '\0') {
            if (pos + 1 >= Dos::kMaxPath) {
                return false;
            }
            out[pos++] = '/';
        }
        for (u32 i = 0; child[i] != '\0'; ++i) {
            if (pos + 1 >= Dos::kMaxPath) {
                return false;
            }
            out[pos++] = child[i];
        }
        out[pos] = '\0';
        return true;
    }

    static bool build_match_path(const Dos::AnchorSlot& s, u32 level_idx, const char* entry_name,
                                 char* out, u32 cap) {
        u32 pos = 0;
        auto push_char = [&](char c) -> bool {
            if (pos + 1 >= cap) {
                return false;
            }
            out[pos++] = c;
            return true;
        };
        auto push_part = [&](const char* part, bool need_sep) -> bool {
            if (part[0] == '\0') {
                return true;
            }
            if (need_sep && pos > 0 && out[pos - 1] != ':' && out[pos - 1] != '/') {
                if (!push_char('/')) {
                    return false;
                }
            }
            for (u32 i = 0; part[i] != '\0'; ++i) {
                if (!push_char(part[i])) {
                    return false;
                }
            }
            return true;
        };
        if (!push_part(s.prefix, false)) {
            return false;
        }
        for (u32 i = 1; i <= level_idx; ++i) {
            if (!push_part(s.levels[i].dir_label, true)) {
                return false;
            }
        }
        if (!push_part(entry_name, true)) {
            return false;
        }
        out[pos] = '\0';
        return true;
    }

    static bool write_anchor_match(Dos& d, Bus& b, u32 anchor, const char* full_path,
                                   const DirEntry& entry) {
        const u32 ap_len = b.r16(anchor + ap_Strlen);
        if (!b.ok()) {
            return false;
        }
        if ((ap_len & 0x8000u) == 0 && ap_len > 0) {
            const u32 len = length_of(full_path);
            if (len + 1 > ap_len) {
                fail(d, b, ERROR_BUFFER_OVERFLOW, ERROR_BUFFER_OVERFLOW);
                return false;
            }
            put_string(b, anchor + ap_Buf, full_path);
        }
        if (!fill_fib(d, b, anchor + ap_Info, entry)) {
            if (b.ok()) {
                const u32 err = b.r32(d.cur().process + pr_Result2);
                native::set_result(b.machine(), err);
            }
            return false;
        }
        return b.ok();
    }

    static bool alloc_achain_node(Dos& d, Bus& b, u32 parent_chain, const char* dir_path,
                                  const DirEntry& dir_entry, u8 an_flags, const char* label,
                                  Dos::AnchorLevel& lvl, bool& oom) {
        oom = false;
        u32 lock_bptr = 0;
        if (!alloc_user_lock(d, b, dir_path, dir_entry, SHARED_LOCK, lock_bptr)) {
            oom = b.ok() && b.r32(d.cur().process + pr_Result2) == ERROR_NO_FREE_STORE;
            return false;
        }
        const u32 label_len = length_of(label);
        const u32 bytes = an_String + label_len + 1;
        const u32 chain = d.exec_->alloc_mem(bytes, MEMF_PUBLIC | MEMF_CLEAR);
        if (chain == 0) {
            free_user_lock(d, lock_bptr);
            oom = true;
            return false;
        }
        b.w32(chain + an_Child, 0);
        b.w32(chain + an_Parent, parent_chain);
        b.w32(chain + an_Lock, lock_bptr);
        if (!fill_fib(d, b, chain + an_Info, dir_entry)) {
            d.exec_->free_mem(chain, bytes);
            free_user_lock(d, lock_bptr);
            return false;
        }
        b.w8(chain + an_Flags, an_flags);
        put_string(b, chain + an_String, label);
        if (!b.ok()) {
            d.exec_->free_mem(chain, bytes);
            free_user_lock(d, lock_bptr);
            return false;
        }
        lvl.chain_addr = chain;
        lvl.chain_bytes = bytes;
        lvl.lock_bptr = lock_bptr;
        lvl.dir = dir_entry;
        copy_cstr(lvl.dir_path, dir_path, Dos::kMaxPath);
        copy_cstr(lvl.dir_label, label, sizeof lvl.dir_label);
        lvl.after = 0;
        lvl.first = true;
        lvl.exhausted = false;
        return true;
    }

    static void free_achain_level(Dos& d, Dos::AnchorLevel& lvl) {
        free_user_lock(d, lvl.lock_bptr);
        if (lvl.chain_addr != 0) {
            d.exec_->free_mem(lvl.chain_addr, lvl.chain_bytes);
        }
        lvl.chain_addr = 0;
        lvl.chain_bytes = 0;
        lvl.lock_bptr = 0;
    }

    static void release_anchor_slot(Dos& d, Dos::AnchorSlot& s) {
        for (u32 i = 0; i < s.depth && i < Dos::kMaxAnchorDepth; ++i) {
            free_achain_level(d, s.levels[i]);
        }
        s.depth = 0;
    }

    static void cleanup_anchor(Dos& d, Bus& b, Dos::AnchorSlot* slot, u32 anchor) {
        release_anchor_slot(d, *slot);
        d.anchors_.remove(slot);
        if (anchor != 0) {
            b.w32(anchor + ap_Base, 0);
            b.w32(anchor + ap_Current, 0);
        }
    }

    static void fail_achain_alloc(Dos& d, Bus& b, u32 anchor, u8 flags, bool oom) {
        if (!b.ok()) {
            return;
        }
        if (oom) {
            b.w8(anchor + ap_Flags, static_cast<u8>(flags | APF_NOMEMERR));
            fail(d, b, ERROR_NO_FREE_STORE, ERROR_NO_FREE_STORE);
        } else {
            const u32 err = b.r32(d.cur().process + pr_Result2);
            native::set_result(b.machine(), err);
        }
    }

    static void match_first(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 pat_addr = m.cpu.d[1];
        const u32 anchor = m.cpu.d[2];
        if (pat_addr == 0 || anchor == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, ERROR_REQUIRED_ARG_MISSING);
            return;
        }
        const u32 raw_flags = b.r8(anchor + ap_Flags);
        if (!b.ok()) {
            return;
        }
        const u32 key = native::guest_address(m, anchor);
        if (Dos::AnchorSlot* existing = find_anchor_slot(d, key); existing != nullptr) {
            cleanup_anchor(d, b, existing, anchor);
        }
        b.w32(anchor + ap_Base, 0);
        b.w32(anchor + ap_Current, 0);
        if (check_anchor_break(d, b, anchor) || !b.ok()) {
            return;
        }
        char pat_str[detail::kDosPatMaxPat + 1];
        if (!b.string(pat_addr, pat_str, sizeof pat_str)) {
            if (b.ok()) {
                fail(d, b, ERROR_LINE_TOO_LONG, ERROR_LINE_TOO_LONG);
            }
            return;
        }
        const u32 pat_len = length_of(pat_str);
        u32 split = 0;
        for (u32 i = 0; i < pat_len; ++i) {
            if (pat_str[i] == '/' || pat_str[i] == ':') {
                split = i + 1;
            }
        }
        char prefix[detail::kDosPatMaxPat + 1];
        for (u32 i = 0; i < split; ++i) {
            prefix[i] = pat_str[i];
        }
        prefix[split] = '\0';
        const char* leaf = pat_str + split;
        const u32 leaf_len = pat_len - split;

        u8 tokens[detail::kDosPatMaxTokens + 1]{};
        const i32 wild = dos_parse_pattern(reinterpret_cast<const u8*>(leaf), leaf_len, tokens,
                                           sizeof tokens, true);
        if (wild < 0) {
            fail(d, b, ERROR_BAD_TEMPLATE, ERROR_BAD_TEMPLATE);
            return;
        }
        u8 flags = static_cast<u8>(raw_flags & ~(APF_DODIR | APF_DIDDIR | APF_NOMEMERR |
                                                APF_DirChanged | APF_ITSWILD));
        if (wild > 0) {
            flags |= static_cast<u8>(APF_ITSWILD);
        }
        b.w8(anchor + ap_Flags, flags);
        if (!b.ok()) {
            return;
        }

        Dos::AnchorSlot* slot = d.anchors_.add();
        if (slot == nullptr) {
            LogLine().text("dos: anchor table full, ").dec(Dos::kMaxAnchors)
                .text(" entries in use").send();
            fail(d, b, ERROR_NO_FREE_STORE, ERROR_NO_FREE_STORE);
            return;
        }

        Dos::AnchorSlot& s = *slot;
        copy_cstr(s.prefix, prefix, sizeof s.prefix);

        if (wild == 0) {
            char lookup[detail::kDosPatMaxPat + 1];
            if (leaf_len == 0) {
                copy_cstr(lookup, pat_str, sizeof lookup);
            } else {
                join_path(prefix, reinterpret_cast<const char*>(tokens), lookup, sizeof lookup);
            }
            u8 vol = Dos::kVolDf0;
            char resolved[Dos::kMaxPath];
            DirEntry entry{};
            u32 error = 0;
            if (!locate(d, b, lookup, vol, resolved, entry, error)) {
                if (b.ok()) {
                    fail(d, b, error, error);
                }
                cleanup_anchor(d, b, slot, anchor);
                return;
            }
            char parent_path[Dos::kMaxPath];
            parent_path_of(resolved, parent_path);
            DirEntry parent_entry{};
            const u32 p_err = fs_find(d, vol, parent_path, parent_entry);
            if (p_err != 0) {
                cleanup_anchor(d, b, slot, anchor);
                fail(d, b, p_err, p_err);
                return;
            }
            bool oom = false;
            const u8 an_flags = static_cast<u8>(DDF_ExaminedBit | DDF_Single);
            if (!alloc_achain_node(d, b, 0, parent_path, parent_entry, an_flags, "",
                                   s.levels[0], oom)) {
                d.anchors_.remove(slot);
                fail_achain_alloc(d, b, anchor, flags, oom);
                return;
            }
            s.depth = 1;
            s.is_wild = false;
            s.leaf_empty = leaf_len == 0;
            s.cur_entry = entry;
            s.levels[0].first = false;
            s.levels[0].exhausted = true;
            s.levels[0].after = entry.header_block;
            dos_parse_pattern(reinterpret_cast<const u8*>("#?"), 2, s.tokens, sizeof s.tokens,
                              true);
            b.w32(anchor + ap_Base, s.levels[0].chain_addr);
            b.w32(anchor + ap_Current, s.levels[0].chain_addr);
            char full[detail::kDosPatMaxPat + 32 + 1];
            if (leaf_len == 0) {
                copy_cstr(full, pat_str, sizeof full);
            } else {
                join_path(prefix, entry.name, full, sizeof full);
            }
            if (!write_anchor_match(d, b, anchor, full, entry)) {
                cleanup_anchor(d, b, slot, anchor);
                return;
            }
            s.owner = d.cur_owner();
            s.anchor_addr = key;
            set_io_err(d, b, 0);
            native::set_result(m, 0);
            return;
        }

        u8 vol = Dos::kVolDf0;
        char dir_path[Dos::kMaxPath];
        DirEntry dir_entry{};
        u32 error = 0;
        if (!locate(d, b, prefix, vol, dir_path, dir_entry, error)) {
            if (b.ok()) {
                if (error == ERROR_OBJECT_NOT_FOUND) {
                    error = ERROR_DIR_NOT_FOUND;
                }
                fail(d, b, error, error);
            }
            cleanup_anchor(d, b, slot, anchor);
            return;
        }
        if (!dir_entry.is_dir) {
            d.anchors_.remove(slot);
            fail(d, b, ERROR_DIR_NOT_FOUND, ERROR_DIR_NOT_FOUND);
            return;
        }
        MatchVisitor mv{0, true, false, false, tokens, DirEntry{}};
        const u32 list_err = fs_list(d, vol, dir_path, MatchVisitor::visit, &mv);
        if (list_err != 0) {
            d.anchors_.remove(slot);
            fail(d, b, list_err, list_err);
            return;
        }
        if (!mv.found) {
            d.anchors_.remove(slot);
            fail(d, b, ERROR_NO_MORE_ENTRIES, ERROR_NO_MORE_ENTRIES);
            return;
        }
        bool oom = false;
        const u8 an_flags = static_cast<u8>(DDF_PatternBit | DDF_ExaminedBit);
        if (!alloc_achain_node(d, b, 0, dir_path, dir_entry, an_flags, "", s.levels[0], oom)) {
            d.anchors_.remove(slot);
            fail_achain_alloc(d, b, anchor, flags, oom);
            return;
        }
        s.depth = 1;
        s.is_wild = true;
        s.leaf_empty = false;
        s.cur_entry = mv.entry;
        s.levels[0].first = false;
        s.levels[0].after = mv.entry.header_block;
        s.levels[0].exhausted = false;
        for (u32 i = 0; i <= detail::kDosPatMaxTokens; ++i) {
            s.tokens[i] = tokens[i];
            if (tokens[i] == 0) {
                break;
            }
        }
        b.w32(anchor + ap_Base, s.levels[0].chain_addr);
        b.w32(anchor + ap_Current, s.levels[0].chain_addr);
        char full[detail::kDosPatMaxPat + 32 + 1];
        join_path(prefix, mv.entry.name, full, sizeof full);
        if (!write_anchor_match(d, b, anchor, full, mv.entry)) {
            cleanup_anchor(d, b, slot, anchor);
            return;
        }
        s.owner = d.cur_owner();
        s.anchor_addr = key;
        set_io_err(d, b, 0);
        native::set_result(m, 0);
    }

    static bool write_level_match(Dos& d, Bus& b, u32 anchor, const Dos::AnchorSlot& s,
                                  u32 level_idx, const DirEntry& entry, const char* leaf_name) {
        char full[600];
        if (!build_match_path(s, level_idx, leaf_name, full, sizeof full)) {
            const u32 ap_len = b.r16(anchor + ap_Strlen);
            if (b.ok() && (ap_len & 0x8000u) == 0 && ap_len > 0) {
                fail(d, b, ERROR_BUFFER_OVERFLOW, ERROR_BUFFER_OVERFLOW);
                return false;
            }
            full[0] = '\0';
        }
        return write_anchor_match(d, b, anchor, full, entry);
    }

    static void match_next(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 anchor = m.cpu.d[1];
        if (anchor == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, ERROR_REQUIRED_ARG_MISSING);
            return;
        }
        if (check_anchor_break(d, b, anchor) || !b.ok()) {
            return;
        }
        Dos::AnchorSlot* slot = find_anchor_slot(d, native::guest_address(m, anchor));
        if (slot == nullptr) {
            fail(d, b, ERROR_NO_MORE_ENTRIES, ERROR_NO_MORE_ENTRIES);
            return;
        }
        Dos::AnchorSlot& s = *slot;
        if (s.depth == 0 || s.depth > Dos::kMaxAnchorDepth) {
            fail(d, b, ERROR_NO_MORE_ENTRIES, ERROR_NO_MORE_ENTRIES);
            return;
        }
        const u32 raw_flags = b.r8(anchor + ap_Flags);
        if (!b.ok()) {
            return;
        }
        const bool want_dodir = (raw_flags & APF_DODIR) != 0;
        u8 flags = static_cast<u8>(raw_flags & ~(APF_DODIR | APF_DirChanged));

        if (want_dodir && s.cur_entry.is_dir) {
            if (s.depth >= Dos::kMaxAnchorDepth) {
                b.w8(anchor + ap_Flags, flags);
                fail(d, b, ERROR_TOO_MANY_LEVELS, ERROR_TOO_MANY_LEVELS);
                return;
            }
            Dos::AnchorLevel& parent = s.levels[s.depth - 1];
            char sub_path[Dos::kMaxPath];
            if (is_root_entry(d, s.cur_entry)) {
                sub_path[0] = '\0';
            } else if (!join_volume_path(parent.dir_path, s.cur_entry.name, sub_path)) {
                b.w8(anchor + ap_Flags, flags);
                fail(d, b, ERROR_INVALID_COMPONENT_NAME, ERROR_INVALID_COMPONENT_NAME);
                return;
            }
            const char* label =
                (s.depth == 1 && !s.is_wild && s.leaf_empty) ? "" : s.cur_entry.name;
            const u8 an_flags =
                static_cast<u8>(DDF_ExaminedBit | (s.is_wild ? DDF_PatternBit : DDF_AllBit));
            bool oom = false;
            Dos::AnchorLevel& child = s.levels[s.depth];
            if (!alloc_achain_node(d, b, parent.chain_addr, sub_path, s.cur_entry, an_flags, label,
                                   child, oom)) {
                if (!oom) {
                    b.w8(anchor + ap_Flags, flags);
                }
                fail_achain_alloc(d, b, anchor, flags, oom);
                return;
            }
            MatchVisitor mv{0, true, false, false, s.tokens, DirEntry{}};
            const u32 list_err = fs_list(d, child.dir.volume, child.dir_path, MatchVisitor::visit, &mv);
            if (list_err != 0) {
                free_achain_level(d, child);
                fail(d, b, list_err, list_err);
                return;
            }
            if (!mv.found) {
                free_achain_level(d, child);
                flags |= static_cast<u8>(APF_DIDDIR);
                b.w8(anchor + ap_Flags, flags);
                const char* leaf_name =
                    (s.depth == 1 && !s.is_wild && s.leaf_empty) ? "" : s.cur_entry.name;
                if (!write_level_match(d, b, anchor, s, s.depth - 1, s.cur_entry, leaf_name)) {
                    return;
                }
                set_io_err(d, b, 0);
                native::set_result(m, 0);
                return;
            }
            b.w32(parent.chain_addr + an_Child, child.chain_addr);
            b.w32(anchor + ap_Current, child.chain_addr);
            flags |= static_cast<u8>(APF_DirChanged);
            b.w8(anchor + ap_Flags, flags);
            child.first = false;
            child.after = mv.entry.header_block;
            ++s.depth;
            if (!write_level_match(d, b, anchor, s, s.depth - 1, mv.entry, mv.entry.name)) {
                return;
            }
            s.cur_entry = mv.entry;
            set_io_err(d, b, 0);
            native::set_result(m, 0);
            return;
        }

        const u32 cur_idx = s.depth - 1;
        Dos::AnchorLevel& cur = s.levels[cur_idx];
        if (cur_idx == 0 && (!s.is_wild || cur.exhausted)) {
            cur.exhausted = true;
            b.w8(anchor + ap_Flags, flags);
            fail(d, b, ERROR_NO_MORE_ENTRIES, ERROR_NO_MORE_ENTRIES);
            return;
        }
        const bool first = cur.first ||
                           (cur.dir.volume == Dos::kVolRam && !is_overlay_key(cur.after));
        MatchVisitor mv{cur.after, first, false, false, s.tokens, DirEntry{}};
        const u32 list_err =
            fs_list_from(d, cur.dir, cur.dir_path, cur.after, cur.first, MatchVisitor::visit, &mv);
        if (list_err != 0) {
            fail(d, b, list_err, list_err);
            return;
        }
        if (mv.found) {
            b.w8(anchor + ap_Flags, flags);
            cur.first = false;
            cur.after = mv.entry.header_block;
            if (!write_level_match(d, b, anchor, s, cur_idx, mv.entry, mv.entry.name)) {
                return;
            }
            s.cur_entry = mv.entry;
            set_io_err(d, b, 0);
            native::set_result(m, 0);
            return;
        }
        if (cur_idx == 0) {
            cur.exhausted = true;
            b.w8(anchor + ap_Flags, flags);
            fail(d, b, ERROR_NO_MORE_ENTRIES, ERROR_NO_MORE_ENTRIES);
            return;
        }
        const DirEntry dir_entry = cur.dir;
        free_achain_level(d, cur);
        --s.depth;
        Dos::AnchorLevel& parent = s.levels[s.depth - 1];
        b.w32(parent.chain_addr + an_Child, 0);
        b.w32(anchor + ap_Current, parent.chain_addr);
        flags |= static_cast<u8>(APF_DIDDIR | APF_DirChanged);
        b.w8(anchor + ap_Flags, flags);
        s.cur_entry = dir_entry;
        const char* leaf_name =
            (s.depth == 1 && !s.is_wild && s.leaf_empty) ? "" : dir_entry.name;
        if (!write_level_match(d, b, anchor, s, s.depth - 1, dir_entry, leaf_name)) {
            return;
        }
        set_io_err(d, b, 0);
        native::set_result(m, 0);
    }

    static void match_end(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        const u32 anchor = m.cpu.d[1];
        if (anchor == 0) {
            return;
        }
        Dos::AnchorSlot* slot = find_anchor_slot(d, native::guest_address(m, anchor));
        if (slot != nullptr) {
            Bus b(m);
            cleanup_anchor(d, b, slot, anchor);
        }
    }

    struct ExAllCollector {
        Dos& d;
        Bus& b;
        u32 buffer;
        u32 size;
        u32 type;
        u32 hdr_size;
        u32 after;
        const u8* match_pat;
        bool seen;
        u32 offset;
        u32 entries;
        u32 prev_entry;
        u32 last_key;
        bool full;
        bool more;
        bool error;

        static void visit(void* ctx, const DirEntry& e) {
            ExAllCollector& c = *static_cast<ExAllCollector*>(ctx);
            if (c.error || c.full) {
                if (!c.error) {
                    c.more = true;
                }
                return;
            }
            if (c.after != 0 && !c.seen) {
                c.seen = e.header_block == c.after;
                return;
            }
            const u32 name_len = length_of(e.name);
            if (c.match_pat != nullptr &&
                !dos_match_pattern(c.match_pat, reinterpret_cast<const u8*>(e.name), name_len,
                                   true)) {
                return;
            }
            FsMeta meta{};
            if (c.type >= ED_PROTECTION) {
                const u32 err = fs_meta(c.d, e, meta);
                if (err != 0) {
                    set_io_err(c.d, c.b, err);
                    c.error = true;
                    return;
                }
            }
            const u32 comment_len = c.type >= ED_COMMENT ? meta.comment_len : 0;
            const u32 name_at = c.offset + c.hdr_size;
            const u32 comment_at = name_at + name_len + 1;
            const u32 end = c.type >= ED_COMMENT ? comment_at + comment_len + 1 : comment_at;
            if (end < c.offset || end > c.size) {
                c.full = true;
                c.more = true;
                return;
            }
            const u32 at = c.buffer + c.offset;
            if (c.prev_entry != 0) {
                c.b.w32(c.prev_entry + ed_Next, at);
            }
            c.b.w32(at + ed_Next, 0);
            c.b.w32(at + ed_Name, c.buffer + name_at);
            for (u32 i = 0; i <= name_len; ++i) {
                c.b.w8(c.buffer + name_at + i, static_cast<u8>(e.name[i]));
            }
            if (c.type >= ED_TYPE) {
                c.b.w32(at + ed_Type, e.is_dir ? ST_USERDIR : ST_FILE);
            }
            if (c.type >= ED_SIZE) {
                c.b.w32(at + ed_Size, e.is_dir ? 0 : e.size);
            }
            if (c.type >= ED_PROTECTION) {
                c.b.w32(at + ed_Prot, meta.protection);
            }
            if (c.type >= ED_DATE) {
                c.b.w32(at + ed_Days, meta.days);
                c.b.w32(at + ed_Mins, meta.minute);
                c.b.w32(at + ed_Ticks, meta.tick);
            }
            if (c.type >= ED_COMMENT) {
                c.b.w32(at + ed_Comment, c.buffer + comment_at);
                for (u32 i = 0; i < comment_len; ++i) {
                    c.b.w8(c.buffer + comment_at + i, static_cast<u8>(meta.comment[i]));
                }
                c.b.w8(c.buffer + comment_at + comment_len, 0);
            }
            if (!c.b.ok()) {
                c.error = true;
                return;
            }
            c.prev_entry = at;
            c.offset = align4(end);
            c.entries += 1;
            c.last_key = e.header_block;
        }
    };

    // Lists directory entries into ExAllData records for ED_NAME..ED_COMMENT.
    // Honours eac_MatchString; eac_MatchFunc is ignored.
    static void ex_all(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 buffer = m.cpu.d[2];
        const u32 size = m.cpu.d[3];
        const u32 type = m.cpu.d[4];
        const u32 control = m.cpu.d[5];
        if (control == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        const u32 hdr_size = ex_all_header_size(type);
        if (hdr_size == 0) {
            fail(d, b, ERROR_BAD_NUMBER, DOSFALSE);
            return;
        }
        if (buffer == 0 || size == 0 || (size & 0x80000000) != 0) {
            fail(d, b, ERROR_BUFFER_OVERFLOW, DOSFALSE);
            return;
        }
        DirEntry dir{};
        const char* path = nullptr;
        if (!lock_entry(d, b, m.cpu.d[1], dir, path)) {
            native::set_result(m, DOSFALSE);
            return;
        }
        if (!dir.is_dir) {
            fail(d, b, ERROR_OBJECT_WRONG_TYPE, DOSFALSE);
            return;
        }
        const u32 after = b.r32(control + eac_LastKey);
        const u32 match_str = b.r32(control + eac_MatchString);
        if (!b.ok()) {
            return;
        }
        u8 match_tokens[detail::kDosPatMaxTokens + 1];
        const u8* match_pat = nullptr;
        if (match_str != 0) {
            if (!read_pattern_tokens(b, match_str, match_tokens)) {
                if (b.ok()) {
                    fail(d, b, ERROR_BAD_TEMPLATE, DOSFALSE);
                }
                return;
            }
            match_pat = match_tokens;
        }
        const bool seen = dir.volume == Dos::kVolRam && !is_overlay_key(after);
        ExAllCollector col{d, b, buffer, size, type, hdr_size, after, match_pat, seen,
                           0, 0, 0, after, false, false, false};
        const u32 err =
            fs_list_from(d, dir, path, after, after == 0, ExAllCollector::visit, &col);
        if (!b.ok()) {
            return;
        }
        if (col.error) {
            native::set_result(m, DOSFALSE);
            return;
        }
        if (err != 0) {
            fail(d, b, err, DOSFALSE);
            return;
        }
        b.w32(control + eac_Entries, col.entries);
        b.w32(control + eac_LastKey, col.last_key);
        if (!b.ok()) {
            return;
        }
        if (col.more) {
            if (col.entries == 0) {
                fail(d, b, ERROR_BUFFER_OVERFLOW, DOSFALSE);
                return;
            }
            native::set_result(m, DOSTRUE);
            return;
        }
        fail(d, b, ERROR_NO_MORE_ENTRIES, DOSFALSE);
    }

    static void ex_all_end(void*, Machine&) {}

    // The blocks of the volume an entry is on and how many are used, as
    // Info reports them.
    static void volume_blocks(const Dos& d, const DirEntry& entry, u32& blocks, u32& used) {
        if (entry.volume == Dos::kVolRam) {
            const u32 total = (d.ram_.bytes_used() + 511u) / 512u + d.ram_.used_nodes();
            blocks = total > 1u ? total : 1u;
            used = blocks;
        } else if (entry.volume == Dos::kVolRomFonts) {
            blocks = 0;
            used = 0;
        } else {
            const AdfVolume& disk = d.drives_[entry.volume].volume;
            blocks = disk.block_count - disk.reserved;  // the bootblock is not counted
            used = adf_used_blocks(disk);
        }
    }

    static bool fill_info_data(Dos& d, Bus& b, u32 lock_bptr, u32 id,
                               u8 zero_vol = kBootVolume) {
        zero_vol = zero_volume(d, zero_vol);
        if (lock_bptr == 0 && is_drive(zero_vol) && !d.drives_[zero_vol].has_disk) {
            // A drive with no volume in it.
            b.w32(id + id_NumSoftErrors, 0);
            b.w32(id + id_UnitNumber, zero_vol);
            b.w32(id + id_DiskState, ID_WRITE_PROTECTED);
            b.w32(id + id_NumBlocks, 0);
            b.w32(id + id_NumBlocksUsed, 0);
            b.w32(id + id_BytesPerBlock, 0);
            b.w32(id + id_DiskType,
                  d.drives_[zero_vol].not_dos ? ID_NOT_REALLY_DOS : ID_NO_DISK_PRESENT);
            b.w32(id + id_VolumeNode, 0);
            b.w32(id + id_InUse, 0);
            if (b.ok()) {
                native::set_result(b.machine(), DOSTRUE);
                return true;
            }
            return false;
        }
        DirEntry entry{};
        const char* path = nullptr;
        if (!lock_entry(d, b, lock_bptr, entry, path, zero_vol)) {
            native::set_result(b.machine(), DOSFALSE);
            return false;
        }
        b.w32(id + id_NumSoftErrors, 0);
        b.w32(id + id_UnitNumber, is_drive(entry.volume) ? entry.volume : 0);
        u32 blocks = 0;
        u32 used = 0;
        volume_blocks(d, entry, blocks, used);
        if (entry.volume == Dos::kVolRam) {
            b.w32(id + id_DiskState, ID_VALIDATED);
            b.w32(id + id_NumBlocks, blocks);
            b.w32(id + id_NumBlocksUsed, used);
            b.w32(id + id_BytesPerBlock, 512);
            b.w32(id + id_DiskType, ID_DOS_DISK);
            b.w32(id + id_VolumeNode, d.ram_volume_node_ >> 2);
        } else if (entry.volume == Dos::kVolRomFonts) {
            b.w32(id + id_DiskState, ID_WRITE_PROTECTED);
            b.w32(id + id_NumBlocks, blocks);
            b.w32(id + id_NumBlocksUsed, used);
            b.w32(id + id_BytesPerBlock, 512);
            b.w32(id + id_DiskType, ID_DOS_DISK);
            b.w32(id + id_VolumeNode, 0);
        } else {
            const AdfVolume& disk = d.drives_[entry.volume].volume;
            b.w32(id + id_DiskState,
                  writable_disk(d, entry.volume) ? ID_VALIDATED : ID_WRITE_PROTECTED);
            b.w32(id + id_NumBlocks, blocks);
            b.w32(id + id_NumBlocksUsed, used);
            b.w32(id + id_BytesPerBlock, disk.ffs ? 512 : 488);
            b.w32(id + id_DiskType, ID_DOS_DISK | disk.dos_type);
            b.w32(id + id_VolumeNode, d.volume_node_[entry.volume] >> 2);
        }
        b.w32(id + id_InUse, 0);
        if (b.ok()) {
            native::set_result(b.machine(), DOSTRUE);
            return true;
        }
        return false;
    }

    static void info(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        fill_info_data(d, b, m.cpu.d[1], m.cpu.d[2]);
    }

    static void log_unknown_pkt(Dos& d, u32 action) {
        for (u32 i = 0; i < d.unknown_pkt_count_; ++i) {
            if (d.unknown_pkt_actions_[i] == action) {
                return;
            }
        }
        if (d.unknown_pkt_count_ < Dos::kMaxLoggedActions) {
            d.unknown_pkt_actions_[d.unknown_pkt_count_++] = action;
        }
        LogLine().text("dos: DoPkt action ").dec(action).text(" not handled").send();
    }

    static bool read_bstr_arg(Dos& d, Bus& b, u32 bstr_bptr, char* out, u32 max_len,
                              u32 too_big_err, u32 fail_res, bool allow_null) {
        if (bstr_bptr == 0) {
            if (allow_null) {
                out[0] = '\0';
                return true;
            }
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, fail_res);
            return false;
        }
        const u32 bstr = bstr_bptr << 2;
        const u32 len = b.r8(bstr);
        if (!b.ok()) {
            return false;
        }
        if (len > max_len) {
            fail(d, b, too_big_err, fail_res);
            return false;
        }
        for (u32 i = 0; i < len; ++i) {
            out[i] = static_cast<char>(b.r8(bstr + 1 + i));
        }
        out[len] = '\0';
        return b.ok();
    }

    static bool resolve_from_lock(Dos& d, Bus& b, u32 base_lock, const char* name, u8& vol,
                                  char (&resolved)[Dos::kMaxPath], u32& error,
                                  u8 zero_vol = kBootVolume) {
        DirEntry base_entry{};
        const char* base_path = nullptr;
        if (!lock_entry(d, b, base_lock, base_entry, base_path, zero_vol)) {
            error = b.ok() ? b.r32(d.cur().process + pr_Result2) : 0;
            return false;
        }
        u32 colon = 0;
        while (name[colon] != '\0' && name[colon] != ':') {
            ++colon;
        }
        if (name[colon] == ':') {
            if (colon == 0) {
                vol = base_entry.volume;
                return apply_relative_path("", name + 1, resolved, error);
            }
            return resolve(d, b, name, vol, resolved, error);
        }
        vol = base_entry.volume;
        return apply_relative_path(base_path, name, resolved, error);
    }

    // True if the path of root and of everything below it fits in kMaxPath.
    static bool ram_subtree_paths_fit(const RamFs& ram, u32 root) {
        char path[Dos::kMaxPath];
        for (u32 i = 0; i < RamFs::kMaxNodes; ++i) {
            if (!ram.valid(i)) {
                continue;
            }
            u32 cur = i;
            while (cur != root && cur != RamFs::kNone) {
                cur = ram.parent(cur);
            }
            if (cur == root && !ram_node_path(ram, i, path)) {
                return false;
            }
        }
        return true;
    }

    static void update_renamed_paths(Dos& d, Bus& b, u32 renamed_node) {
        auto update_lock_slot = [&](Dos::LockSlot& l) {
            if (l.used && l.entry.volume == Dos::kVolRam && l.entry.header_block > 0) {
                const u32 node = l.entry.header_block - 1;
                if (ram_is_at_or_below(d.ram_, node, renamed_node)) {
                    ram_node_path(d.ram_, node, l.path);
                    if (node == renamed_node) {
                        copy_cstr(l.entry.name, d.ram_.node(node).name, sizeof l.entry.name);
                    }
                }
            }
        };
        for (u32 i = 0; i < d.lock_slots_.size(); ++i) {
            update_lock_slot(d.lock_slots_[i]);
        }
        for (Dos::LockSlot& l : d.assign_lock_slots_) {
            update_lock_slot(l);
        }
        for (u32 i = kConsoleOut + 1; i < d.files_.size(); ++i) {
            Dos::FileSlot& f = d.files_[i];
            if (f.stream == Dos::Stream::File && f.entry.volume == Dos::kVolRam &&
                f.entry.header_block > 0) {
                const u32 node = f.entry.header_block - 1;
                if (ram_is_at_or_below(d.ram_, node, renamed_node)) {
                    ram_node_path(d.ram_, node, f.path);
                    if (node == renamed_node) {
                        copy_cstr(f.entry.name, d.ram_.node(node).name, sizeof f.entry.name);
                    }
                }
            }
        }
        for (Dos::AnchorSlot& a : d.anchors_) {
            for (u32 i = 0; i < a.depth && i < Dos::kMaxAnchorDepth; ++i) {
                Dos::AnchorLevel& lvl = a.levels[i];
                if (lvl.dir.volume == Dos::kVolRam && lvl.dir.header_block > 0) {
                    const u32 node = lvl.dir.header_block - 1;
                    if (ram_is_at_or_below(d.ram_, node, renamed_node)) {
                        ram_node_path(d.ram_, node, lvl.dir_path);
                        if (node == renamed_node) {
                            copy_cstr(lvl.dir.name, d.ram_.node(node).name, sizeof lvl.dir.name);
                            copy_cstr(lvl.dir_label, d.ram_.node(node).name, sizeof lvl.dir_label);
                        }
                    }
                }
            }
        }
        for (u32 i = 0; i < d.procs_.size(); ++i) {
            Dos::ProcContext& p = d.procs_[i];
            if (!p.used || p.cli == 0) {
                continue;
            }
            const u32 cur = b.r32(p.process + pr_CurrentDir);
            if (!b.ok() || cur == 0) {
                continue;
            }
            const Dos::LockSlot* cur_slot = find_lock_slot(d, cur);
            if (cur_slot == nullptr || cur_slot->entry.volume != Dos::kVolRam ||
                cur_slot->entry.header_block == 0 ||
                !ram_is_at_or_below(d.ram_, cur_slot->entry.header_block - 1, renamed_node)) {
                continue;
            }
            char full_name[kMaxName];
            format_volume_path(volume_name(d, Dos::kVolRam), cur_slot->path, full_name,
                               sizeof full_name);
            put_bstr(b, p.set_name, full_name, 255);
            b.w32(p.cli + cli_SetName, p.set_name >> 2);
        }
    }

    // Deletes the file or empty drawer at the resolved path and tells the
    // notifications on it. Returns the IoErr code.
    static u32 delete_resolved(Dos& d, u8 vol, const char* resolved) {
        if (overlay_file_for_change(d, vol, resolved) != nullptr) {
            return ERROR_WRITE_PROTECTED;
        }
        u32 err = 0;
        if (vol != Dos::kVolRam) {
            err = delete_disk_object(d, vol, resolved, true);
        } else if (resolved[0] == '\0') {
            err = ERROR_OBJECT_WRONG_TYPE;
        } else {
            u32 node = RamFs::kNone;
            err = d.ram_.find_path(resolved, node);
            if (err == 0) {
                err = node == 0 ? ERROR_OBJECT_WRONG_TYPE : d.ram_.remove(node);
            }
        }
        if (err == 0) {
            notify_changed(d, vol, resolved);
        }
        return err;
    }

    static bool delete_file_impl(Dos& d, Bus& b, u32 base_lock, const char* name,
                                 u8 zero_vol = kBootVolume) {
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve_from_lock(d, b, base_lock, name, vol, resolved, error, zero_vol)) {
            if (b.ok()) {
                fail(d, b, error, DOSFALSE);
            }
            return false;
        }
        return finish_change(d, b, delete_resolved(d, vol, resolved));
    }

    static void delete_file(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        if (m.cpu.d[1] == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
        if (b.ok()) {
            delete_file_impl(d, b, cur, name);
        }
    }

    // Moves the object at old_resolved to new_resolved on one volume, with the
    // locks and notifications a rename changes. Returns the IoErr code.
    static u32 rename_resolved(Dos& d, Bus& b, u8 old_vol, const char* old_resolved,
                               u8 new_vol, const char* new_resolved) {
        // A built-in file cannot move, but a file renamed onto its name
        // hides it.
        if (overlay_file_for_change(d, old_vol, old_resolved) != nullptr) {
            return ERROR_WRITE_PROTECTED;
        }
        if (old_vol != new_vol) {
            return ERROR_RENAME_ACROSS_DEVICES;
        }
        if (old_vol != Dos::kVolRam) {
            const u32 disk_err = rename_disk_object(d, old_vol, old_resolved, new_resolved);
            if (disk_err == 0) {
                refresh_disk_paths(d, b, old_vol);
                notify_changed(d, old_vol, old_resolved);
                notify_changed(d, new_vol, new_resolved);
            }
            return disk_err;
        }
        u32 old_node = RamFs::kNone;
        const u32 find_err = d.ram_.find_path(old_resolved, old_node);
        if (find_err != 0) {
            return find_err;
        }
        if (old_node == 0) {
            return ERROR_OBJECT_IN_USE;
        }
        if (new_resolved[0] == '\0') {
            return ERROR_OBJECT_EXISTS;
        }
        char new_parent_path[Dos::kMaxPath];
        const char* new_leaf = nullptr;
        split_parent_and_leaf(new_resolved, new_parent_path, new_leaf);
        u32 new_parent = RamFs::kNone;
        const u32 p_err = d.ram_.find_path(new_parent_path, new_parent);
        if (p_err != 0) {
            return p_err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : p_err;
        }
        if (!d.ram_.node(new_parent).is_dir) {
            return ERROR_DIR_NOT_FOUND;
        }
        const u32 old_parent = d.ram_.parent(old_node);
        char prev_name[RamFs::kMaxName + 1];
        copy_cstr(prev_name, d.ram_.node(old_node).name, sizeof prev_name);
        const u32 err = d.ram_.rename(old_node, new_parent, new_leaf);
        if (err != 0) {
            return err;
        }
        if (!ram_subtree_paths_fit(d.ram_, old_node)) {
            d.ram_.rename(old_node, old_parent, prev_name);
            return ERROR_INVALID_COMPONENT_NAME;
        }
        update_renamed_paths(d, b, old_node);
        if (b.ok()) {
            notify_changed(d, old_vol, old_resolved);
            notify_changed(d, new_vol, new_resolved);
        }
        return 0;
    }

    static bool rename_impl(Dos& d, Bus& b, u32 old_lock, const char* old_name, u32 new_lock,
                            const char* new_name, u8 zero_vol = kBootVolume) {
        u8 old_vol = Dos::kVolDf0;
        char old_resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve_from_lock(d, b, old_lock, old_name, old_vol, old_resolved, error, zero_vol)) {
            if (b.ok()) {
                fail(d, b, error, DOSFALSE);
            }
            return false;
        }
        u8 new_vol = Dos::kVolDf0;
        char new_resolved[Dos::kMaxPath];
        if (!resolve_from_lock(d, b, new_lock, new_name, new_vol, new_resolved, error, zero_vol)) {
            if (b.ok()) {
                fail(d, b, error, DOSFALSE);
            }
            return false;
        }
        const u32 err = rename_resolved(d, b, old_vol, old_resolved, new_vol, new_resolved);
        if (err != 0) {
            return finish_change(d, b, err);
        }
        if (!b.ok()) {
            return false;
        }
        native::set_result(b.machine(), DOSTRUE);
        return true;
    }

    static void rename_lvo(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        if (m.cpu.d[1] == 0 || m.cpu.d[2] == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        char old_name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], old_name)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        char new_name[kMaxName];
        if (!read_name(d, b, m.cpu.d[2], new_name)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
        if (b.ok()) {
            rename_impl(d, b, cur, old_name, cur, new_name);
        }
    }

    // Makes the directory at the resolved path, tells notifications and fills
    // entry and canonical with what a lock on it needs. Returns the IoErr code.
    static u32 create_dir_resolved(Dos& d, u8 vol, const char* resolved, DirEntry& entry,
                                   char (&canonical)[Dos::kMaxPath]) {
        if (vol != Dos::kVolRam) {
            const u32 err = create_disk_dir(d, vol, resolved, entry);
            if (err == 0) {
                copy_cstr(canonical, resolved, Dos::kMaxPath);
                notify_changed(d, vol, canonical);
            }
            return err;
        }
        if (resolved[0] == '\0') {
            return ERROR_OBJECT_EXISTS;
        }
        char parent_path[Dos::kMaxPath];
        const char* leaf = nullptr;
        split_parent_and_leaf(resolved, parent_path, leaf);
        u32 parent_node = RamFs::kNone;
        const u32 p_err = d.ram_.find_path(parent_path, parent_node);
        if (p_err != 0) {
            return p_err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : p_err;
        }
        if (!d.ram_.node(parent_node).is_dir) {
            return ERROR_DIR_NOT_FOUND;
        }
        u32 new_node = RamFs::kNone;
        const u32 err = d.ram_.create_dir(parent_node, leaf, new_node);
        if (err != 0) {
            return err;
        }
        entry = ram_entry(d, new_node);
        ram_node_path(d.ram_, new_node, canonical);
        notify_changed(d, vol, canonical);
        return 0;
    }

    static bool create_dir_impl(Dos& d, Bus& b, u32 base_lock, const char* name,
                                u8 zero_vol = kBootVolume) {
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve_from_lock(d, b, base_lock, name, vol, resolved, error, zero_vol)) {
            if (b.ok()) {
                fail(d, b, error, 0);
            }
            return false;
        }
        if ((vol == Dos::kVolRam || writable_disk(d, vol)) && free_lock(d) < 0) {
            no_memory_for(d, b, "lock");
            return false;
        }
        DirEntry entry{};
        char canonical[Dos::kMaxPath];
        const u32 err = create_dir_resolved(d, vol, resolved, entry, canonical);
        if (err != 0) {
            fail(d, b, err, 0);
            return false;
        }
        u32 bptr = 0;
        if (!alloc_user_lock(d, b, canonical, entry, EXCLUSIVE_LOCK, bptr)) {
            return false;
        }
        native::set_result(b.machine(), bptr);
        return true;
    }

    static void create_dir(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        if (m.cpu.d[1] == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, 0);
            return;
        }
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            if (b.ok()) {
                native::set_result(m, 0);
            }
            return;
        }
        const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
        if (b.ok()) {
            create_dir_impl(d, b, cur, name);
        }
    }

    // Sets the protection of the object at the resolved path. Returns the IoErr
    // code.
    static u32 set_protection_resolved(Dos& d, u8 vol, const char* resolved, u32 mask) {
        if (overlay_file_for_change(d, vol, resolved) != nullptr) {
            return ERROR_WRITE_PROTECTED;
        }
        if (vol != Dos::kVolRam) {
            return change_disk_object(
                d, vol, resolved,
                [mask](const AdfVolume& v, u32 block, const AmigaDate& now) {
                    return adf_set_protection(v, block, mask, now);
                });
        }
        u32 node = RamFs::kNone;
        const u32 find_err = d.ram_.find_path(resolved, node);
        if (find_err != 0) {
            return find_err;
        }
        return d.ram_.set_protection(node, mask);
    }

    static bool set_protection_impl(Dos& d, Bus& b, u32 base_lock, const char* name, u32 mask,
                                    u8 zero_vol = kBootVolume) {
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve_from_lock(d, b, base_lock, name, vol, resolved, error, zero_vol)) {
            if (b.ok()) {
                fail(d, b, error, DOSFALSE);
            }
            return false;
        }
        return finish_change(d, b, set_protection_resolved(d, vol, resolved, mask));
    }

    static void set_protection(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        if (m.cpu.d[1] == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
        if (b.ok()) {
            set_protection_impl(d, b, cur, name, m.cpu.d[2]);
        }
    }

    // SetOwner(name D1, owner_info D2): the owner UID (high word) and GID
    // (low word) of a file or drawer. RAM: keeps it; a disk that can be
    // written accepts it and keeps nothing.
    static void set_owner(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        if (m.cpu.d[1] == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!b.ok() || !resolve_from_lock(d, b, cur, name, vol, resolved, error)) {
            if (b.ok()) {
                fail(d, b, error, DOSFALSE);
            }
            return;
        }
        if (vol != Dos::kVolRam) {
            DirEntry entry{};
            finish_change(d, b,
                          writable_disk(d, vol) ? fs_find(d, vol, resolved, entry)
                                                : ERROR_DISK_WRITE_PROTECTED);
            return;
        }
        u32 node = RamFs::kNone;
        u32 err = d.ram_.find_path(resolved, node);
        if (err == 0) {
            err = d.ram_.set_owner(node, m.cpu.d[2]);
        }
        if (err != 0) {
            fail(d, b, err, DOSFALSE);
            return;
        }
        native::set_result(m, DOSTRUE);
    }

    // Sets the comment of the object at the resolved path. Returns the IoErr
    // code.
    static u32 set_comment_resolved(Dos& d, u8 vol, const char* resolved, const char* comment) {
        if (overlay_file_for_change(d, vol, resolved) != nullptr) {
            return ERROR_WRITE_PROTECTED;
        }
        if (vol != Dos::kVolRam) {
            return change_disk_object(
                d, vol, resolved,
                [comment](const AdfVolume& v, u32 block, const AmigaDate& now) {
                    return adf_set_comment(v, block, comment, now);
                });
        }
        u32 node = RamFs::kNone;
        const u32 find_err = d.ram_.find_path(resolved, node);
        if (find_err != 0) {
            return find_err;
        }
        return d.ram_.set_comment(node, comment);
    }

    static bool set_comment_impl(Dos& d, Bus& b, u32 base_lock, const char* name,
                                 const char* comment, u8 zero_vol = kBootVolume) {
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve_from_lock(d, b, base_lock, name, vol, resolved, error, zero_vol)) {
            if (b.ok()) {
                fail(d, b, error, DOSFALSE);
            }
            return false;
        }
        return finish_change(d, b, set_comment_resolved(d, vol, resolved, comment));
    }

    static void set_comment(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        if (m.cpu.d[1] == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        char comment[RamFs::kMaxComment + 2]{};
        if (m.cpu.d[2] != 0 && !b.string(m.cpu.d[2], comment, sizeof comment)) {
            if (b.ok()) {
                fail(d, b, ERROR_COMMENT_TOO_BIG, DOSFALSE);
            }
            return;
        }
        const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
        if (b.ok()) {
            set_comment_impl(d, b, cur, name, comment);
        }
    }

    static bool set_file_date_impl(Dos& d, Bus& b, u32 base_lock, const char* name, u32 ds_addr,
                                   u8 zero_vol = kBootVolume) {
        if (ds_addr == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return false;
        }
        const u32 days = b.r32(ds_addr + ds_Days);
        const u32 minute = b.r32(ds_addr + ds_Minute);
        const u32 tick = b.r32(ds_addr + ds_Tick);
        if (!b.ok()) {
            return false;
        }
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve_from_lock(d, b, base_lock, name, vol, resolved, error, zero_vol)) {
            if (b.ok()) {
                fail(d, b, error, DOSFALSE);
            }
            return false;
        }
        if (overlay_file_for_change(d, vol, resolved) != nullptr) {
            return finish_change(d, b, ERROR_WRITE_PROTECTED);
        }
        if (vol != Dos::kVolRam) {
            const AmigaDate date{days, minute, tick};
            return finish_change(
                d, b,
                change_disk_object(d, vol, resolved,
                                   [date](const AdfVolume& v, u32 block, const AmigaDate& now) {
                                       return adf_set_date(v, block, date, now);
                                   }));
        }
        u32 node = RamFs::kNone;
        const u32 find_err = d.ram_.find_path(resolved, node);
        if (find_err != 0) {
            fail(d, b, find_err, DOSFALSE);
            return false;
        }
        const u32 err = d.ram_.set_date(node, days, minute, tick);
        if (err != 0) {
            fail(d, b, err, DOSFALSE);
            return false;
        }
        native::set_result(b.machine(), DOSTRUE);
        return true;
    }

    static void set_file_date(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        if (m.cpu.d[1] == 0) {
            fail(d, b, ERROR_REQUIRED_ARG_MISSING, DOSFALSE);
            return;
        }
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            if (b.ok()) {
                native::set_result(m, DOSFALSE);
            }
            return;
        }
        const u32 cur = b.r32(d.cur().process + pr_CurrentDir);
        if (b.ok()) {
            set_file_date_impl(d, b, cur, name, m.cpu.d[2]);
        }
    }

    static void pkt_locate_object(Dos& d, Bus& b, u32 lock_bptr, u32 name_bstr, u32 mode,
                                  u8 zero_vol) {
        char name[kMaxName];
        if (!read_bstr_arg(d, b, name_bstr, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME, 0,
                           false)) {
            return;
        }
        u8 vol = Dos::kVolDf0;
        char resolved[Dos::kMaxPath];
        u32 error = 0;
        if (!resolve_from_lock(d, b, lock_bptr, name, vol, resolved, error, zero_vol)) {
            if (b.ok()) {
                fail(d, b, error, 0);
            }
            return;
        }
        DirEntry entry{};
        const u32 err = fs_find(d, vol, resolved, entry);
        if (err != 0) {
            fail(d, b, err, 0);
            return;
        }
        u32 out_bptr = 0;
        if (alloc_user_lock(d, b, resolved, entry, mode, out_bptr)) {
            set_io_err(d, b, 0);
            native::set_result(b.machine(), out_bptr);
        }
    }

    // SendPkt(packet D1, port D2, reply port D3): the packet's action is
    // done at once, as DoPkt does it, its results go in dp_Res1 and
    // dp_Res2, and its message comes back to the reply port for WaitPkt.
    static void send_pkt(void* ctx, Machine& m) {
        run_packet(of(ctx), m, m.cpu.d[1], m.cpu.d[2], m.cpu.d[3]);
    }

    // ReplyPkt(packet D1, result 1 D2, result 2 D3): the packet goes back to
    // the port it came from with the results set, and the process's own
    // port takes its place in dp_Port, so that replying it again sends it
    // here.
    static void reply_pkt(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 packet = m.cpu.d[1];
        const u32 message = b.r32(packet + dp_Link);
        const u32 to = b.r32(packet + dp_Port);
        const u32 mine = d.cur().process + pr_MsgPort;
        if (!b.ok() || message == 0) {
            return;
        }
        b.w32(packet + dp_Res1, m.cpu.d[2]);
        b.w32(packet + dp_Res2, m.cpu.d[3]);
        b.w32(packet + dp_Port, mine);
        b.w32(message + mn_ReplyPort, mine);
        if (b.ok() && to != 0) {
            d.exec_->post_message(to, message);
        }
    }

    // AbortPkt(port D1, packet D2): a packet is done as it is sent, so none
    // is ever in flight to abort. As on the real system the caller still
    // waits for the reply, which comes as it was.
    static void abort_pkt(void*, Machine&) {}

    // Does a packet at once and sends its message back to the reply port.
    static void run_packet(Dos& d, Machine& m, u32 packet, u32 port, u32 reply) {
        Bus b(m);
        const u32 message = b.r32(packet + dp_Link);
        u32 saved[8];
        for (u32 i = 0; i < 8; ++i) {
            saved[i] = m.cpu.d[i];
        }
        m.cpu.d[0] = 0;
        m.cpu.d[1] = port;
        m.cpu.d[2] = b.r32(packet + dp_Type);
        for (u32 i = 0; i < 4; ++i) {
            m.cpu.d[3 + i] = b.r32(packet + dp_Arg1 + i * 4);
        }
        if (!b.ok()) {
            return;
        }
        do_pkt(&d, m);
        const u32 res1 = m.cpu.d[0];
        const u32 res2 = b.r32(d.cur().process + pr_Result2);
        for (u32 i = 0; i < 8; ++i) {
            m.cpu.d[i] = saved[i];
        }
        b.w32(packet + dp_Res1, res1);
        b.w32(packet + dp_Res2, res2);
        b.w32(packet + dp_Port, reply);
        b.w32(message + mn_ReplyPort, reply);
        if (b.ok() && message != 0) {
            d.exec_->reply_message(message);
        }
    }

    // A packet put straight to a file system port with PutMsg is done as
    // SendPkt does it. Its reply goes to the packet's dp_Port, as a handler
    // sends it, and to the message's reply port when dp_Port is empty.
    static bool take_message(void* ctx, u32 port, u32 message) {
        Dos& d = of(ctx);
        u8 vol = 0;
        if (d.m_ == nullptr ||
            (!volume_of_port(d, port, vol) && (d.con_ == nullptr || !d.con_->owns(port)))) {
            return false;
        }
        Bus b(*d.m_);
        const u32 packet = b.r32(message + LN_NAME);
        if (packet == 0 || !b.ok()) {
            return false;
        }
        u32 reply = b.r32(packet + dp_Port);
        if (reply == 0) {
            reply = b.r32(message + mn_ReplyPort);
        }
        if (!b.ok()) {
            return false;
        }
        run_packet(d, *d.m_, packet, port, reply);
        return true;
    }

    // WaitPkt: the packet of the next message at the process's port.
    static void wait_pkt(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 port = d.cur().process + pr_MsgPort;
        u32 message = d.exec_->get_message(port);
        if (message == 0) {
            const u32 bit = b.r8(port + mp_SigBit);
            d.exec_->wait_for(1u << bit, 0);
            message = d.exec_->get_message(port);
        }
        const u32 packet = message != 0 ? b.r32(message + LN_NAME) : 0;
        if (b.ok()) {
            b.w32(d.cur().process + pr_Result2, packet != 0 ? b.r32(packet + dp_Res2) : 0);
            native::set_result(m, packet);
        }
    }

    // The slot a Read or Write packet names, dp_Arg1, with its length in
    // dp_Arg3: a file open on the packet's volume that the length does not
    // make negative. Anything else fails, with Res1 -1.
    static bool packet_file_slot(Dos& d, Bus& b, u32 slot, u32 length, u8 vol, u32& found) {
        if (slot >= d.files_.size() || d.files_[slot].stream != Dos::Stream::File ||
            d.files_[slot].entry.volume != vol) {
            fail(d, b, ERROR_INVALID_LOCK, 0xFFFFFFFF);
            return false;
        }
        if ((length & 0x80000000) != 0) {
            fail(d, b, ERROR_BAD_NUMBER, 0xFFFFFFFF);
            return false;
        }
        found = slot;
        return true;
    }

    static void do_pkt(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 port = m.cpu.d[1];
        const u32 action = m.cpu.d[2];
        const u32 arg1 = m.cpu.d[3];
        const u32 arg2 = m.cpu.d[4];
        const u32 arg3 = m.cpu.d[5];
        const u32 arg4 = m.cpu.d[6];
        const u32 guest_port = port == 0 ? 0 : native::guest_address(m, port);
        u8 port_vol = Dos::kVolDf0;
        if (d.con_ != nullptr && d.con_->owns(guest_port)) {
            u32 res2 = 0;
            const u32 res1 = d.con_->packet(guest_port, action, arg1, arg2, arg3, res2);
            set_io_err(d, b, res2);
            native::set_result(m, res1);
            return;
        }
        if (!volume_of_port(d, guest_port, port_vol)) {
            fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
            return;
        }
        switch (action) {
        case ACTION_RENAME_DISK: {
            char name[kMaxName];
            if (!read_bstr_arg(d, b, arg1, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                               DOSFALSE, false)) {
                return;
            }
            LockSet locks(*d.exec_);
            if (!take_dos_list(d, true, locks)) {
                return;
            }
            const u32 err = relabel_drive(d, b, port_vol, name);
            if (err != 0) {
                fail(d, b, err, DOSFALSE);
                return;
            }
            set_io_err(d, b, 0);
            native::set_result(m, DOSTRUE);
            return;
        }
        case ACTION_INHIBIT:
            if (!is_drive(port_vol) || !inhibit_drive(d, port_vol, arg1 != 0)) {
                fail(d, b, ERROR_OBJECT_IN_USE, DOSFALSE);
                return;
            }
            set_io_err(d, b, 0);
            native::set_result(m, DOSTRUE);
            return;
        case ACTION_DISK_INFO:
            if (fill_info_data(d, b, 0, arg1 << 2, port_vol)) {
                set_io_err(d, b, 0);
            }
            return;
        case ACTION_INFO:
            if (fill_info_data(d, b, arg1, arg2 << 2, port_vol)) {
                set_io_err(d, b, 0);
            }
            return;
        case ACTION_IS_FILESYSTEM:
            set_io_err(d, b, 0);
            native::set_result(m, DOSTRUE);
            return;
        case ACTION_CURRENT_VOLUME: {
            u8 vol = port_vol;
            if (port_vol == d.boot_vol_) {
                const u32 current = b.r32(d.cur().process + pr_CurrentDir);
                if (!b.ok()) {
                    return;
                }
                if (current != 0) {
                    const Dos::LockSlot* slot = find_lock_slot(d, current);
                    if (slot != nullptr) {
                        vol = slot->entry.volume;
                    }
                }
            }
            set_io_err(d, b, 0);
            native::set_result(m, volume_node(d, vol) >> 2);
            return;
        }
        case ACTION_SAME_LOCK:
            if (same_lock_impl(d, b, arg1, arg2, port_vol)) {
                set_io_err(d, b, 0);
            }
            return;
        case ACTION_LOCATE_OBJECT:
            pkt_locate_object(d, b, arg1, arg2, arg3, port_vol);
            return;
        case ACTION_FREE_LOCK:
            if (free_user_lock(d, arg1)) {
                set_io_err(d, b, 0);
                native::set_result(m, DOSTRUE);
            } else {
                fail(d, b, ERROR_INVALID_LOCK, DOSFALSE);
            }
            return;
        case ACTION_DELETE_OBJECT: {
            char name[kMaxName];
            if (read_bstr_arg(d, b, arg2, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                              DOSFALSE, false) &&
                delete_file_impl(d, b, arg1, name, port_vol)) {
                set_io_err(d, b, 0);
            }
            return;
        }
        case ACTION_RENAME_OBJECT: {
            char old_name[kMaxName];
            char new_name[kMaxName];
            if (read_bstr_arg(d, b, arg2, old_name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                              DOSFALSE, false) &&
                read_bstr_arg(d, b, arg4, new_name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                              DOSFALSE, false) &&
                rename_impl(d, b, arg1, old_name, arg3, new_name, port_vol)) {
                set_io_err(d, b, 0);
            }
            return;
        }
        case ACTION_CREATE_DIR: {
            char name[kMaxName];
            if (read_bstr_arg(d, b, arg2, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME, 0,
                              false) &&
                create_dir_impl(d, b, arg1, name, port_vol)) {
                set_io_err(d, b, 0);
            }
            return;
        }
        case ACTION_SET_PROTECT: {
            char name[kMaxName];
            if (read_bstr_arg(d, b, arg3, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                              DOSFALSE, false) &&
                set_protection_impl(d, b, arg2, name, arg4, port_vol)) {
                set_io_err(d, b, 0);
            }
            return;
        }
        case ACTION_SET_COMMENT: {
            char name[kMaxName];
            char comment[RamFs::kMaxComment + 1];
            if (read_bstr_arg(d, b, arg3, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                              DOSFALSE, false) &&
                read_bstr_arg(d, b, arg4, comment, RamFs::kMaxComment, ERROR_COMMENT_TOO_BIG,
                              DOSFALSE, true) &&
                set_comment_impl(d, b, arg2, name, comment, port_vol)) {
                set_io_err(d, b, 0);
            }
            return;
        }
        case ACTION_SET_DATE: {
            char name[kMaxName];
            if (read_bstr_arg(d, b, arg3, name, kMaxName - 1, ERROR_INVALID_COMPONENT_NAME,
                              DOSFALSE, false) &&
                set_file_date_impl(d, b, arg2, name, arg4, port_vol)) {
                set_io_err(d, b, 0);
            }
            return;
        }
        case ACTION_COPY_DIR:
            if (dup_lock_impl(d, b, arg1)) {
                set_io_err(d, b, 0);
            }
            return;
        case ACTION_PARENT:
            if (parent_dir_impl(d, b, arg1)) {
                set_io_err(d, b, 0);
            }
            return;
        case ACTION_EXAMINE_OBJECT:
            if (examine_impl(d, b, arg1, arg2 << 2, port_vol)) {
                fib_to_bstrs(b, arg2 << 2);
                set_io_err(d, b, 0);
            }
            return;
        case ACTION_EXAMINE_NEXT:
            if (ex_next_impl(d, b, arg1, arg2 << 2, port_vol)) {
                fib_to_bstrs(b, arg2 << 2);
                set_io_err(d, b, 0);
            }
            return;
        case ACTION_READ: {
            u32 slot = 0;
            if (!packet_file_slot(d, b, arg1, arg3, port_vol, slot)) {
                return;
            }
            const u32 avail = available_bytes(d, d.files_[slot]);
            const u32 n = arg3 < avail ? arg3 : avail;
            if (n == 0) {
                set_io_err(d, b, 0);
                native::set_result(m, 0);
                return;
            }
            u8* to = b.bytes_at(arg2, n);
            if (to == nullptr) {
                return;
            }
            u32 got = 0;
            const bool ok = read_from_slot(d, b, slot, to, n, got);
            wrote_guest(m, arg2, ok ? got : n);
            if (ok) {
                set_io_err(d, b, 0);
            }
            native::set_result(m, ok ? got : 0xFFFFFFFF);
            return;
        }
        case ACTION_WRITE: {
            u32 slot = 0;
            if (!packet_file_slot(d, b, arg1, arg3, port_vol, slot)) {
                return;
            }
            const u8* from = arg3 != 0 ? b.bytes_at(arg2, arg3) : nullptr;
            if (arg3 != 0 && from == nullptr) {
                return;
            }
            const bool ok = write_slot(d, b, slot, from, arg3);
            if (ok) {
                set_io_err(d, b, 0);
            }
            native::set_result(m, ok ? arg3 : 0xFFFFFFFF);
            return;
        }
        default:
            log_unknown_pkt(d, action);
            fail(d, b, ERROR_ACTION_NOT_KNOWN, DOSFALSE);
            return;
        }
    }

    // --- loading ---------------------------------------------------------------

    static void unload(Dos& d, u32 seglist) {
        const GuestMemory& mem = d.m_->mem;
        // Code a library vector jumps into (SetFunction) stays loaded, as
        // the program that patched it left it.
        {
            u32 at = seglist;
            for (u32 n = 0; at != 0 && n < kMaxHunks; ++n) {
                const u64 link = native::guest_address(*d.m_, at << 2);
                u32 size = 0;
                u32 next = 0;
                if (link < 4 || link + 4 > mem.ram_size ||
                    !mem.read32(static_cast<u32>(link - 4), size) ||
                    !mem.read32(static_cast<u32>(link), next)) {
                    break;
                }
                if (d.exec_->function_set_within(static_cast<u32>(link - 4),
                                                 static_cast<u32>(link - 4) + size)) {
                    LogLine().text("dos: seglist ").hex(seglist)
                        .text(" kept loaded, a library vector jumps into it").send();
                    return;
                }
                at = next;
            }
        }
        u32 bptr = seglist;
        for (u32 n = 0; bptr != 0; ++n) {
            if (n == kMaxHunks) {
                LogLine().text("dos: unloaded only the first ").dec(kMaxHunks)
                    .text(" segments of seglist ").hex(seglist).send();
                break;
            }
            // The seglist may come from the guest: the link goes through
            // the address mask as the 68000's would.
            const u64 link = native::guest_address(*d.m_, bptr << 2);
            u32 size = 0;
            u32 next = 0;
            if (link < 4 || link + 4 > mem.ram_size ||
                !mem.read32(static_cast<u32>(link - 4), size) ||
                !mem.read32(static_cast<u32>(link), next)) {
                break;
            }
            d.exec_->free_mem(static_cast<u32>(link - 4), size);
            bptr = next;
        }
        d.m_->jit->flush();
    }

    static void load_seg_lvo(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        char name[kMaxName];
        if (!read_name(d, b, m.cpu.d[1], name)) {
            native::set_result(m, 0);
            return;
        }
        const u32 seglist = d.load_seg_body(name);
        native::set_result(m, seglist);
        // D1 has it too, where the overlay manager reads it.
        m.cpu.d[1] = seglist;
    }

    static void unload_seg(void* ctx, Machine& m) {
        unload(of(ctx), m.cpu.d[1]);
        native::set_result(m, DOSTRUE);
    }

    // exec's loader of libraries and devices: the caller's IoErr stays as
    // it was, whether the file is there or not.
    static bool load_segment(void* ctx, const char* path, u32& seglist) {
        Dos& d = of(ctx);
        Bus b(*d.m_);
        const u32 process = d.cur().process;
        const u32 io_err = process != 0 ? b.r32(process + pr_Result2) : 0;
        seglist = d.load_seg(path);
        if (process != 0 && b.ok()) {
            b.w32(process + pr_Result2, io_err);
        }
        return seglist != 0;
    }

    // --- ReadArgs --------------------------------------------------------------

    // The next line of the console's input, its newline included; false if
    // it is longer than a line can be (it is read all the same).
    static bool console_line(Dos& d, ArgLine& line) {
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

    static bool is_question(const ArgLine& line) {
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
    static void read_args(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 tmpl_addr = m.cpu.d[1];
        const u32 array = m.cpu.d[2];
        u32 rdargs = m.cpu.d[3];

        ArgResult r;
        r.items = 1;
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
            r.items += c == ',' ? 1 : 0;
        }
        if (r.items > kMaxItems) {
            fail(d, b, ERROR_BAD_TEMPLATE, 0);
            return;
        }
        for (u8& f : r.flags) {
            f = 0;
        }
        for (u32 i = 0, item = 0; i < tl; ++i) {
            if (r.tmpl[i] == ',') {
                ++item;
            } else if (r.tmpl[i] == '/') {
                r.flags[item] |= modifier_flags(r.tmpl[i + 1]);  // tmpl[tl] is the NUL
            }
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

    static void free_args(void* ctx, Machine& m) {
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
    static void end_args_of(Dos& d, u32 owner, bool release) {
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

    static void find_arg(void* ctx, Machine& m) {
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

    struct ItemSource {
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

    static void read_item(void* ctx, Machine& m) {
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

    // --- processes ---------------------------------------------------------

    // The next item of the tag list at item that is no control tag: TAG_IGNORE
    // is passed over, TAG_MORE continues at the list in its ti_Data, TAG_SKIP
    // passes over itself and ti_Data more items, and TAG_DONE or a null list
    // ends it. item is left after the item returned.
    static u32 next_tag(Bus& b, u32& item, u32& budget) {
        for (; budget != 0; --budget) {
            if (item == 0) {
                return 0;
            }
            const u32 tag = b.r32(item + ti_Tag);
            if (!b.ok()) {
                return 0;
            }
            switch (tag) {
            case TAG_DONE:
                return 0;
            case TAG_IGNORE:
                item += ti_SIZEOF;
                break;
            case TAG_MORE:
                item = b.r32(item + ti_Data);
                break;
            case TAG_SKIP:
                item += ti_SIZEOF * (b.r32(item + ti_Data) + 1);
                break;
            default: {
                const u32 found = item;
                item += ti_SIZEOF;
                --budget;
                return found;
            }
            }
        }
        return 0;
    }

    struct ProcTags {
        u32 seglist = 0;
        bool has_seglist = false;
        bool free_seglist = false;
        bool free_seglist_set = false;
        u32 entry = 0;
        u32 input = 0;
        u32 output = 0;
        bool close_input = true;
        bool close_output = true;
        u32 current_dir = 0;
        u32 home_dir = 0;
        u32 stack = 0;
        u32 name = 0;
        u32 priority = 0;
        u32 cli = 0;
        u32 command_name = 0;
        u32 arguments = 0;
    };

    static bool read_proc_tags(Bus& b, u32 list, ProcTags& t) {
        u32 item = list;
        u32 budget = Utility::kMaxTagItems;
        for (;;) {
            const u32 found = next_tag(b, item, budget);
            if (found == 0) {
                return b.ok();
            }
            const u32 tag = b.r32(found + ti_Tag);
            const u32 data = b.r32(found + ti_Data);
            if (!b.ok()) {
                return false;
            }
            switch (tag) {
            case NP_Seglist:
                t.seglist = data;
                t.has_seglist = true;
                break;
            case NP_FreeSeglist:
                t.free_seglist = data != 0;
                t.free_seglist_set = true;
                break;
            case NP_Entry: t.entry = data; break;
            case NP_Input: t.input = data; break;
            case NP_Output: t.output = data; break;
            case NP_CloseInput: t.close_input = data != 0; break;
            case NP_CloseOutput: t.close_output = data != 0; break;
            case NP_CurrentDir: t.current_dir = data; break;
            case NP_HomeDir: t.home_dir = data; break;
            case NP_StackSize: t.stack = data; break;
            case NP_Name: t.name = data; break;
            case NP_Priority: t.priority = data; break;
            case NP_Cli: t.cli = data; break;
            case NP_CommandName: t.command_name = data; break;
            case NP_Arguments: t.arguments = data; break;
            default: break;
            }
        }
    }

    struct SysTags {
        u32 input = 0;
        u32 output = 0;
        bool asynch = false;
    };

    static bool read_sys_tags(Bus& b, u32 list, SysTags& t) {
        u32 item = list;
        u32 budget = Utility::kMaxTagItems;
        for (;;) {
            const u32 found = next_tag(b, item, budget);
            if (found == 0) {
                return b.ok();
            }
            const u32 tag = b.r32(found + ti_Tag);
            const u32 data = b.r32(found + ti_Data);
            if (!b.ok()) {
                return false;
            }
            switch (tag) {
            case SYS_Input: t.input = data; break;
            case SYS_Output: t.output = data; break;
            case SYS_Asynch: t.asynch = data != 0; break;
            default: break;
            }
        }
    }

    // Runs seglist in the current process with the argument line, saving and
    // restoring the process's argument state. Returns D0, or Exit's code, or
    // -1 when the run ended another way.
    static u32 run_seg(Dos& d, Bus& b, u32 seglist, const char* args, u32 length, u32 input,
                       u32 output, u32 stack_bytes = Dos::kStackBytes) {
        Dos::ProcContext& p = d.cur();
        if (p.args == 0) {
            return 0xFFFFFFFF;
        }
        if (!d.exec_->enter_nested_run()) {
            d.set_context_error(p, ERROR_NO_FREE_STORE);
            return 0xFFFFFFFF;
        }
        if (stack_bytes < 1024) {
            stack_bytes = 1024;
        }
        const u32 stack = d.exec_->alloc_mem(stack_bytes, MEMF_PUBLIC | MEMF_CLEAR);
        if (stack == 0) {
            d.set_context_error(p, ERROR_NO_FREE_STORE);
            d.exec_->leave_nested_run();
            return 0xFFFFFFFF;
        }
        char saved_input[Dos::kMaxArgs + 2];
        char saved_args[Dos::kMaxArgs + 2];
        for (u32 i = 0; i < Dos::kMaxArgs + 2; ++i) {
            saved_input[i] = p.input[i];
            saved_args[i] = static_cast<char>(b.r8(p.args + i));
        }
        const u32 saved_length = p.input_length;
        const u32 saved_pos = p.input_pos;
        const u32 saved_pr_args = b.r32(p.process + pr_Arguments);
        const u32 saved_cis = b.r32(p.process + pr_CIS);
        const u32 saved_cos = b.r32(p.process + pr_COS);
        const u32 saved_lower = b.r32(p.process + TC_SPLOWER);
        const u32 saved_upper = b.r32(p.process + TC_SPUPPER);
        const u32 saved_spreg = b.r32(p.process + TC_SPREG);
        const u32 saved_return_addr = b.r32(p.process + pr_ReturnAddr);
        const u32 saved_stack_size = b.r32(p.process + pr_StackSize);
        const bool saved_running = p.running;
        const bool saved_exited = p.exited;
        const u32 saved_exit_code = p.exit_code;
        u32 n = 0;
        for (; n < length && n < Dos::kMaxArgs; ++n) {
            p.input[n] = args[n];
            b.w8(p.args + n, static_cast<u8>(args[n]));
        }
        if (n == 0 || p.input[n - 1] != '\n') {
            p.input[n] = '\n';
            b.w8(p.args + n, '\n');
            ++n;
        }
        p.input[n] = '\0';
        p.input_length = n;
        p.input_pos = 0;
        b.w8(p.args + n, 0);
        b.w32(p.process + pr_Arguments, p.args);
        if (input != 0) {
            b.w32(p.process + pr_CIS, input);
        }
        if (output != 0) {
            b.w32(p.process + pr_COS, output);
        }
        p.running = true;
        p.exited = false;
        p.exit_code = 0;
        const u32 top = stack + stack_bytes;
        b.w32(top - 4, stack_bytes);
        b.w32(p.process + TC_SPLOWER, stack);
        b.w32(p.process + TC_SPUPPER, top);
        b.w32(p.process + TC_SPREG, top - 8);
        b.w32(p.process + pr_ReturnAddr, top - 4);
        b.w32(p.process + pr_StackSize, stack_bytes);
        CpuState saved_cpu = d.m_->cpu;
        CpuState& cpu = d.m_->cpu;
        cpu.exit = ExitReason::None;
        for (u32 i = 0; i < 8; ++i) {
            cpu.d[i] = 0;
            cpu.a[i] = 0;
        }
        cpu.d[0] = n;
        cpu.a[0] = p.args;
        // A BCPL command's first jump through A5 reaches the unsupported
        // stub; other programs never look at its initial value.
        cpu.a[5] = d.bcpl_stub_;
        cpu.a[7] = top - 4;
        const GuestRun guest(*d.exec_);
        // The command goes on as its caller's code does, preempted and without
        // the system's lock, unless something needs that held. A task with no
        // Process of its own runs it on the boot Process's state, which it has
        // to put back before that Process's own task goes on with it.
        const bool open = p.process == d.exec_->this_task() && d.exec_->may_open_run();
        const ExitReason why = d.m_->jit->call_guest((seglist << 2) + 4, ~0ull, open);
        // As after a command of run_command_in: the context may be another's.
        if (d.exec_->leave_if_removed()) {
            return 0xFFFFFFFF;
        }
        u32 rc = 0xFFFFFFFF;
        if (why == ExitReason::Returned) {
            rc = cpu.d[0];
        } else if (why == ExitReason::Halt && p.exited) {
            rc = p.exit_code;
            cpu.exit = ExitReason::None;
        }
        const bool ended = why == ExitReason::Returned ||
                           (why == ExitReason::Halt && p.exited);
        d.m_->cpu = saved_cpu;
        if (!ended) {
            d.m_->cpu.exit = why;
        }
        p.input_length = saved_length;
        p.input_pos = saved_pos;
        for (u32 i = 0; i < Dos::kMaxArgs + 2; ++i) {
            p.input[i] = saved_input[i];
            b.w8(p.args + i, static_cast<u8>(saved_args[i]));
        }
        b.w32(p.process + pr_Arguments, saved_pr_args);
        b.w32(p.process + pr_CIS, saved_cis);
        b.w32(p.process + pr_COS, saved_cos);
        b.w32(p.process + TC_SPLOWER, saved_lower);
        b.w32(p.process + TC_SPUPPER, saved_upper);
        b.w32(p.process + TC_SPREG, saved_spreg);
        b.w32(p.process + pr_ReturnAddr, saved_return_addr);
        b.w32(p.process + pr_StackSize, saved_stack_size);
        p.running = saved_running;
        p.exited = saved_exited;
        p.exit_code = saved_exit_code;
        d.exec_->free_mem(stack, stack_bytes);
        d.exec_->leave_nested_run();
        return rc;
    }

    static void create_proc(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        char name[kMaxName];
        name[0] = '\0';
        if (m.cpu.d[1] != 0 && !b.string(m.cpu.d[1], name, sizeof name)) {
            native::set_result(m, 0);
            return;
        }
        Dos::NewProcess spec{};
        spec.name = name;
        spec.seglist = m.cpu.d[3];
        spec.free_seglist = false;
        spec.stack_bytes = m.cpu.d[4] != 0 ? m.cpu.d[4] : Dos::kStackBytes;
        spec.close_input = true;
        spec.close_output = true;
        spec.args = "";
        spec.command_name = name;
        spec.cli = false;
        spec.priority = m.cpu.d[2];
        u32 process = 0;
        u32 cli = 0;
        if (!d.spawn_process(spec, process, cli)) {
            native::set_result(m, 0);
            return;
        }
        native::set_result(m, process + pr_MsgPort);
    }

    static void create_new_proc(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        ProcTags t{};
        if (!read_proc_tags(b, m.cpu.d[1], t)) {
            native::set_result(m, 0);
            return;
        }
        char name[kMaxName];
        char command_name[kMaxName];
        char args[Dos::kMaxArgs + 1];
        name[0] = '\0';
        command_name[0] = '\0';
        args[0] = '\0';
        if ((t.name != 0 && !b.string(t.name, name, sizeof name)) ||
            (t.command_name != 0 && !b.string(t.command_name, command_name,
                                             sizeof command_name)) ||
            (t.arguments != 0 && !b.string(t.arguments, args, sizeof args))) {
            native::set_result(m, 0);
            return;
        }
        Dos::NewProcess spec{};
        spec.name = name;
        spec.seglist = t.seglist;
        spec.free_seglist = t.has_seglist && (t.free_seglist_set ? t.free_seglist : true);
        spec.entry = t.entry;
        spec.stack_bytes = t.stack != 0 ? t.stack : Dos::kStackBytes;
        spec.input = t.input;
        spec.output = t.output;
        spec.close_input = t.close_input;
        spec.close_output = t.close_output;
        spec.current_dir = t.current_dir;
        spec.home_dir = t.home_dir;
        spec.args = args;
        spec.command_name = command_name;
        spec.cli = t.cli != 0;
        spec.priority = t.priority;
        u32 process = 0;
        u32 cli = 0;
        if (!d.spawn_process(spec, process, cli)) {
            native::set_result(m, 0);
            return;
        }
        native::set_result(m, process);
    }

    static void run_command_native(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        const u32 seglist = m.cpu.d[1];
        if (seglist == 0) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        char args[Dos::kMaxArgs];
        u32 length = 0;
        const u32 given = m.cpu.d[4];
        for (; length < given && length < Dos::kMaxArgs; ++length) {
            const u32 c = b.r8(m.cpu.d[3] + length);
            if (!b.ok()) {
                native::set_result(m, 0xFFFFFFFF);
                return;
            }
            args[length] = static_cast<char>(c);
        }
        if (given > Dos::kMaxArgs) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        native::set_result(
            m, run_seg(d, b, seglist, args, length, 0, 0, d.stack_size_of(d.cur())));
    }

    // Takes <file, >file and >>file out of args, outside quotes, into the
    // input and output file names. False when a name is missing or too long.
    static bool split_redirects(const char* args, char (&clean)[Dos::kMaxArgs + 1],
                                char (&in)[Dos::kMaxPath], char (&out)[Dos::kMaxPath],
                                bool& append) {
        in[0] = '\0';
        out[0] = '\0';
        append = false;
        u32 n = 0;
        bool quoted = false;
        while (*args != '\0') {
            const char c = *args;
            if (c == '"') {
                quoted = !quoted;
            }
            if (!quoted && (c == '<' || c == '>')) {
                ++args;
                if (c == '>' && *args == '>') {
                    append = true;
                    ++args;
                }
                while (*args == ' ' || *args == '\t') {
                    ++args;
                }
                char (&target)[Dos::kMaxPath] = c == '<' ? in : out;
                u32 t = 0;
                const bool name_quoted = *args == '"';
                if (name_quoted) {
                    ++args;
                }
                while (*args != '\0' && (name_quoted ? *args != '"' : (*args != ' ' && *args != '\t'))) {
                    if (t + 1 >= Dos::kMaxPath) {
                        return false;
                    }
                    target[t++] = *args++;
                }
                if (name_quoted && *args == '"') {
                    ++args;
                }
                target[t] = '\0';
                if (t == 0) {
                    return false;
                }
                continue;
            }
            if (n + 1 >= sizeof clean) {
                return false;
            }
            clean[n++] = c;
            ++args;
        }
        clean[n] = '\0';
        return true;
    }

    // Runs a command line in the current process, or as a background CLI
    // process when asynch is true. False when the command is not found or
    // could not be loaded; rc is its return code otherwise.
    static bool run_command_line(Dos& d, Bus& b, u32 command, u32 input, u32 output, bool asynch,
                                 u32& rc) {
        rc = 0xFFFFFFFF;
        char line[Dos::kMaxArgs + 1];
        if (command == 0 || !b.string(command, line, sizeof line)) {
            return false;
        }
        char word[kMaxName];
        const char* s = line;
        while (*s == ' ' || *s == '\t') {
            ++s;
        }
        u32 w = 0;
        while (*s != '\0' && *s != ' ' && *s != '\t' && w + 1 < sizeof word) {
            word[w++] = *s++;
        }
        word[w] = '\0';
        while (*s == ' ' || *s == '\t') {
            ++s;
        }
        if (word[0] == '\0') {
            return false;
        }
        if (same_name(word, w, "RESIDENT")) {
            rc = d.resident_command(s);
            return true;
        }
        // The new shell reads its own window; the window and FROM script
        // the arguments may name are left to the shell's defaults.
        if (same_name(word, w, "NEWSHELL") && d.new_shell_ != nullptr) {
            rc = d.new_shell_(d.new_shell_ctx_) ? 0u : 20u;
            return true;
        }
        char clean[Dos::kMaxArgs + 1];
        char redirect_in[Dos::kMaxPath];
        char redirect_out[Dos::kMaxPath];
        bool append = false;
        if (!asynch && split_redirects(s, clean, redirect_in, redirect_out, append)) {
            s = clean;
        } else {
            redirect_in[0] = '\0';
            redirect_out[0] = '\0';
        }
        char path[Dos::kMaxPath];
        if (!d.find_command(word, path, sizeof path, d.cur().process)) {
            return false;
        }
        const u32 seglist = d.load_seg(path);
        if (seglist == 0) {
            return false;
        }
        u32 opened_in = 0;
        u32 opened_out = 0;
        if (redirect_in[0] != '\0') {
            opened_in = d.open_redirection(redirect_in, false, false);
            if (opened_in == 0) {
                d.unload_seg(seglist);
                return false;
            }
            input = opened_in;
        }
        if (redirect_out[0] != '\0') {
            opened_out = d.open_redirection(redirect_out, true, append);
            if (opened_out == 0) {
                d.close_redirection(opened_in);
                d.unload_seg(seglist);
                return false;
            }
            output = opened_out;
        }
        if (asynch) {
            Dos::NewProcess spec{};
            spec.name = path;
            spec.seglist = seglist;
            spec.free_seglist = true;
            spec.stack_bytes = Dos::kStackBytes;
            spec.input = input;
            spec.output = output;
            spec.close_input = input == 0;
            spec.close_output = output == 0;
            spec.args = s;
            spec.command_name = path;
            spec.cli = true;
            spec.home_dir = DosOps::program_dir_lock(d, b, path, d.cur().process);
            u32 process = 0;
            u32 cli = 0;
            if (!d.spawn_process(spec, process, cli)) {
                DosOps::free_user_lock(d, spec.home_dir);
                d.unload_seg(seglist);
                return false;
            }
            rc = 0;
            return true;
        }
        rc = run_seg(d, b, seglist, s, length_of(s), input, output,
                     d.stack_size_of(d.cur()));
        d.unload_seg(seglist);
        d.close_redirection(opened_in);
        d.close_redirection(opened_out);
        return true;
    }

    static void system_tag_list(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        SysTags t{};
        if (!read_sys_tags(b, m.cpu.d[2], t)) {
            native::set_result(m, 0xFFFFFFFF);
            return;
        }
        u32 rc = 0xFFFFFFFF;
        run_command_line(d, b, m.cpu.d[1], t.input, t.output, t.asynch, rc);
        native::set_result(m, rc);
    }

    static void execute_native(void* ctx, Machine& m) {
        Dos& d = of(ctx);
        Bus b(m);
        u32 rc = 0;
        const bool ran = run_command_line(d, b, m.cpu.d[1], m.cpu.d[2], m.cpu.d[3], false, rc);
        native::set_result(m, ran ? DOSTRUE : 0);
    }

    static void cleanup_command(Dos& d, u32 process, u32 saved_current_dir, u32 saved_home_dir,
                                u32 saved_cis, u32 saved_cos, u32 owner) {
        d.m_->mem.write32(process + pr_CurrentDir, saved_current_dir);
        u32 cur_cis = 0;
        if (d.m_->mem.read32(process + pr_CIS, cur_cis)) {
            const i64 slot = handle_slot(d, cur_cis);
            if (slot > static_cast<i64>(kConsoleOut) && d.files_[slot].owner == owner) {
                d.m_->mem.write32(process + pr_CIS, saved_cis);
            }
        }
        u32 cur_cos = 0;
        if (d.m_->mem.read32(process + pr_COS, cur_cos)) {
            const i64 slot = handle_slot(d, cur_cos);
            if (slot > static_cast<i64>(kConsoleOut) && d.files_[slot].owner == owner) {
                d.m_->mem.write32(process + pr_COS, saved_cos);
            }
        }
        d.anchors_.remove_if([&d, owner](Dos::AnchorSlot& a) {
            if (a.owner != owner) {
                return false;
            }
            release_anchor_slot(d, a);
            return true;
        });
        for (u32 i = kConsoleOut + 1; i < d.files_.size(); ++i) {
            if (d.files_[i].stream != Dos::Stream::Closed && d.files_[i].owner == owner) {
                release_entry(d, d.files_[i].entry);
                close_slot(d, i);
            }
        }
        for (u32 i = 0; i < d.lock_slots_.size(); ++i) {
            if (d.lock_slots_[i].used && d.lock_slots_[i].owner == owner &&
                DosOps::lock_bptr(d, i) != saved_current_dir &&
                DosOps::lock_bptr(d, i) != saved_home_dir) {
                release_entry(d, d.lock_slots_[i].entry);
                d.lock_slots_[i].used = false;
                d.lock_slots_[i].owner = 0;
                d.lock_slots_[i].exclusive = false;
            }
        }
    }

    static void free_paths(Dos& d, Dos::ProcContext& p) {
        constexpr u32 kPathNodeBytes = 8;
        for (u32 i = 0; i < p.path_count && i < Dos::kMaxPathDirs; ++i) {
            free_user_lock(d, p.path_locks[i]);
            if (p.path_nodes[i] != 0) {
                d.exec_->free_mem(p.path_nodes[i], kPathNodeBytes);
            }
        }
        p.path_count = 0;
    }
};

namespace {

struct DosFunction {
    u32 lvo;
    m68k::NativeFn fn;
    const char* name;
};

constexpr DosFunction kDosFunctions[] = {
    {dos_lvo::Open, DosOps::open, "Open"},
    {dos_lvo::Close, DosOps::close, "Close"},
    {dos_lvo::StartNotify, DosOps::start_notify, "StartNotify"},
    {dos_lvo::EndNotify, DosOps::end_notify, "EndNotify"},
    {dos_lvo::Read, DosOps::read, "Read"},
    {dos_lvo::Write, DosOps::write, "Write"},
    {dos_lvo::Input, DosOps::input, "Input"},
    {dos_lvo::Output, DosOps::output, "Output"},
    {dos_lvo::Seek, DosOps::seek, "Seek"},
    {dos_lvo::DeleteFile, DosOps::delete_file, "DeleteFile"},
    {dos_lvo::Rename, DosOps::rename_lvo, "Rename"},
    {dos_lvo::Lock, DosOps::lock, "Lock"},
    {dos_lvo::UnLock, DosOps::unlock, "UnLock"},
    {dos_lvo::DupLock, DosOps::dup_lock, "DupLock"},
    {dos_lvo::Examine, DosOps::examine, "Examine"},
    {dos_lvo::ExNext, DosOps::ex_next, "ExNext"},
    {dos_lvo::Info, DosOps::info, "Info"},
    {dos_lvo::CreateDir, DosOps::create_dir, "CreateDir"},
    {dos_lvo::CurrentDir, DosOps::current_dir, "CurrentDir"},
    {dos_lvo::IoErr, DosOps::io_err, "IoErr"},
    {dos_lvo::CreateProc, DosOps::create_proc, "CreateProc"},
    {dos_lvo::Exit, DosOps::exit, "Exit"},
    {dos_lvo::LoadSeg, DosOps::load_seg_lvo, "LoadSeg"},
    {dos_lvo::UnLoadSeg, DosOps::unload_seg, "UnLoadSeg"},
    {dos_lvo::SetComment, DosOps::set_comment, "SetComment"},
    {dos_lvo::SetProtection, DosOps::set_protection, "SetProtection"},
    {dos_lvo::SetOwner, DosOps::set_owner, "SetOwner"},
    {dos_lvo::DateStamp, DosOps::date_stamp, "DateStamp"},
    {dos_lvo::Delay, DosOps::delay, "Delay"},
    {dos_lvo::WaitForChar, DosOps::wait_for_char, "WaitForChar"},
    {dos_lvo::ParentDir, DosOps::parent_dir, "ParentDir"},
    {dos_lvo::IsInteractive, DosOps::is_interactive, "IsInteractive"},
    {dos_lvo::Execute, DosOps::execute_native, "Execute"},
    {dos_lvo::AllocDosObject, DosOps::alloc_dos_object, "AllocDosObject"},
    {dos_lvo::FreeDosObject, DosOps::free_dos_object, "FreeDosObject"},
    {dos_lvo::DoPkt, DosOps::do_pkt, "DoPkt"},
    {dos_lvo::SelectInput, DosOps::select_input, "SelectInput"},
    {dos_lvo::SelectOutput, DosOps::select_output, "SelectOutput"},
    {dos_lvo::FGetC, DosOps::fget_c, "FGetC"},
    {dos_lvo::FPutC, DosOps::fput_c, "FPutC"},
    {dos_lvo::UnGetC, DosOps::unget_c, "UnGetC"},
    {dos_lvo::FRead, DosOps::fread, "FRead"},
    {dos_lvo::FWrite, DosOps::fwrite, "FWrite"},
    {dos_lvo::FGets, DosOps::fgets, "FGets"},
    {dos_lvo::FPuts, DosOps::fputs, "FPuts"},
    {dos_lvo::VFWritef, DosOps::vfwritef, "VFWritef"},
    {dos_lvo::VFPrintf, DosOps::vfprintf, "VFPrintf"},
    {dos_lvo::Flush, DosOps::flush, "Flush"},
    {dos_lvo::SetVBuf, DosOps::set_vbuf, "SetVBuf"},
    {dos_lvo::DupLockFromFH, DosOps::dup_lock_from_fh, "DupLockFromFH"},
    {dos_lvo::OpenFromLock, DosOps::open_from_lock, "OpenFromLock"},
    {dos_lvo::ParentOfFH, DosOps::parent_of_fh, "ParentOfFH"},
    {dos_lvo::ExamineFH, DosOps::examine_fh, "ExamineFH"},
    {dos_lvo::SetFileDate, DosOps::set_file_date, "SetFileDate"},
    {dos_lvo::NameFromLock, DosOps::name_from_lock, "NameFromLock"},
    {dos_lvo::NameFromFH, DosOps::name_from_fh, "NameFromFH"},
    {dos_lvo::SplitName, DosOps::split_name, "SplitName"},
    {dos_lvo::SameLock, DosOps::same_lock, "SameLock"},
    {dos_lvo::SetMode, DosOps::set_mode, "SetMode"},
    {dos_lvo::ChangeMode, DosOps::change_mode, "ChangeMode"},
    {dos_lvo::ExAll, DosOps::ex_all, "ExAll"},
    {dos_lvo::SetFileSize, DosOps::set_file_size, "SetFileSize"},
    {dos_lvo::SetIoErr, DosOps::set_io_err_lvo, "SetIoErr"},
    {dos_lvo::Fault, DosOps::fault, "Fault"},
    {dos_lvo::PrintFault, DosOps::print_fault, "PrintFault"},
    {dos_lvo::ErrorReport, DosOps::error_report, "ErrorReport"},
    {dos_lvo::Cli, DosOps::cli, "Cli"},
    {dos_lvo::CreateNewProc, DosOps::create_new_proc, "CreateNewProc"},
    {dos_lvo::RunCommand, DosOps::run_command_native, "RunCommand"},
    {dos_lvo::GetConsoleTask, DosOps::get_console_task, "GetConsoleTask"},
    {dos_lvo::SetConsoleTask, DosOps::set_console_task, "SetConsoleTask"},
    {dos_lvo::GetFileSysTask, DosOps::get_file_sys_task, "GetFileSysTask"},
    {dos_lvo::SetFileSysTask, DosOps::set_file_sys_task, "SetFileSysTask"},
    {dos_lvo::GetArgStr, DosOps::get_arg_str, "GetArgStr"},
    {dos_lvo::SetArgStr, DosOps::set_arg_str, "SetArgStr"},
    {dos_lvo::FindCliProc, DosOps::find_cli_proc, "FindCliProc"},
    {dos_lvo::MaxCli, DosOps::max_cli, "MaxCli"},
    {dos_lvo::SetCurrentDirName, DosOps::set_current_dir_name, "SetCurrentDirName"},
    {dos_lvo::GetCurrentDirName, DosOps::get_current_dir_name, "GetCurrentDirName"},
    {dos_lvo::SetProgramName, DosOps::set_program_name, "SetProgramName"},
    {dos_lvo::GetProgramName, DosOps::get_program_name, "GetProgramName"},
    {dos_lvo::SendPkt, DosOps::send_pkt, "SendPkt"},
    {dos_lvo::WaitPkt, DosOps::wait_pkt, "WaitPkt"},
    {dos_lvo::ReplyPkt, DosOps::reply_pkt, "ReplyPkt"},
    {dos_lvo::AbortPkt, DosOps::abort_pkt, "AbortPkt"},
    {dos_lvo::SetProgramDir, DosOps::set_program_dir, "SetProgramDir"},
    {dos_lvo::GetProgramDir, DosOps::get_program_dir, "GetProgramDir"},
    {dos_lvo::SetPrompt, DosOps::set_prompt, "SetPrompt"},
    {dos_lvo::GetPrompt, DosOps::get_prompt, "GetPrompt"},
    {dos_lvo::SystemTagList, DosOps::system_tag_list, "SystemTagList"},
    {dos_lvo::AssignLock, DosOps::assign_lock, "AssignLock"},
    {dos_lvo::AssignLate, DosOps::assign_late, "AssignLate"},
    {dos_lvo::AssignPath, DosOps::assign_path, "AssignPath"},
    {dos_lvo::AssignAdd, DosOps::assign_add, "AssignAdd"},
    {dos_lvo::RemAssignList, DosOps::rem_assign_list, "RemAssignList"},
    {dos_lvo::DeviceProc, DosOps::device_proc, "DeviceProc"},
    {dos_lvo::GetDeviceProc, DosOps::get_device_proc, "GetDeviceProc"},
    {dos_lvo::FreeDeviceProc, DosOps::free_device_proc, "FreeDeviceProc"},
    {dos_lvo::LockDosList, DosOps::lock_dos_list, "LockDosList"},
    {dos_lvo::UnLockDosList, DosOps::unlock_dos_list, "UnLockDosList"},
    {dos_lvo::AttemptLockDosList, DosOps::attempt_lock_dos_list, "AttemptLockDosList"},
    {dos_lvo::RemDosEntry, DosOps::rem_dos_entry, "RemDosEntry"},
    {dos_lvo::AddDosEntry, DosOps::add_dos_entry, "AddDosEntry"},
    {dos_lvo::FindDosEntry, DosOps::find_dos_entry, "FindDosEntry"},
    {dos_lvo::MakeDosEntry, DosOps::make_dos_entry, "MakeDosEntry"},
    {dos_lvo::FreeDosEntry, DosOps::free_dos_entry, "FreeDosEntry"},
    {dos_lvo::Relabel, DosOps::relabel, "Relabel"},
    {dos_lvo::Inhibit, DosOps::inhibit, "Inhibit"},
    {dos_lvo::AddBuffers, DosOps::add_buffers, "AddBuffers"},
    {dos_lvo::NextDosEntry, DosOps::next_dos_entry, "NextDosEntry"},
    {dos_lvo::IsFileSystem, DosOps::is_file_system, "IsFileSystem"},
    {dos_lvo::CompareDates, DosOps::compare_dates, "CompareDates"},
    {dos_lvo::DateToStr, DosOps::date_to_str, "DateToStr"},
    {dos_lvo::StrToDate, DosOps::str_to_date, "StrToDate"},
    {dos_lvo::NewLoadSeg, DosOps::load_seg_lvo, "NewLoadSeg"},
    {dos_lvo::FindSegment, DosOps::find_segment, "FindSegment"},
    {dos_lvo::CheckSignal, DosOps::check_signal, "CheckSignal"},
    {dos_lvo::ReadArgs, DosOps::read_args, "ReadArgs"},
    {dos_lvo::FindArg, DosOps::find_arg, "FindArg"},
    {dos_lvo::ReadItem, DosOps::read_item, "ReadItem"},
    {dos_lvo::StrToLong, DosOps::str_to_long, "StrToLong"},
    {dos_lvo::MatchFirst, DosOps::match_first, "MatchFirst"},
    {dos_lvo::MatchNext, DosOps::match_next, "MatchNext"},
    {dos_lvo::MatchEnd, DosOps::match_end, "MatchEnd"},
    {dos_lvo::ParsePattern, DosOps::parse_pattern, "ParsePattern"},
    {dos_lvo::MatchPattern, DosOps::match_pattern, "MatchPattern"},
    {dos_lvo::FreeArgs, DosOps::free_args, "FreeArgs"},
    {dos_lvo::FilePart, DosOps::file_part, "FilePart"},
    {dos_lvo::PathPart, DosOps::path_part, "PathPart"},
    {dos_lvo::AddPart, DosOps::add_part, "AddPart"},
    {dos_lvo::SetVar, DosOps::set_var, "SetVar"},
    {dos_lvo::GetVar, DosOps::get_var, "GetVar"},
    {dos_lvo::DeleteVar, DosOps::delete_var_lvo, "DeleteVar"},
    {dos_lvo::FindVar, DosOps::find_var_lvo, "FindVar"},
    {dos_lvo::WriteChars, DosOps::write_chars, "WriteChars"},
    {dos_lvo::PutStr, DosOps::put_str, "PutStr"},
    {dos_lvo::VPrintf, DosOps::vprintf, "VPrintf"},
    {dos_lvo::ParsePatternNoCase, DosOps::parse_pattern_nc, "ParsePatternNoCase"},
    {dos_lvo::MatchPatternNoCase, DosOps::match_pattern_nc, "MatchPatternNoCase"},
    {dos_lvo::SameDevice, DosOps::same_device, "SameDevice"},
    {dos_lvo::ExAllEnd, DosOps::ex_all_end, "ExAllEnd"},
};

// dos's gated functions.
constexpr FunctionDef kOpen{dos_lvo::Open, "Open", DosOps::open, 2,
                            {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kClose{dos_lvo::Close, "Close", DosOps::close, 1, {Reg::D1}, false, 0,
                             true};
constexpr FunctionDef kRead{dos_lvo::Read, "Read", DosOps::read, 3, {Reg::D1, Reg::D2, Reg::D3},
                            false, 0xFFFFFFFFu, false};
constexpr FunctionDef kWrite{dos_lvo::Write, "Write", DosOps::write, 3,
                             {Reg::D1, Reg::D2, Reg::D3}, false, 0xFFFFFFFFu, false};
constexpr FunctionDef kSeek{dos_lvo::Seek, "Seek", DosOps::seek, 3, {Reg::D1, Reg::D2, Reg::D3},
                            false, 0xFFFFFFFFu, false};
constexpr FunctionDef kDeleteFile{dos_lvo::DeleteFile, "DeleteFile", DosOps::delete_file, 1,
                                  {Reg::D1}, false, 0, false};
constexpr FunctionDef kRename{dos_lvo::Rename, "Rename", DosOps::rename_lvo, 2,
                              {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kLock{dos_lvo::Lock, "Lock", DosOps::lock, 2, {Reg::D1, Reg::D2}, false, 0,
                            false};
constexpr FunctionDef kUnLock{dos_lvo::UnLock, "UnLock", DosOps::unlock, 1, {Reg::D1}, false, 0,
                              true};
constexpr FunctionDef kExamine{dos_lvo::Examine, "Examine", DosOps::examine, 2,
                               {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kExNext{dos_lvo::ExNext, "ExNext", DosOps::ex_next, 2,
                              {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kInfo{dos_lvo::Info, "Info", DosOps::info, 2, {Reg::D1, Reg::D2}, false, 0,
                            false};
constexpr FunctionDef kCreateDir{dos_lvo::CreateDir, "CreateDir", DosOps::create_dir, 1,
                                 {Reg::D1}, false, 0, false};
constexpr FunctionDef kCurrentDir{dos_lvo::CurrentDir, "CurrentDir", DosOps::current_dir, 1,
                                  {Reg::D1}, false, 0, false};
constexpr FunctionDef kIoErr{dos_lvo::IoErr, "IoErr", DosOps::io_err, 0, {}, true, 0, true};
constexpr FunctionDef kLoadSeg{dos_lvo::LoadSeg, "LoadSeg", DosOps::load_seg_lvo, 1, {Reg::D1},
                               false, 0, false};
constexpr FunctionDef kUnLoadSeg{dos_lvo::UnLoadSeg, "UnLoadSeg", DosOps::unload_seg, 1,
                                 {Reg::D1}, false, 0, true};
constexpr FunctionDef kSetComment{dos_lvo::SetComment, "SetComment", DosOps::set_comment, 2,
                                  {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kSetProtection{dos_lvo::SetProtection, "SetProtection",
                                     DosOps::set_protection, 2, {Reg::D1, Reg::D2}, false, 0,
                                     false};
constexpr FunctionDef kSetVar{dos_lvo::SetVar, "SetVar", DosOps::set_var, 4,
                              {Reg::D1, Reg::D2, Reg::D3, Reg::D4}, false, 0, false};
constexpr FunctionDef kGetVar{dos_lvo::GetVar, "GetVar", DosOps::get_var, 4,
                              {Reg::D1, Reg::D2, Reg::D3, Reg::D4}, false, 0xFFFFFFFFu, false};
constexpr FunctionDef kDeleteVar{dos_lvo::DeleteVar, "DeleteVar", DosOps::delete_var_lvo, 2,
                                 {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kSetIoErr{dos_lvo::SetIoErr, "SetIoErr", DosOps::set_io_err_lvo, 1,
                                {Reg::D1}, false, 0, true};
constexpr FunctionDef kFault{dos_lvo::Fault, "Fault", DosOps::fault, 4,
                             {Reg::D1, Reg::D2, Reg::D3, Reg::D4}, false, 0, false};
constexpr FunctionDef kGetCurrentDirName{dos_lvo::GetCurrentDirName, "GetCurrentDirName",
                                         DosOps::get_current_dir_name, 2, {Reg::D1, Reg::D2},
                                         false, 0, false};
constexpr FunctionDef kGetPrompt{dos_lvo::GetPrompt, "GetPrompt", DosOps::get_prompt, 2,
                                 {Reg::D1, Reg::D2}, false, 0, false};
constexpr FunctionDef kSetPrompt{dos_lvo::SetPrompt, "SetPrompt", DosOps::set_prompt, 1,
                                 {Reg::D1}, false, 0, false};

}

bool Dos::refresh_overlays(Bus& b) {
    if (overlays_resolving_ || overlay_count_ == 0 ||
        (overlays_current_ && overlays_names_seen_ == names_changed_ &&
         overlays_ram_seen_ == ram_.dir_changes())) {
        return b.ok();
    }
    overlays_resolving_ = true;
    bool resolved_all = true;
    for (u32 i = 0; i < overlay_count_; ++i) {
        overlays_[i].present = false;
    }
    for (u32 i = 0; i < overlay_count_; ++i) {
        Overlay& o = overlays_[i];
        u8 vol = kVolDf0;
        char resolved[kMaxPath];
        u32 error = 0;
        if (!DosOps::resolve(*this, b, o.dir, vol, resolved, error, 0, 0, true)) {
            // Only a name that resolved is kept: a failure may have a cause
            // the counts do not follow.
            resolved_all = false;
            continue;
        }
        DirEntry entry{};
        if (DosOps::fs_find(*this, vol, resolved, entry) == 0 && entry.is_dir) {
            o.present = true;
            o.volume = vol;
            copy_cstr(o.path, resolved, kMaxPath);
        }
    }
    overlays_resolving_ = false;
    overlays_current_ = resolved_all && b.ok();
    overlays_names_seen_ = names_changed_;
    overlays_ram_seen_ = ram_.dir_changes();
    return b.ok();
}

bool Dos::add_rom_overlay(const char* dir, const RomFile* files, u32 count) {
    if (dir == nullptr || files == nullptr || overlay_count_ >= kMaxOverlays ||
        count > kMaxOverlayFiles || length_of(dir) >= kMaxPath) {
        return false;
    }
    for (u32 i = 0; i < count; ++i) {
        if (files[i].name == nullptr || files[i].name[0] == '\0' ||
            length_of(files[i].name) > kMaxComponent ||
            (files[i].data == nullptr && files[i].size != 0)) {
            return false;
        }
    }
    Overlay& o = overlays_[overlay_count_];
    o = Overlay{};
    copy_cstr(o.dir, dir, kMaxPath);
    o.count = count;
    for (u32 i = 0; i < count; ++i) {
        copy_cstr(o.files[i].name, files[i].name, sizeof o.files[i].name);
        o.files[i].data = files[i].data;
        o.files[i].size = files[i].size;
        o.files[i].key = kOverlayKeyBase + overlay_count_ * kMaxOverlayFiles + i;
    }
    ++overlay_count_;
    overlays_current_ = false;
    if (m_ == nullptr) {
        return true;
    }
    Bus b(*m_);
    return refresh_overlays(b);
}

u32 Dos::cur_index() const {
    const i32 index = proc_index_.find(exec_ != nullptr ? exec_->this_task() : 0);
    return index >= 0 ? static_cast<u32>(index) : 0;
}

Dos::ProcContext& Dos::cur() { return procs_[cur_index()]; }

u32 Dos::cur_owner() const {
    const u32 i = cur_index();
    return procs_[i].running ? i + 1 : 0;
}

Dos::ProcContext& Dos::context_for(u32 process) {
    const i32 index = process != 0 ? proc_index_.find(process) : -1;
    return procs_[index >= 0 ? static_cast<u32>(index) : 0];
}

const Dos::ProcContext& Dos::context_for(u32 process) const {
    const i32 index = process != 0 ? proc_index_.find(process) : -1;
    return procs_[index >= 0 ? static_cast<u32>(index) : 0];
}

u8 Dos::console_for_process(u32 process) const { return context_for(process).console; }

void Dos::set_context_error(const ProcContext& p, u32 code) {
    if (m_ == nullptr) {
        return;
    }
    Bus b(*m_);
    b.w32(p.process + pr_Result2, code);
    if (p.cli != 0) {
        b.w32(p.cli + cli_Result2, code);
    }
}

u32 Dos::task_array_at(u32 cli) const {
    return cli_blocks_[(cli - 1) / kClisPerBlock] + ((cli - 1) % kClisPerBlock + 1) * 4;
}

u32 Dos::stack_size_of(const ProcContext& p) const {
    return p.stack_bytes != 0 ? p.stack_bytes : kStackBytes;
}

Dos::ProcContext* Dos::claim_process() {
    u32 index = 1;
    while (index < procs_.size() && (procs_[index].used || procs_[index].claimed)) {
        ++index;
    }
    // The index has room for every place, so a claimed one needs no more.
    if (!procs_.reserve(index) || !proc_index_.reserve(procs_.size())) {
        DosOps::log_no_memory_for("process");
        return nullptr;
    }
    ProcContext& p = procs_[index];
    p = ProcContext{};
    p.index = index;
    p.claimed = true;
    return &p;
}

u32 Dos::claim_cli_number() {
    // Number 1, bit 0, is the boot shell's.
    u32 word = 0;
    while (word < cli_used_.size() && cli_used_[word] == ~u64{0}) {
        ++word;
    }
    const u32 bit =
        word < cli_used_.size() ? static_cast<u32>(__builtin_ctzll(~cli_used_[word])) : 0;
    const u32 number = word * 64 + bit + 1;
    bool room = word < cli_used_.size() || cli_used_.push_back(0);
    // A number past the last block's brings the next block with it, which
    // goes at the end of rn_CliList and stays.
    while (room && (number - 1) / kClisPerBlock >= cli_blocks_.size()) {
        constexpr u32 kBytes = kCliNodeBytes + kTaskArrayEntries * 4;
        const u32 node = cli_blocks_.reserve(cli_blocks_.size() + 1)
                             ? exec_->raw_alloc(kBytes, MEMF_PUBLIC | MEMF_CLEAR)
                             : 0;
        room = node != 0;
        if (room) {
            Bus b(*m_);
            const u32 array = node + kCliNodeBytes;
            b.w32(node + kCliNodeFirst, cli_blocks_.size() * kClisPerBlock + 1);
            b.w32(node + kCliNodeArray, array);
            b.w32(array, kClisPerBlock);
            // Programs walk the list under Forbid.
            const ForbidScope forbidding(*exec_);
            const u32 list = root_ + rn_CliList;
            const u32 last = b.r32(list + MLH_TAILPRED);
            b.w32(node + LN_SUCC, list + MLH_TAIL);
            b.w32(node + LN_PRED, last);
            b.w32(last + LN_SUCC, node);
            b.w32(list + MLH_TAILPRED, node);
            (void)cli_blocks_.push_back(array);
        }
    }
    if (!room) {
        LogLine().text("dos: no memory for CLI number ").dec(number).send();
        return 0;
    }
    cli_used_[word] |= u64{1} << bit;
    return number;
}

void Dos::release_process(ProcContext& p) {
    if (p.used) {
        proc_index_.erase(p.process, p.index);
    }
    if (p.cli_number != 0) {
        cli_used_[(p.cli_number - 1) / 64] &= ~(u64{1} << (p.cli_number - 1) % 64);
    }
    const u32 index = p.index;
    p = ProcContext{};
    p.index = index;
}

u32 Dos::open_nil(u32 owner) {
    if (m_ == nullptr) {
        return 0;
    }
    const i64 slot = DosOps::free_handle(*this);
    if (slot < 0) {
        DosOps::log_no_memory_for("file handle");
        return 0;
    }
    Bus b(*m_);
    DosOps::open_slot(*this, static_cast<u32>(slot),
                      DosOps::make_file_slot(Stream::Nil, DirEntry{}, "", owner));
    DosOps::init_handle(*this, b, static_cast<u32>(slot), false);
    if (!b.ok()) {
        DosOps::close_slot(*this, static_cast<u32>(slot));
        return 0;
    }
    return DosOps::handle_bptr(*this, static_cast<u32>(slot));
}

bool Dos::open_console_handles(u8 console, u32& in_fh, u32& out_fh) {
    in_fh = 0;
    out_fh = 0;
    if (m_ == nullptr || console >= kConsoleSlots) {
        return false;
    }
    u32 slots[2] = {};
    Bus b(*m_);
    for (u32 found = 0; found < 2; ++found) {
        const i64 slot = DosOps::free_handle(*this);
        if (slot < 0) {
            DosOps::log_no_memory_for("file handle");
            if (found != 0) {
                DosOps::close_slot(*this, slots[0]);
            }
            return false;
        }
        slots[found] = static_cast<u32>(slot);
        DosOps::open_slot(*this, slots[found],
                          DosOps::make_file_slot(Stream::Console, DirEntry{}, "", 0, false,
                                                 console));
        DosOps::init_handle(*this, b, slots[found], true);
    }
    if (!b.ok()) {
        for (u32 slot : slots) {
            DosOps::close_handle(*this, DosOps::handle_bptr(*this, slot));
        }
        return false;
    }
    in_fh = DosOps::handle_bptr(*this, slots[0]);
    out_fh = DosOps::handle_bptr(*this, slots[1]);
    return true;
}

void Dos::defer_free(u32 at, u32 bytes) {
    if (deferred_.size() >= kMaxDeferred) {
        LogLine().text("dos: deferred free list full").send();
        return;
    }
    deferred_.push_back(DeferredFree{at, bytes});
}

void Dos::drain_deferred() {
    // A patch on FreeMem may defer more frees.
    std::vector<DeferredFree> due;
    due.swap(deferred_);
    for (const DeferredFree& entry : due) {
        if (exec_ != nullptr && entry.addr != 0) {
            exec_->free_mem(entry.addr, entry.bytes);
        }
    }
}

bool Dos::build_process(const NewProcess& spec, u32& process_out, u32& cli_number) {
    process_out = 0;
    cli_number = 0;
    if (m_ == nullptr) {
        return false;
    }
    ProcContext* const claimed = claim_process();
    if (claimed == nullptr) {
        set_context_error(cur(), ERROR_NO_FREE_STORE);
        return false;
    }
    ProcContext& p = *claimed;
    const u32 index = p.index;
    u32 cli = 0;
    if (spec.cli && spec.numbered) {
        cli = claim_cli_number();
        if (cli == 0) {
            release_process(p);
            set_context_error(cur(), ERROR_NO_FREE_STORE);
            return false;
        }
        p.cli_number = cli;
    }
    const char* name = spec.name != nullptr ? spec.name : "";
    const char* args = spec.args != nullptr ? spec.args : "";
    const u32 stack_bytes = spec.stack_bytes < 1024 ? 1024 : spec.stack_bytes;
    const u32 name_len = length_of(name);
    const u32 args_off = align4(pr_SIZEOF + name_len + 1);
    const u32 process_bytes = args_off + kMaxArgs + 2;
    constexpr u32 kCliBlockBytes = cli_SIZEOF + 4 * 260;
    Bus b(*m_);
    ProcContext& parent = spec.parent != 0 ? context_for(spec.parent) : cur();
    const u32 parent_cli = b.r32(parent.process + pr_CLI);
    const u32 parent_dir = b.r32(parent.process + pr_CurrentDir);
    const u32 parent_home = b.r32(parent.process + pr_HomeDir);
    const u32 parent_cos = b.r32(parent.process + pr_COS);
    p.console = spec.console != kNoConsole ? spec.console : parent.console;
    u32 process = exec_->alloc_mem(process_bytes, MEMF_PUBLIC | MEMF_CLEAR);
    u32 cli_at = spec.cli ? exec_->alloc_mem(kCliBlockBytes, MEMF_PUBLIC | MEMF_CLEAR) : 0;
    u32 stack = exec_->alloc_mem(stack_bytes, MEMF_PUBLIC | MEMF_CLEAR);
    u32 input = spec.input;
    u32 output = spec.output;
    u32 current_dir = spec.current_dir;
    u32 home_dir = spec.home_dir;
    bool close_input = spec.close_input;
    bool close_output = spec.close_output;
    u32 created_input = 0;
    u32 created_console_in = 0;
    u32 created_console_out = 0;
    // Whether it is memory that the making of the process ran out of.
    bool no_memory = false;
    auto rollback = [&]() -> bool {
        if (created_input != 0) {
            DosOps::close_handle(*this, created_input);
        }
        if (created_console_in != 0) {
            DosOps::close_handle(*this, created_console_in);
        }
        if (created_console_out != 0) {
            DosOps::close_handle(*this, created_console_out);
        }
        DosOps::free_paths(*this, p);
        if (spec.current_dir == 0 && current_dir != 0) {
            DosOps::free_user_lock(*this, current_dir);
        }
        if (spec.home_dir == 0 && home_dir != 0) {
            DosOps::free_user_lock(*this, home_dir);
        }
        if (stack != 0) {
            exec_->free_mem(stack, stack_bytes);
        }
        if (cli_at != 0) {
            exec_->free_mem(cli_at, kCliBlockBytes);
        }
        if (process != 0) {
            exec_->free_mem(process, process_bytes);
        }
        release_process(p);
        if (no_memory) {
            set_context_error(cur(), ERROR_NO_FREE_STORE);
        }
        return false;
    };
    if (process == 0 || (spec.cli && cli_at == 0) || stack == 0) {
        no_memory = true;
        return rollback();
    }
    put_string(b, process + pr_SIZEOF, name);
    const u32 args_at = process + args_off;
    u32 length = length_of(args);
    if (length > kMaxArgs) {
        return rollback();
    }
    for (u32 i = 0; i < length; ++i) {
        p.input[i] = args[i];
        b.w8(args_at + i, static_cast<u8>(args[i]));
    }
    if (length == 0 || p.input[length - 1] != '\n') {
        p.input[length] = '\n';
        b.w8(args_at + length, '\n');
        ++length;
    }
    b.w8(args_at + length, 0);
    p.input[length] = '\0';
    p.input_length = length;
    p.input_pos = 0;
    if (spec.console != kNoConsole) {
        u32 console_in = 0;
        u32 console_out = 0;
        if (!open_console_handles(spec.console, console_in, console_out)) {
            no_memory = true;
            return rollback();
        }
        created_console_in = console_in;
        created_console_out = console_out;
        input = console_in;
        output = console_out;
        close_input = true;
        close_output = true;
    }
    if (input == 0) {
        created_input = open_nil(0);
        input = created_input;
        close_input = true;
        if (input == 0) {
            no_memory = true;
            return rollback();
        }
    }
    if (output == 0) {
        output = parent_cos;
        close_output = false;
    }
    constexpr u32 kPathNodeBytes = 8;
    for (u32 i = 0; i < parent.path_count && i < kMaxPathDirs; ++i) {
        const i64 slot = DosOps::lock_slot(*this, parent.path_locks[i]);
        if (slot < 0) {
            continue;
        }
        const Dos::LockSlot& l = lock_slots_[slot];
        u32 lock_bptr = 0;
        if (!DosOps::alloc_user_lock(*this, b, l.path, l.entry, SHARED_LOCK, lock_bptr, 0)) {
            return rollback();
        }
        const u32 node = exec_->alloc_mem(kPathNodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
        if (node == 0) {
            DosOps::free_user_lock(*this, lock_bptr);
            no_memory = true;
            return rollback();
        }
        b.w32(node, 0);
        b.w32(node + 4, lock_bptr);
        p.path_locks[p.path_count] = lock_bptr;
        p.path_nodes[p.path_count] = node;
        ++p.path_count;
    }
    for (u32 i = 0; i + 1 < p.path_count; ++i) {
        b.w32(p.path_nodes[i], p.path_nodes[i + 1] >> 2);
    }
    if (current_dir == 0 && parent_dir != 0) {
        const Dos::LockSlot* slot = DosOps::find_lock_slot(*this, parent_dir);
        if (slot == nullptr ||
            !DosOps::alloc_user_lock(*this, b, slot->path, slot->entry, SHARED_LOCK, current_dir,
                                     0)) {
            current_dir = 0;
        }
    }
    if (home_dir == 0 && parent_home != 0) {
        const Dos::LockSlot* slot = DosOps::find_lock_slot(*this, parent_home);
        if (slot == nullptr ||
            !DosOps::alloc_user_lock(*this, b, slot->path, slot->entry, SHARED_LOCK, home_dir,
                                     0)) {
            home_dir = 0;
        }
    }

    b.w8(process + LN_TYPE, NT_PROCESS);
    b.w8(process + LN_PRI, static_cast<u8>(spec.priority));
    b.w32(process + LN_NAME, process + pr_SIZEOF);
    const u32 port = process + pr_MsgPort;
    b.w8(port + LN_TYPE, NT_MSGPORT);
    b.w8(port + MP_FLAGS, PA_SIGNAL);
    b.w8(port + MP_SIGBIT, SIGB_DOS);
    b.w32(port + MP_SIGTASK, process);
    new_list(b, port + MP_MSGLIST);
    b.w32(process + pr_TaskNum, cli);
    b.w32(process + pr_StackSize, stack_bytes);
    b.w32(process + pr_StackBase, (stack + stack_bytes) >> 2);
    b.w32(process + TC_SPLOWER, stack);
    b.w32(process + TC_SPUPPER, stack + stack_bytes);
    b.w32(process + pr_Result2, 0);
    b.w32(process + pr_CurrentDir, current_dir);
    b.w32(process + pr_HomeDir, home_dir);
    b.w32(process + pr_CIS, input);
    b.w32(process + pr_COS, output);
    b.w32(process + pr_FileSystemTask, port_[boot_vol_]);
    b.w32(process + pr_CLI, cli_at >> 2);
    new_list(b, process + pr_LocalVars);
    b.w32(process + pr_Arguments, args_at);
    const u32 top = stack + stack_bytes;
    b.w32(top - 4, stack_bytes);
    b.w32(process + pr_ReturnAddr, top - 4);
    b.w32(process + TC_SPREG, top - 4);

    char set_text[260];
    char prompt_text[260];
    char command_text[260];
    set_text[0] = '\0';
    copy_cstr(prompt_text, kPrompt, sizeof prompt_text);
    copy_cstr(command_text, spec.command_name != nullptr ? spec.command_name : "",
              sizeof command_text);
    if (cli_at != 0) {
        if (parent_cli != 0) {
            DosOps::read_bstr_guest(b, b.r32((parent_cli << 2) + cli_SetName), set_text,
                                    sizeof set_text);
            char parent_prompt[260];
            DosOps::read_bstr_guest(b, b.r32((parent_cli << 2) + cli_Prompt), parent_prompt,
                                    sizeof parent_prompt);
            if (parent_prompt[0] != '\0') {
                copy_cstr(prompt_text, parent_prompt, sizeof prompt_text);
            }
        }
        const u32 set_name_at = cli_at + cli_SIZEOF;
        const u32 prompt_at = set_name_at + 260;
        const u32 command_name_at = prompt_at + 260;
        const u32 command_file_at = command_name_at + 260;
        put_bstr(b, set_name_at, set_text, 255);
        put_bstr(b, prompt_at, prompt_text, 255);
        put_bstr(b, command_name_at, command_text, 255);
        put_bstr(b, command_file_at, "", 0);
        b.w32(cli_at + cli_Result2, 0);
        b.w32(cli_at + cli_SetName, set_name_at >> 2);
        b.w32(cli_at + cli_CommandDir, p.path_count != 0 ? p.path_nodes[0] >> 2 : 0);
        b.w32(cli_at + cli_ReturnCode, 0);
        b.w32(cli_at + cli_CommandName, command_name_at >> 2);
        b.w32(cli_at + cli_FailLevel, kFailLevel);
        b.w32(cli_at + cli_Prompt, prompt_at >> 2);
        b.w32(cli_at + cli_StandardInput, input);
        b.w32(cli_at + cli_CurrentInput, input);
        b.w32(cli_at + cli_CommandFile, command_file_at >> 2);
        b.w32(cli_at + cli_Interactive, spec.interactive ? DOSTRUE : DOSFALSE);
        b.w32(cli_at + cli_Background, spec.background ? DOSTRUE : DOSFALSE);
        b.w32(cli_at + cli_CurrentOutput, output);
        b.w32(cli_at + cli_DefaultStack, stack_bytes / 4);
        b.w32(cli_at + cli_StandardOutput, output);
        // The command owns its code while cli_Module holds it, so a program
        // can hand it to a process it starts by clearing the field.
        b.w32(cli_at + cli_Module, spec.free_seglist ? spec.seglist : 0);
        p.command_name = command_name_at;
        p.prompt = prompt_at;
        p.set_name = set_name_at;
    }
    if (!b.ok()) {
        return rollback();
    }

    const u32 entry = spec.entry != 0 ? spec.entry
                                     : (spec.seglist != 0 ? (spec.seglist << 2) + 4 : 0);
    if (spec.start && entry == 0) {
        return rollback();
    }
    p.used = true;
    p.process = process;
    (void)proc_index_.add(process, index);
    p.cli = cli_at;
    p.args = args_at;
    p.stack = stack;
    p.running = spec.start;
    p.exited = false;
    p.exit_code = 0;
    p.seglist = spec.seglist;
    p.free_seglist = spec.free_seglist;
    p.first_link = spec.seglist != 0 ? b.r32(spec.seglist << 2) : 0;
    p.cli_number = cli;
    p.process_bytes = process_bytes;
    p.cli_bytes = spec.cli ? kCliBlockBytes : 0;
    p.stack_bytes = stack_bytes;
    p.in_handle = input;
    p.out_handle = output;
    p.close_input = close_input;
    p.close_output = close_output;
    p.shell_console = spec.console != kNoConsole;
    m_->cpu.d[0] = length;
    m_->cpu.a[0] = args_at;
    // A process that does not own its seglist shares its starter's code, so
    // it ends with the command that started it.
    const bool detached = spec.seglist != 0 && spec.free_seglist;
    if (spec.start && exec_->spawn(process, entry, 0, detached) == 0) {
        no_memory = true;
        return rollback();
    }
    // A process with code of its own is a program of its own; one that
    // shares its starter's code belongs to the starter's program.
    if (spec.start && spec.seglist != 0) {
        exec_->begin_program(process, spec.seglist, detached);
    }

    // A handle handed over with its close flag becomes the new process's, so
    // the parent's command cleanup leaves it open.
    auto take_handle = [&](u32 handle, bool close) {
        if (handle == 0 || !close) {
            return;
        }
        const i64 slot = DosOps::handle_slot(*this, handle);
        if (slot > static_cast<i64>(kConsoleOut)) {
            files_[slot].owner = index + 1;
        }
    };
    if (spec.console == kNoConsole) {
        take_handle(spec.input, close_input);
        take_handle(spec.output, close_output);
    }
    if (spec.current_dir != 0) {
        const i64 lock = DosOps::lock_slot(*this, spec.current_dir);
        if (lock >= 0) {
            lock_slots_[lock].owner = index + 1;
        }
    } else if (current_dir != 0) {
        const i64 lock = DosOps::lock_slot(*this, current_dir);
        if (lock >= 0) {
            lock_slots_[lock].owner = index + 1;
        }
    }
    if (home_dir != 0) {
        const i64 lock = DosOps::lock_slot(*this, home_dir);
        if (lock >= 0) {
            lock_slots_[lock].owner = index + 1;
        }
    }
    if (cli != 0) {
        b.w32(task_array_at(cli), port);
    }
    process_out = process;
    cli_number = cli;
    return b.ok();
}

bool Dos::spawn_process(const NewProcess& spec, u32& process, u32& cli_number) {
    return build_process(spec, process, cli_number);
}

bool Dos::create_shell_process(u8 console, u32& process, u32& cli_number) {
    process = 0;
    cli_number = 0;
    if (m_ == nullptr || console >= kMaxConsoles || procs_.size() == 0 ||
        procs_[0].process == 0) {
        return false;
    }
    NewProcess spec{};
    spec.name = "HombreShell";
    spec.stack_bytes = kStackBytes;
    spec.args = "";
    spec.command_name = "HombreShell";
    spec.cli = true;
    spec.console = console;
    spec.start = false;
    spec.interactive = true;
    spec.background = false;
    spec.parent = procs_[0].process;
    return build_process(spec, process, cli_number);
}

bool Dos::create_link_process(u32& process) {
    process = 0;
    if (m_ == nullptr || procs_.size() == 0 || procs_[0].process == 0) {
        return false;
    }
    NewProcess spec{};
    spec.name = "DevLink";
    spec.stack_bytes = kStackBytes;
    spec.args = "";
    spec.command_name = "DevLink";
    spec.cli = true;
    spec.numbered = false;
    spec.console = static_cast<u8>(kLinkConsole);
    spec.start = false;
    spec.interactive = false;
    spec.background = false;
    spec.parent = procs_[0].process;
    u32 cli_number = 0;
    return build_process(spec, process, cli_number);
}

void Dos::process_ended(u32 task, bool self) {
    if (m_ == nullptr) {
        return;
    }
    drain_deferred();
    const i32 found = proc_index_.find(task);
    if (found <= 0) {
        return;
    }
    const u32 index = static_cast<u32>(found);
    ProcContext& p = procs_[index];
    Bus b(*m_);
    char name[kMaxName];
    name[0] = '\0';
    const u32 name_at = b.r32(p.process + LN_NAME);
    if (name_at != 0) {
        b.string(name_at, name, sizeof name);
    }
    u32 rc = 0;
    if (p.exited) {
        rc = p.exit_code;
    } else if (self) {
        rc = m_->cpu.d[0];
    }
    if (p.cli_number != 0) {
        LogLine().text("dos: CLI ").dec(p.cli_number).text(" ended, returned ").dec(rc).send();
    } else {
        LogLine().text("dos: process ").text(name).text(" ended, returned ").dec(rc).send();
    }
    u32 current_dir = 0;
    u32 home_dir = 0;
    u32 cis = 0;
    u32 cos = 0;
    m_->mem.read32(p.process + pr_CurrentDir, current_dir);
    m_->mem.read32(p.process + pr_HomeDir, home_dir);
    m_->mem.read32(p.process + pr_CIS, cis);
    m_->mem.read32(p.process + pr_COS, cos);
    DosOps::cleanup_command(*this, p.process, current_dir, home_dir, cis, cos,
                            index + 1);
    // The owner goes to the next process in this slot.
    DosOps::end_args_of(*this, index + 1, !self);
    // cleanup_command keeps the process's current directory and home
    // directory locks for this: they go only if the process owns them.
    const i64 dir_slot = DosOps::lock_slot(*this, current_dir);
    if (dir_slot >= 0 && lock_slots_[dir_slot].owner == index + 1) {
        DosOps::free_user_lock(*this, current_dir);
    }
    // The home directory lock belongs to the process and goes with it.
    const i64 home_slot = DosOps::lock_slot(*this, home_dir);
    if (home_slot >= 0 && lock_slots_[home_slot].owner == index + 1) {
        DosOps::free_user_lock(*this, home_dir);
    }
    // A shell's console handles live as long as a process still uses them as
    // its pr_CIS or pr_COS; the close passes to that process.
    auto other_user = [&](u32 handle, bool& as_input) -> ProcContext* {
        as_input = false;
        for (u32 i = 0; i < procs_.size(); ++i) {
            ProcContext& q = procs_[i];
            if (i == index || !q.used) {
                continue;
            }
            u32 q_in = 0;
            u32 q_out = 0;
            m_->mem.read32(q.process + pr_CIS, q_in);
            m_->mem.read32(q.process + pr_COS, q_out);
            if (q_in == handle) {
                as_input = true;
                return &q;
            }
            if (q_out == handle) {
                return &q;
            }
        }
        return nullptr;
    };
    auto pass_on = [&](u32 handle) {
        bool as_input = false;
        ProcContext* user = p.shell_console ? other_user(handle, as_input) : nullptr;
        if (user == nullptr) {
            return false;
        }
        if (as_input) {
            user->close_input = true;
        } else {
            user->close_output = true;
        }
        return true;
    };
    if (p.close_input && p.in_handle != 0 && !pass_on(p.in_handle)) {
        DosOps::close_handle(*this, p.in_handle);
    }
    if (p.close_output && p.out_handle != 0 && !pass_on(p.out_handle)) {
        DosOps::close_handle(*this, p.out_handle);
    }
    DosOps::free_paths(*this, p);
    if (p.free_seglist && p.seglist != 0) {
        // A command that put another seglist in cli_Module, or cut the link
        // out of its first segment, keeps that code for the processes it
        // started: only what cli_Module still holds is unloaded.
        u32 module = p.seglist;
        u32 link_now = p.first_link;
        if (p.cli_bytes != 0) {
            m_->mem.read32(p.cli + cli_Module, module);
            m_->mem.read32(p.seglist << 2, link_now);
            if (module != p.seglist || link_now != p.first_link) {
                exec_->detach_tasks_of(p.process);
            }
            if (link_now != p.first_link && module == p.seglist) {
                module = 0;
            }
        }
        if (module != 0) {
            DosOps::unload(*this, module);
        }
    }
    if (p.cli_number != 0) {
        b.w32(task_array_at(p.cli_number), 0);
    }
    if (p.cli_bytes != 0) {
        exec_->free_mem(p.cli, p.cli_bytes);
    }
    if (p.stack_bytes != 0) {
        if (self) {
            defer_free(p.stack, p.stack_bytes);
        } else {
            exec_->free_mem(p.stack, p.stack_bytes);
        }
    }
    if (p.process_bytes != 0) {
        if (self) {
            defer_free(p.process, p.process_bytes);
        } else {
            exec_->free_mem(p.process, p.process_bytes);
        }
    }
    release_process(p);
}

u32 Dos::start_background(const char* path, const char* args) {
    if (m_ == nullptr || path == nullptr || args == nullptr) {
        return 0;
    }
    const u32 seglist = load_seg(path);
    if (seglist == 0) {
        return 0;
    }
    const u32 input = open_nil(0);
    if (input == 0) {
        unload_seg(seglist);
        return 0;
    }
    // The output of the shell that starts it, shared: the shell keeps it
    // open after the process ends.
    u32 output = 0;
    if (cur().process != 0) {
        m_->mem.read32(cur().process + pr_COS, output);
    }
    NewProcess spec{};
    spec.name = path;
    spec.seglist = seglist;
    spec.free_seglist = true;
    spec.stack_bytes = kStackBytes;
    spec.input = input;
    spec.output = output;
    spec.close_input = true;
    spec.close_output = false;
    spec.args = args;
    spec.command_name = path;
    spec.cli = true;
    Bus b(*m_);
    spec.home_dir = DosOps::program_dir_lock(*this, b, path, cur().process);
    u32 process = 0;
    u32 cli = 0;
    if (!spawn_process(spec, process, cli)) {
        DosOps::free_user_lock(*this, spec.home_dir);
        close_redirection(input);
        unload_seg(seglist);
        return 0;
    }
    (void)process;
    return cli;
}

bool Dos::init(Machine& m, Exec& exec, const AdfVolume& volume, ConsoleWrite out, void* ctx) {
    Drives drives;
    drives.volume[0] = &volume;
    return init(m, exec, drives, out, ctx);
}

// The volume node of a drive: filled for the disk it holds, cleared when it
// holds none.
void Dos::write_volume_node(Bus& b, u32 i) {
    const u32 node = volume_node_[i];
    const u32 name_at = node + DosList_SIZEOF;
    if (!drives_[i].has_disk) {
        b.w32(node + dol_Type, 0);
        b.w32(node + dol_Task, 0);
        b.w32(node + dol_Name, 0);
        return;
    }
    const AdfVolume& disk = drives_[i].volume;
    u8 root_buf[amiga_fs_detail::block_bytes];
    const u8* root_block = amiga_fs_detail::block_at(disk, disk.root_block, root_buf);
    b.w32(node + dol_Type, DLT_VOLUME);
    b.w32(node + dol_Task, port_[i]);
    for (u32 k = 0; k < 3; ++k) {
        // The volume's creation date, longs 121 to 123 of the root block.
        b.w32(node + dol_VolumeDate + k * 4,
              root_block != nullptr ? amiga_fs_detail::long_at(root_block, 121 + k) : 0);
    }
    b.w32(node + dol_DiskType, ID_DOS_DISK | disk.dos_type);
    put_bstr(b, name_at, disk.name, 30);
    b.w32(node + dol_Name, name_at >> 2);
}

bool Dos::replace_disk(u32 drive, const AdfVolume* volume, bool not_dos) {
    return drive < kFloppyDrives && swap_disk(drive, volume, not_dos);
}

// The change of a drive's disk, for a floppy or a partition: replace_disk
// above, and what Inhibit does.
bool Dos::swap_disk(u32 drive, const AdfVolume* volume, bool not_dos) {
    if (m_ == nullptr || drive >= kMaxDrives) {
        return false;
    }
    const u8 vol = static_cast<u8>(drive);
    // The volume list changes with the disk, under its locks; where nothing
    // may wait for them, only while nobody holds one.
    LockSet locks(*exec_);
    if (!take_locks(*exec_, locks,
                    exec_->may_wait() ? LockWait::Block : LockWait::WhenFree,
                    [this](LockSet& set) { DosOps::list_change_locks(*this, true, set); })) {
        return false;
    }
    // What the old disk had locked or open goes: a program that still holds
    // them finds the handles dead.
    for (u32 i = 0; i < lock_slots_.size(); ++i) {
        LockSlot& l = lock_slots_[i];
        if (l.used && l.entry.volume == vol) {
            l.used = false;
            l.owner = 0;
            l.exclusive = false;
        }
    }
    for (u32 i = kConsoleOut + 1; i < files_.size(); ++i) {
        if (files_[i].stream == Stream::File && files_[i].entry.volume == vol) {
            DosOps::close_slot(*this, i);
        }
    }
    anchors_.remove_if([this, vol](AnchorSlot& a) {
        if (a.cur_entry.volume != vol) {
            return false;
        }
        DosOps::release_anchor_slot(*this, a);
        return true;
    });
    notifies_.remove_if([vol](const NotifySlot& n) { return n.vol == vol; });

    Drive& d = drives_[drive];
    const bool readable =
        volume != nullptr && (volume->image != nullptr || volume->source.read != nullptr);
    d.has_disk = readable;
    d.not_dos = !readable && not_dos;
    d.inhibited = false;
    d.volume = readable ? *volume : AdfVolume{};
    Bus b(*m_);
    write_volume_node(b, drive);
    DosOps::relink_dos_list(*this, b);
    ++disk_serial_[drive];
    if (readable) {
        LogLine().text("dos: ").text(d.info.device).text(": disk changed to ")
            .text(d.volume.name).send();
    } else if (d.not_dos) {
        LogLine().text("dos: ").text(d.info.device).text(": not a DOS disk").send();
    } else {
        LogLine().text("dos: ").text(d.info.device).text(": disk removed").send();
    }
    return b.ok();
}

bool Dos::disk_change_possible() const {
    if (m_ == nullptr || exec_->may_wait()) {
        return true;
    }
    u32 semaphores[3];
    const u32 count = DosOps::dos_list_semaphores(*this, LDF_ALL | LDF_ENTRY | LDF_DELETE,
                                                  semaphores);
    return std::all_of(semaphores, semaphores + count,
                       [this](u32 lock) { return exec_->semaphore_free(lock); });
}

bool Dos::init(Machine& m, Exec& exec, const Drives& drives, ConsoleWrite out, void* ctx) {
    m_ = nullptr;
    exec_ = &exec;
    for (u32 i = 0; i < kMaxDrives; ++i) {
        const AdfVolume* disk = drives.volume[i];
        const bool readable =
            disk != nullptr && (disk->image != nullptr || disk->source.read != nullptr);
        Drive& drive = drives_[i];
        drive = Drive{};
        if (i >= kFloppyDrives && (!readable || drives.info[i].device[0] == '\0')) {
            continue;
        }
        drive.info = drives.info[i];
        drive.info.device[kMaxComponent] = '\0';
        if (drive.info.device[0] == '\0') {
            const char floppy_name[] = {'D', 'F', static_cast<char>('0' + i), '\0'};
            copy_cstr(drive.info.device, floppy_name, sizeof drive.info.device);
        }
        if (readable) {
            drive.has_disk = true;
            drive.volume = *disk;
        } else if (i < kFloppyDrives) {
            drive.not_dos = drives.not_dos[i];
        }
    }
    ram_.reset();
    for (ConsoleBinding& c : consoles_) {
        c = ConsoleBinding{};
    }
    set_console(0, out, nullptr, nullptr, ctx);
    base_ = 0;
    bcpl_stub_ = 0;
    // The tables start over, each at the size it has on a boot.
    procs_.reset();
    proc_index_ = AddrIndex{};
    cli_used_ = NothrowArray<u64>{};
    cli_blocks_ = NothrowArray<u32>{};
    files_.reset();
    handle_chunks_ = GuestChunks{};
    lock_slots_.reset();
    lock_chunks_ = GuestChunks{};
    if (!procs_.reserve(0) || !proc_index_.reserve(1) || !cli_used_.push_back(1) ||
        !cli_blocks_.reserve(1) || !files_.reserve(kBlockHandles - 1) ||
        !lock_slots_.reserve(kBlockLocks - 1)) {
        return false;
    }
    for (Overlay& o : overlays_) {
        o = Overlay{};
    }
    overlay_count_ = 0;
    overlays_resolving_ = false;
    overlays_current_ = false;
    for (LockSlot& l : assign_lock_slots_) {
        l.used = false;
        l.owner = 0;
    }
    assigns_.clear();
    arg_blocks_.clear();
    anchors_.clear();
    for (u32& act : unknown_pkt_actions_) {
        act = 0;
    }
    unknown_pkt_count_ = 0;
    notifies_.clear();
    user_entries_.clear();
    residents_.clear();
    for (u32& serial : disk_serial_) {
        serial = 0;
    }
    for (u32& buffers : buffers_) {
        buffers = kDefaultBuffers;
    }
    notify_reply_port_ = 0;
    now_ticks_ = nullptr;
    deferred_.clear();
    const u32 boot = DosOps::pick_boot_volume(*this);
    if (m.jit == nullptr || m.mem.base == nullptr) {
        return false;
    }
    boot_vol_ = static_cast<u8>(boot);
    const AdfVolume& volume = drives_[boot_vol_].volume;

    // From chip memory, which fills from the bottom: a file handle's BPTR
    // keeps a generation count in its top byte, so the handle table must
    // lie in the first 16 MiB.
    block_ = exec.alloc_mem(kBlockBytes, MEMF_CHIP | MEMF_PUBLIC | MEMF_CLEAR);
    if (block_ == 0) {
        return false;
    }
    if (static_cast<u64>(block_) + kBlockBytes > (static_cast<u64>(kHandleBptrMask) + 1) << 2) {
        exec.free_mem(block_, kBlockBytes);
        block_ = 0;
        return false;
    }
    m_ = &m;
    exec.set_message_hook(MessageHook{&DosOps::take_message, this});
    root_ = block_ + kRootAt;
    for (u32 i = 0; i < kMaxDrives; ++i) {
        volume_node_[i] = block_ + kVolumeAt + i * kVolumeBytes;
        device_node_[i] = block_ + kDeviceAt + i * kDeviceBytes;
        port_[i] = block_ + kPortAt + i * kPortBytes;
    }
    ram_volume_node_ = block_ + kRamVolumeAt;
    ram_device_node_ = block_ + kRamDeviceAt;
    ram_port_ = block_ + kRamPortAt;
    ProcContext& proc = procs_[0];
    proc.used = true;
    proc.process = block_ + kProcessAt;
    proc.cli = block_ + kCliAt;
    proc.set_name = block_ + kSetNameAt;
    proc.prompt = block_ + kPromptAt;
    proc.command_name = block_ + kCommandNameAt;
    handle_chunks_.reset(block_ + kHandlesAt, kBlockHandles, fh_SIZEOF);
    lock_chunks_.reset(block_ + kLocksAt, kBlockLocks, fl_SIZEOF);
    (void)cli_blocks_.push_back(block_ + kTaskArrayAt);
    (void)proc_index_.add(block_ + kProcessAt, 0);
    assign_locks_ = block_ + kAssignLocksAt;
    proc.args = block_ + kArgsAt;
    proc.stack = block_ + kStackAt;

    for (NativeVector& v : vectors_) {
        v = NativeVector{nullptr, nullptr};
    }
    for (FunctionSlot& s : slots_) {
        s = FunctionSlot{};
    }
    for (const DosFunction& f : kDosFunctions) {
        vectors_[f.lvo / LIB_VECTSIZE - 1] = NativeVector{f.fn, f.name};
    }
    base_ = exec.make_native_library(kDosName, kHombreLibVersion, vectors_, kVectors, this,
                                     dl_SIZEOF, slots_);
    if (base_ == 0) {
        exec.free_mem(block_, kBlockBytes);
        m_ = nullptr;
        return false;
    }
    // Without Forbid in LockDosList, as on AmigaOS, a task that walks the
    // list under Forbid alone waits for its writers instead.
    (void)exec.add_forbid_gate(ForbidGate{"the DOS list", &DosOps::forbid_gate_semaphores, this});

    ram_.init(RamFs::Store{
        this,
        DosOps::ram_alloc,
        DosOps::ram_free,
        DosOps::ram_read,
        DosOps::ram_write,
        DosOps::ram_now,
    });

    Bus b(m);
    const u32 info = block_ + kInfoAt;
    const u32 tasks = block_ + kTaskArrayAt;
    put_string(b, block_ + kIdStringAt, kIdString);
    b.w16(base_ + LIB_REVISION, kHombreLibRevision);
    b.w32(base_ + LIB_IDSTRING, block_ + kIdStringAt);
    b.w32(base_ + dl_Root, root_);

    // RootNode, DosInfo and the volume's node.
    b.w32(root_ + rn_TaskArray, tasks >> 2);
    b.w32(root_ + rn_Info, info >> 2);
    // The first block of CLI numbers is the list's first node.
    const u32 cli_node = block_ + kCliNodeAt;
    new_list(b, root_ + rn_CliList);
    b.w32(cli_node + LN_SUCC, root_ + rn_CliList + MLH_TAIL);
    b.w32(cli_node + LN_PRED, root_ + rn_CliList);
    b.w32(root_ + rn_CliList + MLH_HEAD, cli_node);
    b.w32(root_ + rn_CliList + MLH_TAILPRED, cli_node);
    b.w32(cli_node + kCliNodeFirst, 1);
    b.w32(cli_node + kCliNodeArray, tasks);
    b.w32(tasks, Dos::kClisPerBlock);
    b.w32(tasks + 4, proc.process + pr_MsgPort);
    b.w32(info + di_DevInfo, volume_node_[boot_vol_] >> 2);
    // A node a program adds to the list stays when the program is ended.
    exec.add_kept_list(info + di_DevInfo, true);
    exec.watch_semaphore(info + di_DevLock);
    exec.watch_semaphore(info + di_EntryLock);
    exec.watch_semaphore(info + di_DeleteLock);
    put_bstr(b, block_ + kStartupDeviceAt, kStartupDevice, sizeof kStartupDevice - 1);
    // A volume node for each disk, a device node for each drive in use and a
    // port for each slot.
    for (u32 i = 0; i < kMaxDrives; ++i) {
        write_volume_node(b, i);
        if (DosOps::has_device(*this, i)) {
            const u32 device = device_node_[i];
            b.w32(device + dol_Type, DLT_DEVICE);
            b.w32(device + dol_Task, port_[i]);
            put_bstr(b, device + DosList_SIZEOF, drives_[i].info.device, kMaxComponent);
            b.w32(device + dol_Name, (device + DosList_SIZEOF) >> 2);
            if (i >= kFloppyDrives && drives_[i].info.has_env) {
                const u32 startup = block_ + kStartupAt + (i - kFloppyDrives) * kStartupBytes;
                const u32 env_at = startup + FileSysStartupMsg_SIZEOF;
                b.w32(startup + fssm_Unit, drives_[i].info.unit);
                b.w32(startup + fssm_Device, (block_ + kStartupDeviceAt) >> 2);
                b.w32(startup + fssm_Environ, env_at >> 2);
                for (u32 k = 0; k < envec::longs; ++k) {
                    b.w32(env_at + k * 4, drives_[i].info.env[k]);
                }
                b.w32(device + dol_Startup, startup >> 2);
            }
        }
        // The file system ports, which nothing sends to.
        b.w8(port_[i] + LN_TYPE, NT_MSGPORT);
        new_list(b, port_[i] + MP_MSGLIST);
    }
    b.w32(ram_volume_node_ + dol_Type, DLT_VOLUME);
    b.w32(ram_volume_node_ + dol_Task, ram_port_);
    const RamFs::Date& ram_date = ram_.node(0).date;
    b.w32(ram_volume_node_ + dol_VolumeDate + ds_Days, ram_date.days);
    b.w32(ram_volume_node_ + dol_VolumeDate + ds_Minute, ram_date.minute);
    b.w32(ram_volume_node_ + dol_VolumeDate + ds_Tick, ram_date.tick);
    b.w32(ram_volume_node_ + dol_DiskType, ID_DOS_DISK);
    put_bstr(b, block_ + kRamVolumeNameAt, "Ram Disk", 30);
    b.w32(ram_volume_node_ + dol_Name, (block_ + kRamVolumeNameAt) >> 2);
    b.w32(ram_device_node_ + dol_Type, DLT_DEVICE);
    b.w32(ram_device_node_ + dol_Task, ram_port_);
    put_bstr(b, block_ + kRamDeviceNameAt, "RAM", 30);
    b.w32(ram_device_node_ + dol_Name, (block_ + kRamDeviceNameAt) >> 2);

    b.w8(ram_port_ + LN_TYPE, NT_MSGPORT);
    new_list(b, ram_port_ + MP_MSGLIST);

    // The shell Process and its CLI.
    put_string(b, block_ + kProcessNameAt, kProcessName);
    b.w8(proc.process + LN_TYPE, NT_PROCESS);
    b.w32(proc.process + LN_NAME, block_ + kProcessNameAt);
    b.w8(proc.process + TC_STATE, TS_RUN);
    b.w32(proc.process + TC_SIGALLOC, 0xFFFF);
    new_list(b, proc.process + TC_MEMENTRY);
    const u32 port = proc.process + pr_MsgPort;
    b.w8(port + LN_TYPE, NT_MSGPORT);
    b.w8(port + MP_SIGBIT, SIGB_DOS);
    b.w32(port + MP_SIGTASK, proc.process);
    new_list(b, port + MP_MSGLIST);
    b.w32(proc.process + pr_TaskNum, 1);
    b.w32(proc.process + pr_StackSize, kStackBytes);
    b.w32(proc.process + pr_StackBase, (proc.stack + kStackBytes) >> 2);
    b.w32(proc.process + TC_SPLOWER, proc.stack);
    b.w32(proc.process + TC_SPUPPER, proc.stack + kStackBytes);
    b.w32(proc.process + pr_CIS, handle_chunks_.address(kConsoleIn) >> 2);
    b.w32(proc.process + pr_COS, handle_chunks_.address(kConsoleOut) >> 2);
    b.w32(proc.process + pr_FileSystemTask, port_[boot_vol_]);
    b.w32(proc.process + pr_CLI, proc.cli >> 2);
    new_list(b, proc.process + pr_LocalVars);

    char set_name[32];
    u32 n = 0;
    for (; volume.name[n] != '\0' && n < 30; ++n) {
        set_name[n] = volume.name[n];
    }
    set_name[n++] = ':';
    set_name[n] = '\0';
    put_bstr(b, proc.set_name, set_name, 31);
    put_bstr(b, proc.prompt, kPrompt, sizeof kPrompt - 1);
    put_bstr(b, block_ + kCommandFileAt, "", 0);
    put_bstr(b, proc.command_name, "", 0);
    b.w32(proc.cli + cli_SetName, proc.set_name >> 2);
    b.w32(proc.cli + cli_CommandName, proc.command_name >> 2);
    b.w32(proc.cli + cli_FailLevel, kFailLevel);
    b.w32(proc.cli + cli_Prompt, proc.prompt >> 2);
    b.w32(proc.cli + cli_StandardInput, b.r32(proc.process + pr_CIS));
    b.w32(proc.cli + cli_CurrentInput, b.r32(proc.process + pr_CIS));
    b.w32(proc.cli + cli_CommandFile, (block_ + kCommandFileAt) >> 2);
    b.w32(proc.cli + cli_Interactive, DOSTRUE);
    b.w32(proc.cli + cli_CurrentOutput, b.r32(proc.process + pr_COS));
    b.w32(proc.cli + cli_DefaultStack, kStackBytes / 4);
    b.w32(proc.cli + cli_StandardOutput, b.r32(proc.process + pr_COS));
    proc.cli_number = 1;
    proc.in_handle = b.r32(proc.process + pr_CIS);
    proc.out_handle = b.r32(proc.process + pr_COS);
    proc.close_input = false;
    proc.close_output = false;

    // The console streams.
    files_[kConsoleIn] = DosOps::make_file_slot(Stream::Console, DirEntry{}, "");
    files_[kConsoleOut] = DosOps::make_file_slot(Stream::Console, DirEntry{}, "");
    DosOps::init_handle(*this, b, kConsoleIn, true);
    DosOps::init_handle(*this, b, kConsoleOut, true);

    // Default assigns for the standard directories present on the volume.
    struct DefaultAssign {
        const char* name;
        const char* path;
    };
    constexpr DefaultAssign kDefaultAssigns[] = {
        {"SYS", ""},           {"C", "C"},               {"S", "S"},
        {"L", "L"},            {"LIBS", "LIBS"},         {"DEVS", "DEVS"},
        {"FONTS", "FONTS"},    {"LOCALE", "LOCALE"},     {"KEYMAPS", "KEYMAPS"},
        {"PRINTERS", "PRINTERS"}, {"ENVARC", "Prefs/Env-Archive"},
    };
    for (const DefaultAssign& def : kDefaultAssigns) {
        DirEntry entry{};
        if (DosOps::fs_find(*this, boot_vol_, def.path, entry) != 0 || !entry.is_dir) {
            continue;
        }
        char lock_path[kMaxPath];
        if (def.path[0] == '\0') {
            lock_path[0] = '\0';
        } else if (same_name(def.name, length_of(def.name), "ENVARC")) {
            DirEntry prefs{};
            if (DosOps::fs_find(*this, boot_vol_, "Prefs", prefs) == 0 && prefs.is_dir) {
                u32 p = 0;
                for (u32 i = 0; prefs.name[i] != '\0' && p + 2 < kMaxPath; ++i) {
                    lock_path[p++] = prefs.name[i];
                }
                lock_path[p++] = '/';
                for (u32 i = 0; entry.name[i] != '\0' && p + 1 < kMaxPath; ++i) {
                    lock_path[p++] = entry.name[i];
                }
                lock_path[p] = '\0';
            } else {
                copy_cstr(lock_path, def.path, kMaxPath);
            }
        } else {
            copy_cstr(lock_path, entry.name, kMaxPath);
        }
        bool table_full = false;
        if (!DosOps::add_default_assign(*this, b, def.name, lock_path, entry, table_full)) {
            if (table_full) {
                break;
            }
            m_ = nullptr;
            return false;
        }
    }

    DosOps::relink_dos_list(*this, b);
    if (!b.ok() || (!ram_defaults_deferred_ && !add_ram_defaults())) {
        m_ = nullptr;
        return false;
    }

    // A BCPL command's initial A5 points at this native, so that its first
    // jump through A5 ends it cleanly instead of running address 0.
    const u16 bcpl_id = m.jit->add_native(DosOps::bcpl_program, this, "BCPL");
    if (bcpl_id != 0) {
        const u32 stub = exec.alloc_mem(4, MEMF_CHIP | MEMF_PUBLIC);
        if (stub != 0) {
            b.w16(stub, static_cast<u16>(native::kALine | bcpl_id));
            b.w16(stub + 2, native::kRts);
            if (b.ok()) {
                bcpl_stub_ = stub;
            } else {
                exec.free_mem(stub, 4);
            }
        }
    }
    exec.set_this_task(proc.process);
    exec.set_segment_loader(SegmentLoader{DosOps::load_segment, this});
    exec.set_task_end_hook(DosOps::task_ended, this);
    notify_reply_port_ = exec.create_port();
    if (notify_reply_port_ == 0) {
        m_ = nullptr;
        return false;
    }
    exec.set_reply_handler(notify_reply_port_, DosOps::notify_reply, this);
    exec.add_program_keeper(DosOps::keep_notify_requests, this);
    // Without a boot disk the boot shell starts in RAM:, the one volume
    // there is; the processes it starts are there too.
    if (!drives_[boot_vol_].has_disk) {
        u32 error = 0;
        if (!change_dir_body("RAM:", error, 0)) {
            LogLine().text("dos: no boot disk, and RAM: cannot be the current directory").send();
        }
    }
    return true;
}

bool Dos::add_ram_defaults() {
    if (m_ == nullptr) {
        return false;
    }
    Bus b(*m_);
    LockSet locks(*exec_);
    DosOps::list_change_locks(*this, false, locks);
    if (!locks.acquire()) {
        return false;
    }
    struct RamDefault {
        const char* drawer;
        const char* assign;  // nullptr for none
    };
    constexpr RamDefault kDefaults[] = {
        {"T", "T"}, {"Env", "ENV"}, {"Clipboards", nullptr}};
    u32 env_node = RamFs::kNone;
    bool env_made = false;
    for (const RamDefault& def : kDefaults) {
        u32 node = RamFs::kNone;
        const bool made = ram_.find_path(def.drawer, node) != 0;
        if (made && ram_.create_dir(0, def.drawer, node) != 0) {
            return false;
        }
        if (def.assign == nullptr) {
            continue;
        }
        if (same_name(def.assign, length_of(def.assign), "ENV")) {
            env_node = node;
            env_made = made;
        }
        bool table_full = false;
        if (DosOps::find_assign(*this, def.assign, length_of(def.assign)) == nullptr &&
            !DosOps::add_default_assign(*this, b, def.assign, def.drawer,
                                        DosOps::ram_entry(*this, node), table_full)) {
            return false;
        }
    }
    DosOps::relink_dos_list(*this, b);
    locks.release();
    if (!b.ok()) {
        return false;
    }
    // The saved variables, unless a script made ENV: and so filled it.
    DirEntry envarc_dir{};
    if (env_made &&
        DosOps::fs_find(*this, boot_vol_, "Prefs/Env-Archive", envarc_dir) == 0 &&
        envarc_dir.is_dir) {
        bool copy_failed = false;
        DosOps::copy_envarc_dir(*this, "Prefs/Env-Archive", env_node, 0, copy_failed);
    }
    return true;
}

u32 Dos::load_seg(const char* path) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::LoadSeg)];
    if (m_ != nullptr && exec_ != nullptr && path != nullptr && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.string(path);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(path).text(" to a patch").send();
            return 0;
        }
        const CallResult c = exec_->call_patched(s, kLoadSeg, base_, args_of<kLoadSeg>(copy));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return load_seg_body(path);
}

// body of: LoadSeg load_seg load_seg_lvo
u32 Dos::load_seg_body(const char* path) {
    if (m_ == nullptr || path == nullptr) {
        return 0;
    }
    Bus b(*m_);
    char name[kMaxName];
    u32 length = 0;
    while (path[length] != '\0') {
        if (++length == kMaxName) {
            DosOps::set_io_err(*this, b, ERROR_INVALID_COMPONENT_NAME);
            return 0;
        }
    }
    for (u32 i = 0; i <= length; ++i) {
        name[i] = path[i];
    }
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    u32 error = 0;
    if (!DosOps::locate(*this, b, name, vol, resolved, entry, error)) {
        if (b.ok()) {
            DosOps::set_io_err(*this, b, error);
        }
        return 0;
    }
    if (entry.is_dir) {
        DosOps::set_io_err(*this, b, ERROR_OBJECT_WRONG_TYPE);
        return 0;
    }
    const u32 file_size = DosOps::fs_size(*this, entry);
    if (file_size == 0) {
        DosOps::set_io_err(*this, b, ERROR_FILE_NOT_OBJECT);
        return 0;
    }
    // The file is read into guest memory for the loader and dropped after.
    const u32 file = exec_->raw_alloc(file_size, MEMF_PUBLIC);
    if (file == 0) {
        DosOps::set_io_err(*this, b, ERROR_NO_FREE_STORE);
        return 0;
    }
    u32 got = 0;
    if (DosOps::fs_read(*this, entry, 0, m_->mem.base + file, file_size, got) != 0) {
        exec_->raw_free(file, file_size);
        DosOps::set_io_err(*this, b, ERROR_NOT_A_DOS_DISK);
        return 0;
    }
    // A file that does not start with HUNK_HEADER is no executable; one
    // that does but fails to load is a bad one.
    u32 magic = 0;
    if (got < 4 || !m_->mem.read32(file, magic) || magic != hunk_detail::kHunkHeader) {
        exec_->raw_free(file, file_size);
        DosOps::set_io_err(*this, b, ERROR_FILE_NOT_OBJECT);
        return 0;
    }
    SegmentTracker tracker{exec_, {}, {}, 0};
    u32 seglist = 0;
    const HunkError loaded = hunk_load(m_->mem.base + file, got, m_->mem,
                                       HunkAllocator{SegmentTracker::alloc, &tracker}, seglist);
    exec_->raw_free(file, file_size);
    if (loaded != HunkError::Ok) {
        tracker.free_all();
        DosOps::set_io_err(*this, b,
                           loaded == HunkError::OutOfMemory ? ERROR_NO_FREE_STORE : ERROR_BAD_HUNK);
        return 0;
    }
    m_->jit->flush();
    return seglist;
}

Dos::FileInfo Dos::file_info(const char* name) {
    const FunctionSlot& lock = slots_[slot_of(dos_lvo::Lock)];
    const FunctionSlot& examine_slot = slots_[slot_of(dos_lvo::Examine)];
    const FunctionSlot& unlock = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr &&
        (exec_->patched(lock) || exec_->patched(examine_slot) || exec_->patched(unlock))) {
        return file_info_through_patches(name);
    }
    return file_info_body(name);
}

// body of: Examine file_info
Dos::FileInfo Dos::file_info_body(const char* name) {
    FileInfo info;
    DirEntry entry{};
    info.kind = DosOps::find_named(*this, name, entry);
    if (info.kind != TargetKind::File && info.kind != TargetKind::Dir) {
        return info;
    }
    DosOps::FsMeta meta{};
    const u32 error = DosOps::fs_meta(*this, entry, meta);
    if (error != 0) {
        set_last_error(error);
        return FileInfo{};
    }
    info.protection = meta.protection;
    info.size = info.kind == TargetKind::File ? DosOps::fs_size(*this, entry) : 0;
    info.blocks = meta.num_blocks;
    info.days = meta.days;
    info.minutes = meta.minute;
    info.ticks = meta.tick;
    __builtin_memcpy(info.comment, meta.comment, sizeof info.comment);
    return info;
}

Dos::Target Dos::examine(const char* name) {
    const FunctionSlot& lock = slots_[slot_of(dos_lvo::Lock)];
    const FunctionSlot& examine_slot = slots_[slot_of(dos_lvo::Examine)];
    const FunctionSlot& unlock = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr &&
        (exec_->patched(lock) || exec_->patched(examine_slot) || exec_->patched(unlock))) {
        return examine_through_patches(name);
    }
    return examine_body(name);
}

// body of: Examine examine
Dos::Target Dos::examine_body(const char* name) {
    DirEntry entry{};
    Target target;
    target.kind = DosOps::find_named(*this, name, entry);
    target.size = target.kind == TargetKind::File ? DosOps::fs_size(*this, entry) : 0;
    return target;
}

bool Dos::list_dir(const char* name, void (*visit)(void* ctx, const char* name, bool is_dir),
                   void* ctx, u32& error) {
    const FunctionSlot& lock = slots_[slot_of(dos_lvo::Lock)];
    const FunctionSlot& examine_slot = slots_[slot_of(dos_lvo::Examine)];
    const FunctionSlot& ex_next = slots_[slot_of(dos_lvo::ExNext)];
    const FunctionSlot& unlock = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr &&
        (exec_->patched(lock) || exec_->patched(examine_slot) || exec_->patched(ex_next) ||
         exec_->patched(unlock))) {
        return list_dir_through_patches(name, visit, ctx, error);
    }
    return list_dir_body(name, visit, ctx, error);
}

// body of: ExNext list_dir
bool Dos::list_dir_body(const char* name, void (*visit)(void* ctx, const char* name, bool is_dir),
                        void* ctx, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    struct Visit {
        void (*fn)(void* ctx, const char* name, bool is_dir);
        void* ctx;
    } v{visit, ctx};
    auto collect = [](void* at, const DirEntry& entry) {
        const Visit* visitor = static_cast<const Visit*>(at);
        if (visitor->fn != nullptr) {
            visitor->fn(visitor->ctx, entry.name, entry.is_dir);
        }
    };
    const u32 err = DosOps::fs_list(*this, vol, resolved, collect, &v);
    if (err != 0) {
        error = err;
        set_last_error(err);
        return false;
    }
    set_last_error(0);
    return true;
}

bool Dos::examine_lock(u32 lock, u32 fib) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Examine)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kExamine, base_, args_of<kExamine>(lock, fib));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    Bus b(*m_);
    return DosOps::examine_impl(*this, b, lock, fib);
}

bool Dos::ex_next_lock(u32 lock, u32 fib) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::ExNext)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kExNext, base_, args_of<kExNext>(lock, fib));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    Bus b(*m_);
    return DosOps::ex_next_impl(*this, b, lock, fib);
}

bool Dos::info_lock(u32 lock, u32 id) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Info)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kInfo, base_, args_of<kInfo>(lock, id));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    Bus b(*m_);
    return DosOps::fill_info_data(*this, b, lock, id);
}

Dos::Target Dos::examine_through_patches(const char* name) {
    Target target;
    const u32 lock = lock_path(name);
    if (lock == 0) {
        return target;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    if (fib == 0) {
        LogLine().text("dos: no memory to examine ").text(name).text(" through a patch").send();
        set_last_error(ERROR_NO_FREE_STORE);
        unlock_path(lock);
        return target;
    }
    const bool examined = examine_lock(lock, fib);
    unlock_path(lock);
    if (!examined) {
        return target;
    }
    Bus b(*m_);
    const i32 type = static_cast<i32>(b.r32(fib + fib_DirEntryType));
    if (!b.ok()) {
        return target;
    }
    target.kind = type == static_cast<i32>(ST_ROOT) ? TargetKind::VolumeRoot
                  : type > 0                    ? TargetKind::Dir
                                                : TargetKind::File;
    target.size = target.kind == TargetKind::File ? b.r32(fib + fib_Size) : 0;
    return b.ok() ? target : Target{};
}

Dos::FileInfo Dos::file_info_through_patches(const char* name) {
    FileInfo info;
    const u32 lock = lock_path(name);
    if (lock == 0) {
        return info;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    if (fib == 0) {
        LogLine().text("dos: no memory to examine ").text(name).text(" through a patch").send();
        set_last_error(ERROR_NO_FREE_STORE);
        unlock_path(lock);
        return info;
    }
    const bool examined = examine_lock(lock, fib);
    unlock_path(lock);
    if (!examined) {
        return info;
    }
    Bus b(*m_);
    const i32 type = static_cast<i32>(b.r32(fib + fib_DirEntryType));
    if (!b.ok()) {
        return info;
    }
    info.kind = type == static_cast<i32>(ST_ROOT) ? TargetKind::VolumeRoot
                : type > 0                    ? TargetKind::Dir
                                              : TargetKind::File;
    if (info.kind == TargetKind::VolumeRoot) {
        return info;
    }
    info.protection = b.r32(fib + fib_Protection);
    info.size = info.kind == TargetKind::File ? b.r32(fib + fib_Size) : 0;
    info.blocks = b.r32(fib + fib_NumBlocks);
    info.days = b.r32(fib + fib_DateStamp + ds_Days);
    info.minutes = b.r32(fib + fib_DateStamp + ds_Minute);
    info.ticks = b.r32(fib + fib_DateStamp + ds_Tick);
    b.string(fib + fib_Comment, info.comment, sizeof info.comment);
    return b.ok() ? info : FileInfo{};
}

bool Dos::list_dir_through_patches(const char* name,
                                   void (*visit)(void* ctx, const char* name, bool is_dir),
                                   void* ctx, u32& error) {
    error = 0;
    const u32 lock = lock_path(name);
    if (lock == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    bool ok = fib != 0;
    if (!ok) {
        error = ERROR_NO_FREE_STORE;
        LogLine().text("dos: no memory to list ").text(name).text(" through a patch").send();
    } else {
        ok = examine_lock(lock, fib);
    }
    while (ok) {
        if (!ex_next_lock(lock, fib)) {
            const u32 err = last_error(exec_->this_task());
            if (err != 0 && err != ERROR_NO_MORE_ENTRIES) {
                error = err;
                ok = false;
            }
            break;
        }
        Bus b(*m_);
        char entry[108];
        const bool named = b.string(fib + fib_FileName, entry, sizeof entry);
        const i32 type = static_cast<i32>(b.r32(fib + fib_DirEntryType));
        if (!named || !b.ok()) {
            ok = false;
            break;
        }
        if (visit != nullptr) {
            visit(ctx, entry, type > 0);
        }
    }
    unlock_path(lock);
    if (!ok) {
        if (error == 0) {
            error = last_error(exec_->this_task());
        }
        set_last_error(error);
        return false;
    }
    set_last_error(0);
    return true;
}

u32 Dos::lock_path(const char* name) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Lock)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            return 0;
        }
        const CallResult c =
            exec_->call_patched(s, kLock, base_, args_of<kLock>(copy, SHARED_LOCK));
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return lock_path_body(name);
}

// body of: Lock lock_path
u32 Dos::lock_path_body(const char* name) {
    if (m_ == nullptr || name == nullptr) {
        return 0;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    u32 error = 0;
    if (!DosOps::locate(*this, b, name, vol, resolved, entry, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return 0;
    }
    u32 lock = 0;
    if (!DosOps::alloc_user_lock(*this, b, resolved, entry, SHARED_LOCK, lock)) {
        return 0;
    }
    return lock;
}

bool Dos::unlock_path(u32 lock) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kUnLock, base_, args_of<kUnLock>(lock));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran;
        }
    }
    return unlock_path_body(lock);
}

// body of: UnLock unlock_path
bool Dos::unlock_path_body(u32 lock) {
    if (m_ == nullptr) {
        return false;
    }
    return DosOps::free_user_lock(*this, lock);
}

bool Dos::volume_usage(const char* name, u32& blocks, u32& used) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Info)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        VolumeInfo info;
        const bool found = volume_info(name, info);
        blocks = info.blocks;
        used = info.used;
        return found;
    }
    return volume_usage_body(name, blocks, used);
}

// body of: Info volume_usage
bool Dos::volume_usage_body(const char* name, u32& blocks, u32& used) {
    VolumeInfo info;
    const bool found = volume_info(name, info);
    blocks = info.blocks;
    used = info.used;
    return found;
}

bool Dos::volume_info(const char* name, VolumeInfo& out) {
    const FunctionSlot& lock = slots_[slot_of(dos_lvo::Lock)];
    const FunctionSlot& info = slots_[slot_of(dos_lvo::Info)];
    const FunctionSlot& unlock = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr &&
        (exec_->patched(lock) || exec_->patched(info) || exec_->patched(unlock))) {
        return volume_info_through_patches(name, out);
    }
    return volume_info_body(name, out);
}

// body of: Info volume_info
bool Dos::volume_info_body(const char* name, VolumeInfo& out) {
    out = VolumeInfo{};
    if (m_ == nullptr || name == nullptr) {
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    u32 error = 0;
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    DirEntry entry{};
    const u32 err = DosOps::fs_find(*this, vol, resolved, entry);
    if (err != 0) {
        if (b.ok()) {
            set_last_error(err);
        }
        return false;
    }
    DosOps::volume_blocks(*this, entry, out.blocks, out.used);
    u32 node = 0;
    if (entry.volume == kVolRam) {
        out.block_bytes = 512;
        node = ram_volume_node_;
    } else if (entry.volume == kVolRomFonts) {
        out.block_bytes = 512;
    } else {
        out.block_bytes = drives_[entry.volume].volume.ffs ? 512 : 488;
        node = volume_node_[entry.volume];
    }
    out.writable = DosOps::writable(*this, entry.volume);
    if (node != 0) {
        out.days = b.r32(node + dol_VolumeDate + ds_Days);
        out.minutes = b.r32(node + dol_VolumeDate + ds_Minute);
        out.ticks = b.r32(node + dol_VolumeDate + ds_Tick);
    }
    return b.ok();
}

bool Dos::volume_info_through_patches(const char* name, VolumeInfo& out) {
    out = VolumeInfo{};
    const u32 lock = lock_path(name);
    if (lock == 0) {
        return false;
    }
    GuestArgs args(*exec_);
    const u32 id = args.buffer(id_SIZEOF);
    if (id == 0) {
        LogLine().text("dos: no memory to ask the volume of ").text(name).send();
        set_last_error(ERROR_NO_FREE_STORE);
        unlock_path(lock);
        return false;
    }
    const bool informed = info_lock(lock, id);
    Bus b(*m_);
    bool ok = informed;
    if (ok) {
        out.blocks = b.r32(id + id_NumBlocks);
        out.used = b.r32(id + id_NumBlocksUsed);
        out.block_bytes = b.r32(id + id_BytesPerBlock);
        out.writable = b.r32(id + id_DiskState) == ID_VALIDATED;
        // The function has no word for the date; the lock names the volume
        // node that keeps it.
        const u32 volume = b.r32((lock << 2) + fl_Volume);
        if (volume != 0) {
            const u32 node = volume << 2;
            out.days = b.r32(node + dol_VolumeDate + ds_Days);
            out.minutes = b.r32(node + dol_VolumeDate + ds_Minute);
            out.ticks = b.r32(node + dol_VolumeDate + ds_Tick);
        }
        ok = b.ok();
    }
    unlock_path(lock);
    return ok;
}

void Dos::unload_seg(u32 seglist) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::UnLoadSeg)];
    if (m_ != nullptr && exec_ != nullptr && seglist != 0 && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kUnLoadSeg, base_, args_of<kUnLoadSeg>(seglist));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    unload_seg_body(seglist);
}

// body of: UnLoadSeg unload_seg
void Dos::unload_seg_body(u32 seglist) {
    if (m_ != nullptr && seglist != 0) {
        DosOps::unload(*this, seglist);
    }
}

bool Dos::create_native_process(const char* name, u32 stack_bytes, u32& process) {
    u32 cli = 0;
    NewProcess spec{};
    spec.name = name;
    spec.stack_bytes = stack_bytes;
    spec.args = "";
    spec.start = false;
    return build_process(spec, process, cli);
}

bool Dos::create_program_process(const char* name, u32 seglist, u32 stack_bytes,
                                 u32 current_dir, u32& process) {
    u32 cli = 0;
    NewProcess spec{};
    spec.name = name;
    spec.seglist = seglist;
    spec.free_seglist = false;
    spec.stack_bytes = stack_bytes;
    spec.current_dir = current_dir;
    spec.args = "";
    spec.start = false;
    return build_process(spec, process, cli);
}

void Dos::end_process(u32 process) {
    if (m_ != nullptr && process != 0) {
        process_ended(process, false);
    }
}

bool Dos::read_file(const char* name, u8* data, u32 capacity, u32& got, u32& error) {
    const FunctionSlot& open = slots_[slot_of(dos_lvo::Open)];
    const FunctionSlot& read = slots_[slot_of(dos_lvo::Read)];
    const FunctionSlot& close = slots_[slot_of(dos_lvo::Close)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && data != nullptr &&
        (exec_->patched(open) || exec_->patched(read) || exec_->patched(close))) {
        return read_file_through_patches(name, data, capacity, got, error);
    }
    return read_file_body(name, data, capacity, got, error);
}

// body of: Open read_file
bool Dos::read_file_body(const char* name, u8* data, u32 capacity, u32& got, u32& error) {
    got = 0;
    error = 0;
    if (m_ == nullptr || name == nullptr || data == nullptr) {
        return false;
    }
    DirEntry entry{};
    if (!DosOps::locate_readable(*this, name, entry, error)) {
        return false;
    }
    const u32 size = DosOps::fs_size(*this, entry);
    if (size > capacity) {
        error = ERROR_OBJECT_TOO_LARGE;
        set_last_error(error);
        return false;
    }
    u32 read = 0;
    const u32 err = DosOps::fs_read(*this, entry, 0, data, size, read);
    if (err != 0) {
        error = err;
        set_last_error(err);
        return false;
    }
    got = read;
    return true;
}

bool Dos::read_head(const char* name, u8* data, u32 bytes) {
    const FunctionSlot& open = slots_[slot_of(dos_lvo::Open)];
    const FunctionSlot& read = slots_[slot_of(dos_lvo::Read)];
    const FunctionSlot& close = slots_[slot_of(dos_lvo::Close)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && data != nullptr &&
        (exec_->patched(open) || exec_->patched(read) || exec_->patched(close))) {
        return read_head_through_patches(name, data, bytes);
    }
    return read_head_body(name, data, bytes);
}

// body of: Open read_head
bool Dos::read_head_body(const char* name, u8* data, u32 bytes) {
    if (m_ == nullptr || name == nullptr || data == nullptr) {
        return false;
    }
    DirEntry entry{};
    u32 error = 0;
    u32 read = 0;
    return DosOps::locate_readable(*this, name, entry, error) &&
           DosOps::fs_size(*this, entry) >= bytes &&
           DosOps::fs_read(*this, entry, 0, data, bytes, read) == 0 && read == bytes;
}

bool Dos::read_file_through_patches(const char* name, u8* data, u32 capacity, u32& got,
                                    u32& error) {
    got = 0;
    error = 0;
    const u32 fh = open_redirection(name, false, false);
    if (fh == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    bool ok = true;
    bool too_large = false;
    u32 total = 0;
    for (;;) {
        const bool full = total == capacity;
        u8 beyond = 0;
        u32 n = 0;
        u32 step_error = 0;
        if (!read_handle(fh, full ? &beyond : data + total, full ? 1 : capacity - total, n,
                         step_error)) {
            error = step_error;
            ok = false;
            break;
        }
        if (n == 0) {
            break;
        }
        if (full) {
            too_large = true;
            break;
        }
        total += n;
    }
    close_redirection(fh);
    if (too_large) {
        error = ERROR_OBJECT_TOO_LARGE;
    }
    if (too_large || !ok) {
        set_last_error(error);
        return false;
    }
    got = total;
    return true;
}

bool Dos::read_head_through_patches(const char* name, u8* data, u32 bytes) {
    const u32 fh = open_redirection(name, false, false);
    if (fh == 0) {
        return false;
    }
    bool ok = true;
    u32 total = 0;
    while (total < bytes) {
        u32 n = 0;
        u32 step_error = 0;
        if (!read_handle(fh, data + total, bytes - total, n, step_error) || n == 0) {
            ok = false;
            break;
        }
        total += n;
    }
    close_redirection(fh);
    return ok;
}

bool Dos::write_file(const char* name, const u8* data, u32 bytes, u32& error) {
    const FunctionSlot& open = slots_[slot_of(dos_lvo::Open)];
    const FunctionSlot& write = slots_[slot_of(dos_lvo::Write)];
    const FunctionSlot& close = slots_[slot_of(dos_lvo::Close)];
    const FunctionSlot& remove = slots_[slot_of(dos_lvo::DeleteFile)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr &&
        (data != nullptr || bytes == 0) &&
        (exec_->patched(open) || exec_->patched(write) || exec_->patched(close) ||
         exec_->patched(remove))) {
        return write_file_through_patches(name, data, bytes, error);
    }
    return write_file_body(name, data, bytes, error);
}

// body of: Open write_file
bool Dos::write_file_body(const char* name, const u8* data, u32 bytes, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr || (data == nullptr && bytes != 0)) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    if (vol != kVolRam) {
        error = DosOps::write_disk_file(*this, vol, resolved, data, bytes);
        if (error != 0) {
            set_last_error(error);
        }
        return error == 0;
    }
    if (resolved[0] == '\0') {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    char parent[kMaxPath];
    const char* leaf = nullptr;
    DosOps::split_parent_and_leaf(resolved, parent, leaf);
    u32 parent_node = RamFs::kNone;
    const u32 p_err = ram_.find_path(parent, parent_node);
    if (p_err != 0) {
        error = p_err == ERROR_OBJECT_NOT_FOUND ? ERROR_DIR_NOT_FOUND : p_err;
        set_last_error(error);
        return false;
    }
    if (!ram_.node(parent_node).is_dir) {
        error = ERROR_DIR_NOT_FOUND;
        set_last_error(error);
        return false;
    }
    u32 existing = RamFs::kNone;
    if (ram_.find(parent_node, leaf, existing) == 0 &&
        DosOps::ram_denies(*this, existing, DosOps::kFibfWrite)) {
        error = ERROR_WRITE_PROTECTED;
        set_last_error(error);
        return false;
    }
    u32 node = RamFs::kNone;
    const u32 c_err = ram_.create_file(parent_node, leaf, node);
    if (c_err != 0) {
        error = c_err;
        set_last_error(error);
        return false;
    }
    const u32 w_err = ram_.write(node, 0, data, bytes);
    if (w_err != 0) {
        error = w_err;
        set_last_error(error);
        return false;
    }
    return true;
}

bool Dos::write_file_through_patches(const char* name, const u8* data, u32 bytes, u32& error) {
    error = 0;
    const u32 fh = open_redirection(name, true, false);
    if (fh == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    const bool written = bytes == 0 || write_handle(fh, data, bytes);
    close_redirection(fh);
    if (!written) {
        error = last_error(exec_->this_task());
        // A file that cannot be written to its end is not left behind.
        u32 ignored = 0;
        delete_file(name, ignored);
        set_last_error(error);
        return false;
    }
    return true;
}

bool Dos::replace_file(const char* name, const u8* data, u32 bytes, u32& error) {
    const FunctionSlot& open = slots_[slot_of(dos_lvo::Open)];
    const FunctionSlot& write = slots_[slot_of(dos_lvo::Write)];
    const FunctionSlot& close = slots_[slot_of(dos_lvo::Close)];
    const bool through_patches =
        exec_ != nullptr &&
        (exec_->patched(open) || exec_->patched(write) || exec_->patched(close));
    const bool ok = replace_file_body(name, data, bytes, error);
    if (!ok && through_patches && error == 0) {
        error = last_error(exec_->this_task());
    }
    return ok;
}

// body of: Open replace_file
bool Dos::replace_file_body(const char* name, const u8* data, u32 bytes, u32& error) {
    const Target old = examine(name);
    std::vector<u8> kept(old.kind == TargetKind::File ? old.size : 0);
    u32 got = 0;
    u32 ignored = 0;
    const bool restore = old.kind == TargetKind::File &&
                         (old.size == 0 || read_file(name, kept.data(), old.size, got, ignored));
    if (write_file(name, data, bytes, error)) {
        return true;
    }
    if (restore) {
        write_file(name, kept.data(), got, ignored);
        set_last_error(error);
    }
    return false;
}

bool Dos::delete_file(const char* name, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::DeleteFile)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kDeleteFile, base_, args_of<kDeleteFile>(copy));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return delete_file_body(name, error);
}

// body of: DeleteFile delete_file
bool Dos::delete_file_body(const char* name, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve(*this, b, name, vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    if (DosOps::overlay_file_for_change(*this, vol, resolved) != nullptr) {
        error = ERROR_WRITE_PROTECTED;
        set_last_error(error);
        return false;
    }
    if (vol != kVolRam) {
        error = DosOps::delete_disk_object(*this, vol, resolved, false);
        if (error != 0) {
            set_last_error(error);
        }
        return error == 0;
    }
    if (resolved[0] == '\0') {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    u32 node = RamFs::kNone;
    const u32 f_err = ram_.find_path(resolved, node);
    if (f_err != 0) {
        error = f_err;
        set_last_error(error);
        return false;
    }
    if (node == 0 || ram_.node(node).is_dir) {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    const u32 r_err = ram_.remove(node);
    if (r_err != 0) {
        error = r_err;
        set_last_error(error);
        return false;
    }
    return true;
}

bool Dos::delete_object(const char* name, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::DeleteFile)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kDeleteFile, base_, args_of<kDeleteFile>(copy));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return delete_object_body(name, error);
}

// body of: DeleteFile delete_object
bool Dos::delete_object_body(const char* name, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    error = DosOps::delete_resolved(*this, vol, resolved);
    return DosOps::end_public(*this, error);
}

bool Dos::rename_path(const char* from, const char* to, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Rename)];
    if (m_ != nullptr && exec_ != nullptr && from != nullptr && to != nullptr &&
        exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 old_copy = args.string(from);
        const u32 new_copy = args.string(to);
        if (old_copy == 0 || new_copy == 0) {
            LogLine().text("dos: no memory to hand a rename to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kRename, base_, args_of<kRename>(old_copy, new_copy));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return rename_path_body(from, to, error);
}

// body of: Rename rename_path
bool Dos::rename_path_body(const char* from, const char* to, u32& error) {
    error = 0;
    if (m_ == nullptr || from == nullptr || to == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 old_vol = kVolDf0;
    u8 new_vol = kVolDf0;
    char old_resolved[kMaxPath];
    char new_resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, from, old_vol, old_resolved, error) ||
        !DosOps::resolve_public(*this, b, to, new_vol, new_resolved, error)) {
        return false;
    }
    error = DosOps::rename_resolved(*this, b, old_vol, old_resolved, new_vol, new_resolved);
    return DosOps::end_public(*this, error) && b.ok();
}

bool Dos::make_dir(const char* name, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::CreateDir)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kCreateDir, base_, args_of<kCreateDir>(copy));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                // CreateDir answers a lock, which Hombre does not keep.
                unlock_path(c.d0);
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return make_dir_body(name, error);
}

// body of: CreateDir make_dir
bool Dos::make_dir_body(const char* name, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    DirEntry entry{};
    char canonical[kMaxPath];
    error = DosOps::create_dir_resolved(*this, vol, resolved, entry, canonical);
    return DosOps::end_public(*this, error);
}

bool Dos::set_protection_bits(const char* name, u32 mask, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::SetProtection)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kSetProtection, base_, args_of<kSetProtection>(copy, mask));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return set_protection_bits_body(name, mask, error);
}

// body of: SetProtection set_protection_bits
bool Dos::set_protection_bits_body(const char* name, u32 mask, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    error = DosOps::set_protection_resolved(*this, vol, resolved, mask);
    return DosOps::end_public(*this, error);
}

bool Dos::set_file_comment(const char* name, const char* comment, u32& error) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::SetComment)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && comment != nullptr &&
        exec_->patched(s)) {
        error = 0;
        GuestArgs args(*exec_);
        const u32 name_copy = args.string(name);
        const u32 comment_copy = args.string(comment);
        if (name_copy == 0 || comment_copy == 0) {
            LogLine().text("dos: no memory to hand a comment to a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c = exec_->call_patched(
            s, kSetComment, base_, args_of<kSetComment>(name_copy, comment_copy));
        if (c.state != CallState::Refused) {
            if (c.state == CallState::Ran && c.d0 != 0) {
                return true;
            }
            error = last_error(exec_->this_task());
            return false;
        }
    }
    return set_file_comment_body(name, comment, error);
}

// body of: SetComment set_file_comment
bool Dos::set_file_comment_body(const char* name, const char* comment, u32& error) {
    error = 0;
    if (m_ == nullptr || name == nullptr || comment == nullptr) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    // A disk would call a comment that does not fit a bad name.
    u32 length = 0;
    while (length <= RamFs::kMaxComment && comment[length] != '\0') {
        ++length;
    }
    if (length > RamFs::kMaxComment) {
        error = ERROR_COMMENT_TOO_BIG;
        return DosOps::end_public(*this, error);
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    if (!DosOps::resolve_public(*this, b, name, vol, resolved, error)) {
        return false;
    }
    error = DosOps::set_comment_resolved(*this, vol, resolved, comment);
    return DosOps::end_public(*this, error);
}

bool Dos::run_command(const char* path, const char* args, u32& result, u64 max_blocks) {
    return run_command_in(procs_[0].process, path, args, result, max_blocks);
}

bool Dos::run_command_in(u32 process, const char* path, const char* args, u32& result,
                         u64 max_blocks, u32 input, u32 output) {
    if (m_ == nullptr || path == nullptr || args == nullptr) {
        return false;
    }
    const i32 found = proc_index_.find(process);
    if (found < 0) {
        LogLine().text("dos: ").text(path).text(" for an unknown process ").hex(process).send();
        return false;
    }
    const u32 index = static_cast<u32>(found);
    ProcContext& p = procs_[index];
    if (p.running) {
        LogLine().text("dos: ").text(path).text(" started while a command runs").send();
        return false;
    }
    if (p.cli == 0) {
        LogLine().text("dos: ").text(path).text(" in a process with no CLI").send();
        return false;
    }
    // A shell process runs its own commands from its own task. Only the
    // boot task's command comes from the kernel, which sets that task.
    if (index != 0 && exec_->this_task() != p.process) {
        LogLine().text("dos: ").text(path).text(" started outside its process").send();
        return false;
    }
    u32 length = 0;
    while (args[length] != '\0') {
        if (++length > kMaxArgs) {
            LogLine().text("dos: the argument line of ").text(path).text(" is longer than ")
                .dec(kMaxArgs).text(" bytes").send();
            return false;
        }
    }
    const u32 seglist = load_seg(path);
    if (seglist == 0) {
        LogLine().text("dos: cannot load ").text(path).send();
        return false;
    }

    // The argument line ends in a newline, as the shell passes it.
    for (u32 i = 0; i < length; ++i) {
        p.input[i] = args[i];
    }
    if (length == 0 || p.input[length - 1] != '\n') {
        p.input[length++] = '\n';
    }
    p.input_length = length;
    p.input_pos = 0;

    Bus b(*m_);
    for (u32 i = 0; i < length; ++i) {
        b.w8(p.args + i, static_cast<u8>(p.input[i]));
    }
    b.w8(p.args + length, 0);
    put_bstr(b, p.command_name, path, 255);
    b.w32(p.cli + cli_CommandName, p.command_name >> 2);
    b.w32(p.cli + cli_Module, seglist);
    // The link out of the first segment, to see whether the program cut its
    // seglist to keep the rest of its code after it returns.
    const u32 first_link = b.r32(seglist << 2);
    b.w32(p.cli + cli_ReturnCode, 0);
    b.w32(p.process + pr_Result2, 0);
    b.w32(p.process + pr_Arguments, p.args);

    // The stack: its size at 4(SP), which pr_ReturnAddr points at, and the
    // return address call_guest pushes at (SP).
    const u32 top = p.stack + kStackBytes;
    b.w32(top - 4, kStackBytes);
    b.w32(p.process + pr_ReturnAddr, top - 4);
    b.w32(p.process + TC_SPREG, top - 8);
    const u32 saved_current_dir = b.r32(p.process + pr_CurrentDir);
    const u32 saved_cis = b.r32(p.process + pr_CIS);
    const u32 saved_cos = b.r32(p.process + pr_COS);
    const u32 saved_home_dir = b.r32(p.process + pr_HomeDir);
    if (!b.ok()) {
        unload_seg(seglist);
        return false;
    }
    if (input != 0) {
        b.w32(p.process + pr_CIS, input);
    }
    if (output != 0) {
        b.w32(p.process + pr_COS, output);
    }
    // PROGDIR: is the directory the program was loaded from. Its lock is
    // the command's, so that the cleanup of the command, or of a process
    // removed while it runs, frees it.
    const u32 home_dir = DosOps::program_dir_lock(*this, b, path, p.process);
    if (const i64 slot = DosOps::lock_slot(*this, home_dir); home_dir != 0 && slot >= 0) {
        lock_slots_[slot].owner = index + 1;
    }
    b.w32(p.process + pr_HomeDir, home_dir);
    CpuState& cpu = m_->cpu;
    for (u32 i = 0; i < 8; ++i) {
        cpu.d[i] = 0;
        cpu.a[i] = 0;
    }
    cpu.d[0] = length;
    cpu.a[0] = p.args;
    // A BCPL command's first jump through A5 reaches the unsupported stub;
    // other programs never look at its initial value.
    cpu.a[5] = bcpl_stub_;
    cpu.a[7] = top - 4;
    if (index == 0) {
        exec_->set_this_task(p.process);
    }

    // The command is a program of its own, which the caller ends with
    // Exec::end_program once all it left is cleaned up.
    exec_->begin_program(p.process, seglist, true);
    p.running = true;
    p.exited = false;
    const GuestRun guest(*exec_);
    const ExitReason why = m_->jit->call_guest((seglist << 2) + 4, max_blocks);
    // A process another processor removed is cleaned up already, and its
    // memory and context may be another's by now.
    if (exec_->leave_if_removed()) {
        return false;
    }
    p.running = false;
    // What the program locked and did not give back goes before its end is
    // seen to, which may wait for the same locks.
    exec_->release_program_locks(p.process);
    // A program that put another seglist in cli_Module, or cut the link out
    // of its first segment, keeps that code for the processes it started:
    // they outlive it, and only what cli_Module still holds is unloaded.
    u32 module = seglist;
    m_->mem.read32(p.cli + cli_Module, module);
    u32 link_now = first_link;
    m_->mem.read32(seglist << 2, link_now);
    const bool detached = module != seglist || link_now != first_link;
    if (detached) {
        exec_->detach_tasks_of(p.process);
    }
    // Ending the boot task's children and restoring its nest counts switches
    // back to the boot task, which is the kernel's call and no shell's.
    if (index == 0 && exec_->scheduler().current() == 0) {
        exec_->end_child_tasks();
        exec_->reset_nest_counts();
    }
    exec_->end_tasks_of(p.process);
    exec_->reset_task_state(p.process);
    DosOps::cleanup_command(*this, p.process, saved_current_dir, saved_home_dir, saved_cis,
                            saved_cos, index + 1);
    // A command that did not end by itself, as one the system monitor ended,
    // never reaches its FreeArgs. One whose processes outlive it may have
    // handed them its arguments.
    const bool ended_by_itself =
        why == ExitReason::Returned || (why == ExitReason::Halt && p.exited);
    DosOps::end_args_of(*this, index + 1, !ended_by_itself && !detached);
    if (input != 0) {
        m_->mem.write32(p.process + pr_CIS, saved_cis);
    }
    if (output != 0) {
        m_->mem.write32(p.process + pr_COS, saved_cos);
    }
    // cleanup_command freed the command's PROGDIR: lock with its others.
    m_->mem.write32(p.process + pr_HomeDir, saved_home_dir);
    drain_deferred();
    bool ok = false;
    if (why == ExitReason::Returned) {
        result = cpu.d[0];
        ok = true;
    } else if (why == ExitReason::Halt && p.exited) {
        result = p.exit_code;
        cpu.exit = ExitReason::None;
        ok = true;
    } else {
        LogLine().text("dos: ").text(path).text(" ended with ").text(exit_reason_name(why)).send();
    }
    p.exited = false;
    p.input_length = 0;
    p.input_pos = 0;
    m_->mem.write32(p.cli + cli_Module, 0);
    if (ok) {
        m_->mem.write32(p.cli + cli_ReturnCode, result);
        u32 io_err = 0;
        m_->mem.read32(p.process + pr_Result2, io_err);
        m_->mem.write32(p.cli + cli_Result2, io_err);
    }
    unload_seg(module);
    return ok;
}

bool Dos::target_runs(u32 process) const {
    if (exec_ == nullptr || exec_->this_task() == 0) {
        return false;
    }
    const u32 task = exec_->this_task();
    if (process == 0) {
        return task == procs_[0].process;
    }
    return proc_index_.find(process) >= 0 && task == process;
}

bool Dos::change_dir(const char* path, u32& error, u32 process) {
    const FunctionSlot& lock = slots_[slot_of(dos_lvo::Lock)];
    const FunctionSlot& current = slots_[slot_of(dos_lvo::CurrentDir)];
    const FunctionSlot& unlock = slots_[slot_of(dos_lvo::UnLock)];
    if (m_ != nullptr && exec_ != nullptr && path != nullptr && target_runs(process) &&
        (exec_->patched(lock) || exec_->patched(current) || exec_->patched(unlock))) {
        return change_dir_through_patches(path, error, process);
    }
    return change_dir_body(path, error, process);
}

// body of: CurrentDir change_dir
bool Dos::change_dir_body(const char* path, u32& error, u32 process) {
    if (m_ == nullptr || path == nullptr) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    ProcContext& p = context_for(process);
    if (length_of(path) >= kMaxName) {
        error = ERROR_INVALID_COMPONENT_NAME;
        set_context_error(p, error);
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    if (!DosOps::locate(*this, b, path, vol, resolved, entry, error, p.process)) {
        if (b.ok()) {
            set_context_error(p, error);
        }
        return false;
    }
    if (!entry.is_dir) {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_context_error(p, error);
        return false;
    }
    char canonical[kMaxPath];
    DosOps::fs_canonical(*this, vol, resolved, canonical);
    // The boot shell's directory lock never ends; a process's does, so it
    // is owned by that process.
    const u32 owner = p.index == 0 ? 0 : p.index + 1;
    u32 new_lock = 0;
    if (!DosOps::alloc_user_lock(*this, b, canonical, entry, SHARED_LOCK, new_lock, owner)) {
        error = b.r32(p.process + pr_Result2);
        return false;
    }
    const u32 old_lock = b.r32(p.process + pr_CurrentDir);
    b.w32(p.process + pr_CurrentDir, new_lock);
    if (old_lock != 0) {
        DosOps::free_user_lock(*this, old_lock);
    }
    if (p.cli != 0) {
        char full_name[kMaxName];
        format_volume_path(DosOps::volume_name(*this, vol), canonical, full_name,
                           sizeof full_name);
        put_bstr(b, p.set_name, full_name, 255);
        b.w32(p.cli + cli_SetName, p.set_name >> 2);
    }
    error = 0;
    return b.ok();
}

bool Dos::current_dir_lock(u32 lock, u32& old) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::CurrentDir)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kCurrentDir, base_, args_of<kCurrentDir>(lock));
        if (c.state != CallState::Refused) {
            old = c.d0;
            return c.state == CallState::Ran;
        }
    }
    Bus b(*m_);
    old = b.r32(cur().process + pr_CurrentDir);
    b.w32(cur().process + pr_CurrentDir, lock);
    return b.ok();
}

bool Dos::change_dir_through_patches(const char* path, u32& error, u32 process) {
    const u32 lock = lock_path(path);
    if (lock == 0) {
        error = last_error(exec_->this_task());
        return false;
    }
    GuestArgs args(*exec_);
    const u32 fib = args.buffer(fib_SIZEOF);
    const bool examined = fib != 0 && examine_lock(lock, fib);
    u32 type = 0;
    if (!examined || !m_->mem.read32(fib + fib_DirEntryType, type) ||
        static_cast<i32>(type) <= 0) {
        error = fib == 0     ? ERROR_NO_FREE_STORE
                : examined   ? ERROR_OBJECT_WRONG_TYPE
                             : last_error(exec_->this_task());
        unlock_path(lock);
        set_last_error(error);
        return false;
    }
    u32 old = 0;
    if (!current_dir_lock(lock, old)) {
        error = last_error(exec_->this_task());
        unlock_path(lock);
        return false;
    }
    unlock_path(old);
    // cli_SetName names the directory the process is in, which the
    // function has no word for.
    const i64 slot = DosOps::lock_slot(*this, lock);
    ProcContext& p = context_for(process);
    if (p.cli != 0 && slot >= 0) {
        Bus b(*m_);
        char full_name[kMaxName];
        if (format_volume_path(DosOps::volume_name(*this, lock_slots_[slot].entry.volume),
                               lock_slots_[slot].path, full_name, sizeof full_name)) {
            put_bstr(b, p.set_name, full_name, 255);
            b.w32(p.cli + cli_SetName, p.set_name >> 2);
        }
    }
    error = 0;
    return true;
}

bool Dos::current_dir_name(char* out, u32 size, u32 process) const {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::GetCurrentDirName)];
    if (m_ != nullptr && exec_ != nullptr && out != nullptr && size != 0 &&
        target_runs(process) && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 buffer = args.buffer(size);
        if (buffer == 0) {
            LogLine().text("dos: no memory to read a directory name for a patch").send();
            return false;
        }
        const CallResult c = exec_->call_patched(
            s, kGetCurrentDirName, base_, args_of<kGetCurrentDirName>(buffer, size));
        if (c.state != CallState::Refused) {
            const bool read = c.state == CallState::Ran && c.d0 != 0 &&
                              args.copy_out(buffer, out, size);
            // The patch need not have ended its string.
            out[read ? size - 1 : 0] = '\0';
            return read;
        }
    }
    return current_dir_name_body(out, size, process);
}

// body of: GetCurrentDirName current_dir_name
bool Dos::current_dir_name_body(char* out, u32 size, u32 process) const {
    if (m_ == nullptr || out == nullptr || size == 0) {
        return false;
    }
    Bus b(*m_);
    return DosOps::read_cli_bstr_host(b, context_for(process).process, cli_SetName, out, size);
}

bool Dos::prompt(char* out, u32 size, u32 process) const {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::GetPrompt)];
    if (m_ != nullptr && exec_ != nullptr && out != nullptr && size != 0 &&
        target_runs(process) && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 buffer = args.buffer(size);
        if (buffer == 0) {
            LogLine().text("dos: no memory to read a prompt for a patch").send();
            return false;
        }
        const CallResult c = exec_->call_patched(s, kGetPrompt, base_,
                                                 args_of<kGetPrompt>(buffer, size));
        if (c.state != CallState::Refused) {
            const bool read = c.state == CallState::Ran && c.d0 != 0 &&
                              args.copy_out(buffer, out, size);
            out[read ? size - 1 : 0] = '\0';
            return read;
        }
    }
    return prompt_body(out, size, process);
}

// body of: GetPrompt prompt
bool Dos::prompt_body(char* out, u32 size, u32 process) const {
    if (m_ == nullptr || out == nullptr || size == 0) {
        return false;
    }
    Bus b(*m_);
    return DosOps::read_cli_bstr_host(b, context_for(process).process, cli_Prompt, out, size);
}

void Dos::set_prompt(const char* text, u32 process) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::SetPrompt)];
    if (m_ != nullptr && exec_ != nullptr && text != nullptr && target_runs(process) &&
        context_for(process).cli != 0 && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.string(text);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand a prompt to a patch").send();
            return;
        }
        const CallResult c =
            exec_->call_patched(s, kSetPrompt, base_, args_of<kSetPrompt>(copy));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    set_prompt_body(text, process);
}

// body of: SetPrompt set_prompt
void Dos::set_prompt_body(const char* text, u32 process) {
    if (m_ == nullptr || text == nullptr) {
        return;
    }
    ProcContext& p = context_for(process);
    if (p.cli == 0) {
        return;
    }
    Bus b(*m_);
    put_bstr(b, p.prompt, text, 255);
    b.w32(p.cli + cli_Prompt, p.prompt >> 2);
}

u32 Dos::last_error(u32 process) const {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::IoErr)];
    if (m_ != nullptr && exec_ != nullptr && target_runs(process) && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kIoErr, base_, args_of<kIoErr>());
        if (c.state != CallState::Refused) {
            return c.d0;
        }
    }
    return last_error_body(process);
}

// body of: IoErr last_error
u32 Dos::last_error_body(u32 process) const {
    if (m_ == nullptr) {
        return 0;
    }
    Bus b(*m_);
    return b.r32(context_for(process).process + pr_Result2);
}

void Dos::set_last_error(u32 code) {
    if (m_ == nullptr) {
        return;
    }
    set_context_error(cur(), code);
}

Dos::SavedError Dos::save_error() const {
    SavedError saved{};
    if (m_ == nullptr) {
        return saved;
    }
    const ProcContext& p = procs_[cur_index()];
    if (p.process == 0) {
        return saved;
    }
    Bus b(*m_);
    saved.process = b.r32(p.process + pr_Result2);
    saved.cli = p.cli != 0 ? b.r32(p.cli + cli_Result2) : 0;
    return saved;
}

void Dos::restore_error(const SavedError& saved) {
    if (m_ == nullptr) {
        return;
    }
    const ProcContext& p = cur();
    if (p.process == 0) {
        return;
    }
    Bus b(*m_);
    b.w32(p.process + pr_Result2, saved.process);
    if (p.cli != 0) {
        b.w32(p.cli + cli_Result2, saved.cli);
    }
}

void Dos::set_io_err(u32 code) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::SetIoErr)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c =
            exec_->call_patched(s, kSetIoErr, base_, args_of<kSetIoErr>(code));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    set_io_err_body(code);
}

// body of: SetIoErr set_io_err
void Dos::set_io_err_body(u32 code) {
    if (m_ == nullptr) {
        return;
    }
    Bus b(*m_);
    DosOps::set_io_err(*this, b, code);
}

u32 Dos::last_return_code(u32 process) const {
    const ProcContext& p = context_for(process);
    if (m_ == nullptr || p.cli == 0) {
        return 0;
    }
    Bus b(*m_);
    return b.r32(p.cli + cli_ReturnCode);
}

void Dos::set_return_code(u32 code) {
    if (m_ == nullptr) {
        return;
    }
    ProcContext& p = cur();
    if (p.cli == 0) {
        return;
    }
    Bus b(*m_);
    b.w32(p.cli + cli_ReturnCode, code);
}

u32 Dos::fail_level(u32 process) const {
    const ProcContext& p = context_for(process);
    if (m_ == nullptr || p.cli == 0) {
        return kFailLevel;
    }
    Bus b(*m_);
    return b.r32(p.cli + cli_FailLevel);
}

void Dos::set_fail_level(u32 level) {
    if (m_ == nullptr) {
        return;
    }
    ProcContext& p = cur();
    if (p.cli == 0) {
        return;
    }
    Bus b(*m_);
    b.w32(p.cli + cli_FailLevel, level);
}

u32 Dos::fault(u32 code, char* out, u32 size) const {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Fault)];
    if (m_ != nullptr && exec_ != nullptr && out != nullptr && size != 0 &&
        exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 buffer = args.buffer(size);
        if (buffer == 0) {
            LogLine().text("dos: no memory to hand a fault to a patch").send();
            return 0;
        }
        const CallResult c = exec_->call_patched(
            s, kFault, base_, args_of<kFault>(code, 0, buffer, size));
        if (c.state != CallState::Refused) {
            if (c.state != CallState::Ran) {
                return 0;
            }
            const u32 n = c.d0 < size ? c.d0 : size - 1;
            if (!args.copy_out(buffer, out, n)) {
                LogLine().text("dos: a patch's fault text is not in guest memory").send();
                return 0;
            }
            out[n] = '\0';
            return n;
        }
    }
    return fault_body(code, out, size);
}

// body of: Fault fault
u32 Dos::fault_body(u32 code, char* out, u32 size) const {
    return copy_fault_message(code, out, size);
}

bool Dos::path_add(const char* dir, u32& error) {
    if (m_ == nullptr || dir == nullptr) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    if (length_of(dir) >= kMaxName) {
        error = ERROR_INVALID_COMPONENT_NAME;
        set_last_error(error);
        return false;
    }
    ProcContext& p = cur();
    if (p.path_count >= kMaxPathDirs) {
        error = ERROR_NO_FREE_STORE;
        set_last_error(error);
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    if (!DosOps::locate(*this, b, dir, vol, resolved, entry, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    if (!entry.is_dir) {
        error = ERROR_OBJECT_WRONG_TYPE;
        set_last_error(error);
        return false;
    }
    char canonical[kMaxPath];
    DosOps::fs_canonical(*this, vol, resolved, canonical);
    if (path_index_of(*this, p, vol, canonical) < p.path_count) {
        error = 0;
        return true;  // already in the path
    }
    u32 lock_bptr = 0;
    if (!DosOps::alloc_user_lock(*this, b, canonical, entry, SHARED_LOCK, lock_bptr, 0)) {
        error = b.r32(p.process + pr_Result2);
        return false;
    }
    constexpr u32 kPathNodeBytes = 8;
    const u32 node = exec_->alloc_mem(kPathNodeBytes, MEMF_PUBLIC | MEMF_CLEAR);
    if (node == 0) {
        DosOps::free_user_lock(*this, lock_bptr);
        error = ERROR_NO_FREE_STORE;
        set_last_error(error);
        return false;
    }
    b.w32(node, 0);
    b.w32(node + 4, lock_bptr);
    if (p.cli != 0) {
        if (p.path_count == 0) {
            b.w32(p.cli + cli_CommandDir, node >> 2);
        } else {
            b.w32(p.path_nodes[p.path_count - 1], node >> 2);
        }
    }
    if (!b.ok()) {
        exec_->free_mem(node, kPathNodeBytes);
        DosOps::free_user_lock(*this, lock_bptr);
        error = ERROR_INVALID_LOCK;
        return false;
    }
    p.path_locks[p.path_count] = lock_bptr;
    p.path_nodes[p.path_count] = node;
    ++p.path_count;
    error = 0;
    return true;
}

u32 Dos::path_index_of(const Dos& d, const ProcContext& p, u8 vol, const char* canonical) {
    for (u32 i = 0; i < p.path_count && i < kMaxPathDirs; ++i) {
        const i64 slot = DosOps::lock_slot(d, p.path_locks[i]);
        if (slot < 0 || d.lock_slots_[slot].entry.volume != vol) {
            continue;
        }
        const char* held = d.lock_slots_[slot].path;
        if (same_name(held, length_of(held), canonical)) {
            return i;
        }
    }
    return p.path_count;
}

bool Dos::path_remove(const char* dir, u32& error) {
    if (m_ == nullptr || dir == nullptr || length_of(dir) >= kMaxName) {
        error = ERROR_INVALID_COMPONENT_NAME;
        return false;
    }
    ProcContext& p = cur();
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    if (!DosOps::locate(*this, b, dir, vol, resolved, entry, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    char canonical[kMaxPath];
    DosOps::fs_canonical(*this, vol, resolved, canonical);
    const u32 index = path_index_of(*this, p, vol, canonical);
    if (index >= p.path_count) {
        error = ERROR_OBJECT_NOT_FOUND;
        set_last_error(error);
        return false;
    }
    constexpr u32 kPathNodeBytes = 8;
    DosOps::free_user_lock(*this, p.path_locks[index]);
    exec_->free_mem(p.path_nodes[index], kPathNodeBytes);
    for (u32 i = index; i + 1 < p.path_count; ++i) {
        p.path_locks[i] = p.path_locks[i + 1];
        p.path_nodes[i] = p.path_nodes[i + 1];
    }
    --p.path_count;
    p.path_locks[p.path_count] = 0;
    p.path_nodes[p.path_count] = 0;
    // Relink the guest list in order.
    if (p.cli != 0) {
        b.w32(p.cli + cli_CommandDir, p.path_count == 0 ? 0 : p.path_nodes[0] >> 2);
    }
    for (u32 i = 0; i < p.path_count; ++i) {
        b.w32(p.path_nodes[i], i + 1 < p.path_count ? p.path_nodes[i + 1] >> 2 : 0);
    }
    error = 0;
    return true;
}

void Dos::path_reset() {
    if (m_ == nullptr) {
        return;
    }
    ProcContext& p = cur();
    DosOps::free_paths(*this, p);
    if (p.cli != 0) {
        Bus b(*m_);
        b.w32(p.cli + cli_CommandDir, 0);
    }
}

bool Dos::path_name(u32 i, char* out, u32 size) const {
    const ProcContext& p = procs_[cur_index()];
    if (m_ == nullptr || out == nullptr || size == 0 || i >= p.path_count) {
        return false;
    }
    const i64 slot = DosOps::lock_slot(*this, p.path_locks[i]);
    if (slot < 0) {
        out[0] = '\0';
        return false;
    }
    return format_volume_path(DosOps::volume_name(*this, lock_slots_[slot].entry.volume),
                              lock_slots_[slot].path, out, size);
}

u32 Dos::resident_command(const char* args) {
    if (m_ == nullptr || args == nullptr) {
        return 20;
    }
    // The arguments split at blanks; a quoted one keeps its blanks. A
    // redirection, or the file after a lone one, is left out.
    char tokens[4][kMaxPath];
    u32 count = 0;
    bool remove = false;
    const char* p = args;
    while (*p != '\0') {
        while (*p == ' ' || *p == '\t' || *p == '\n') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        char token[kMaxPath];
        u32 t = 0;
        const bool quoted = *p == '"';
        if (quoted) {
            ++p;
        }
        while (*p != '\0' && (quoted ? *p != '"' : (*p != ' ' && *p != '\t' && *p != '\n'))) {
            if (t + 1 < sizeof token) {
                token[t++] = *p;
            }
            ++p;
        }
        if (quoted && *p == '"') {
            ++p;
        }
        token[t] = '\0';
        if (!quoted && (token[0] == '>' || token[0] == '<')) {
            if (t == 1 || (t == 2 && token[1] == token[0])) {
                while (*p == ' ' || *p == '\t') {
                    ++p;
                }
                while (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\n') {
                    ++p;
                }
            }
            continue;
        }
        if (!quoted && (same_name(token, t, "PURE") || same_name(token, t, "FORCE") ||
                        same_name(token, t, "SYSTEM") || same_name(token, t, "ADD") ||
                        same_name(token, t, "REPLACE"))) {
            continue;
        }
        if (!quoted && same_name(token, t, "REMOVE")) {
            remove = true;
            continue;
        }
        if (count < 4) {
            copy_cstr(tokens[count++], token, kMaxPath);
        }
    }
    if (count == 0) {
        return remove ? 20u : 0u;  // no arguments: nothing to list
    }
    if (remove) {
        ResidentEntry* e = residents_.find_if([&](const ResidentEntry& r) {
            return same_name(tokens[0], length_of(tokens[0]), r.name);
        });
        if (e == nullptr) {
            return 20;
        }
        residents_.remove(e);
        return 0;
    }
    const char* file = tokens[count - 1];
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    DirEntry entry{};
    u32 error = 0;
    if (!DosOps::locate(*this, b, file, vol, resolved, entry, error) || entry.is_dir) {
        return 20;
    }
    ResidentEntry made{};
    if (!format_volume_path(DosOps::volume_name(*this, vol), resolved, made.path,
                            sizeof made.path)) {
        return 20;
    }
    if (count >= 2) {
        copy_cstr(made.name, tokens[0], sizeof made.name);
    } else {
        // The file's own name, after the last slash or colon.
        const char* leaf = file;
        for (const char* c = file; *c != '\0'; ++c) {
            if (*c == '/' || *c == ':') {
                leaf = c + 1;
            }
        }
        copy_cstr(made.name, leaf, sizeof made.name);
    }
    if (made.name[0] == '\0') {
        return 20;
    }
    ResidentEntry* old = residents_.find_if([&](const ResidentEntry& r) {
        return same_name(made.name, length_of(made.name), r.name);
    });
    if (old != nullptr) {
        *old = made;
        return 0;
    }
    ResidentEntry* slot = residents_.add();
    if (slot == nullptr) {
        return 20;
    }
    *slot = made;
    return 0;
}

bool Dos::find_command(const char* word, char* out, u32 size, u32 process) {
    if (m_ == nullptr || word == nullptr || word[0] == '\0' || out == nullptr || size == 0) {
        return false;
    }
    const u32 word_len = length_of(word);
    if (word_len >= kMaxName) {
        return false;
    }
    bool has_sep = false;
    for (u32 i = 0; i < word_len; ++i) {
        if (word[i] == ':' || word[i] == '/') {
            has_sep = true;
            break;
        }
    }
    const ProcContext& p = context_for(process);
    Bus b(*m_);
    auto exists_file = [&](const char* candidate) -> bool {
        u8 vol = kVolDf0;
        char resolved[kMaxPath];
        DirEntry entry{};
        u32 error = 0;
        return DosOps::locate(*this, b, candidate, vol, resolved, entry, error, p.process) &&
               !entry.is_dir;
    };
    auto copy_out = [&](const char* candidate) -> bool {
        const u32 len = length_of(candidate);
        if (len + 1 > size) {
            return false;
        }
        copy_cstr(out, candidate, size);
        return true;
    };

    if (has_sep) {
        return exists_file(word) && copy_out(word);
    }

    // A resident command comes first, if the disk it is on is still there.
    for (const ResidentEntry& r : residents_) {
        if (same_name(word, word_len, r.name) && exists_file(r.path)) {
            return copy_out(r.path);
        }
    }

    if (exists_file(word)) {
        return copy_out(word);
    }

    char cand[kMaxName + 32];
    for (u32 i = 0; i < p.path_count && i < kMaxPathDirs; ++i) {
        const i64 lock = DosOps::lock_slot(*this, p.path_locks[i]);
        if (lock < 0) {
            continue;
        }
        char dir[kMaxName];
        const LockSlot& l = lock_slots_[lock];
        if (!format_volume_path(DosOps::volume_name(*this, l.entry.volume), l.path, dir,
                                sizeof dir)) {
            continue;
        }
        const u32 dir_len = length_of(dir);
        const bool need_slash = dir_len > 0 && dir[dir_len - 1] != ':' && dir[dir_len - 1] != '/';
        if (dir_len + (need_slash ? 1u : 0u) + word_len >= sizeof cand) {
            continue;
        }
        copy_cstr(cand, dir, sizeof cand);
        u32 pos = dir_len;
        if (need_slash) {
            cand[pos++] = '/';
        }
        copy_cstr(cand + pos, word, sizeof cand - pos);
        if (exists_file(cand)) {
            return copy_out(cand);
        }
    }

    if (2 + word_len < sizeof cand) {
        cand[0] = 'C';
        cand[1] = ':';
        copy_cstr(cand + 2, word, sizeof cand - 2);
        if (exists_file(cand)) {
            return copy_out(cand);
        }
    }
    return false;
}

void Dos::set_console(u8 console, ConsoleWrite write, ConsoleRead read, ConsoleReady ready,
                      void* ctx) {
    if (console >= kConsoleSlots) {
        return;
    }
    ConsoleBinding& c = consoles_[console];
    c.write = write;
    c.read = read;
    c.ready = ready;
    c.write_ctx = ctx;
    c.read_ctx = ctx;
}

void Dos::set_console_input(ConsoleRead read, ConsoleReady ready, void* ctx) {
    ConsoleBinding& c = consoles_[0];
    c.read = read;
    c.ready = ready;
    c.read_ctx = ctx;
}

bool Dos::read_console_line(char* out, u32 size) {
    if (out == nullptr || size == 0 || m_ == nullptr) {
        return false;
    }
    out[0] = '\0';
    const ConsoleBinding& c = consoles_[console_for_process(cur().process)];
    if (c.read == nullptr) {
        return false;
    }
    u8 raw[kMaxArgs + 2];
    u32 n = c.read(c.read_ctx, raw, kMaxArgs + 1);
    if (n == 0) {
        return false;
    }
    if (n > kMaxArgs + 1) {
        n = kMaxArgs + 1;
    }
    while (n > 0 && (raw[n - 1] == '\n' || raw[n - 1] == '\r')) {
        --n;
    }
    const u32 copy = n < size - 1 ? n : size - 1;
    for (u32 i = 0; i < copy; ++i) {
        out[i] = static_cast<char>(raw[i]);
    }
    out[copy] = '\0';
    return true;
}

u32 Dos::open_redirection(const char* name, bool output, bool append) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Open)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            return 0;
        }
        const u32 mode = !output ? MODE_OLDFILE : append ? MODE_READWRITE : MODE_NEWFILE;
        const CallResult c =
            exec_->call_patched(s, kOpen, base_, args_of<kOpen>(copy, mode));
        if (c.state != CallState::Refused) {
            if (append && c.d0 != 0) {
                const i64 slot = DosOps::handle_slot(*this, c.d0);
                if (slot >= 0 && files_[slot].stream == Stream::File) {
                    files_[slot].pos = DosOps::fs_size(*this, files_[slot].entry);
                }
            }
            return c.d0;
        }
    }
    return open_redirection_body(name, output, append);
}

// body of: Open open_redirection
u32 Dos::open_redirection_body(const char* name, bool output, bool append) {
    if (m_ == nullptr || exec_ == nullptr || name == nullptr) {
        return 0;
    }
    const u32 length = length_of(name);
    const u32 copy = exec_->alloc_mem(length + 1, MEMF_PUBLIC);
    if (copy == 0) {
        return 0;
    }
    Bus b(*m_);
    for (u32 i = 0; i <= length; ++i) {
        b.w8(copy + i, static_cast<u8>(name[i]));
    }
    CpuState& cpu = m_->cpu;
    const u32 d0 = cpu.d[0];
    const u32 d1 = cpu.d[1];
    const u32 d2 = cpu.d[2];
    cpu.d[1] = copy;
    cpu.d[2] = !output ? MODE_OLDFILE : append ? MODE_READWRITE : MODE_NEWFILE;
    DosOps::open(this, *m_);
    const u32 fh = cpu.d[0];
    cpu.d[0] = d0;
    cpu.d[1] = d1;
    cpu.d[2] = d2;
    exec_->free_mem(copy, length + 1);
    if (fh != 0 && append) {
        const i64 slot = DosOps::handle_slot(*this, fh);
        if (slot >= 0 && files_[slot].stream == Stream::File) {
            files_[slot].pos = DosOps::fs_size(*this, files_[slot].entry);
        }
    }
    return fh;
}

void Dos::close_redirection(u32 fh) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Close)];
    if (m_ != nullptr && exec_ != nullptr && fh != 0 && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(s, kClose, base_, args_of<kClose>(fh));
        if (c.state != CallState::Refused) {
            return;
        }
    }
    close_redirection_body(fh);
}

// body of: Close close_redirection
void Dos::close_redirection_body(u32 fh) {
    if (fh != 0) {
        DosOps::close_handle(*this, fh);
    }
}

bool Dos::write_handle(u32 fh, const u8* data, u32 bytes) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Write)];
    if (m_ != nullptr && exec_ != nullptr && (data != nullptr || bytes == 0) &&
        exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.bytes(data, bytes);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand data to a patch").send();
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kWrite, base_, args_of<kWrite>(fh, copy, bytes));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 == bytes;
        }
    }
    return write_handle_body(fh, data, bytes);
}

// body of: Write write_handle
bool Dos::write_handle_body(u32 fh, const u8* data, u32 bytes) {
    if (m_ == nullptr) {
        return false;
    }
    const i64 slot = DosOps::handle_slot(*this, fh);
    if (slot < 0) {
        return false;
    }
    Bus b(*m_);
    return DosOps::write_slot(*this, b, static_cast<u32>(slot), data, bytes);
}

bool Dos::read_handle(u32 fh, u8* buffer, u32 bytes, u32& got, u32& error) {
    got = 0;
    error = 0;
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Read)];
    if (m_ != nullptr && exec_ != nullptr && (buffer != nullptr || bytes == 0) &&
        exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.buffer(bytes);
        if (copy == 0) {
            LogLine().text("dos: no memory to read for a patch").send();
            error = ERROR_NO_FREE_STORE;
            return false;
        }
        const CallResult c =
            exec_->call_patched(s, kRead, base_, args_of<kRead>(fh, copy, bytes));
        if (c.state != CallState::Refused) {
            if (c.state != CallState::Ran || c.d0 == 0xFFFFFFFFu || c.d0 > bytes) {
                error = last_error(exec_->this_task());
                return false;
            }
            got = c.d0;
            if (buffer != nullptr && !args.copy_out(copy, buffer, got)) {
                LogLine().text("dos: a patch's bytes are not in guest memory").send();
                error = ERROR_NO_FREE_STORE;
                got = 0;
                return false;
            }
            return true;
        }
    }
    return read_handle_body(fh, buffer, bytes, got, error);
}

// body of: Read read_handle
bool Dos::read_handle_body(u32 fh, u8* buffer, u32 bytes, u32& got, u32& error) {
    got = 0;
    error = 0;
    if (m_ == nullptr || (buffer == nullptr && bytes != 0)) {
        error = ERROR_REQUIRED_ARG_MISSING;
        return false;
    }
    Bus b(*m_);
    u32 slot = 0;
    u32 n = 0;
    if (!DosOps::read_setup(*this, b, fh, bytes, slot, n, error)) {
        return false;
    }
    if (n == 0) {
        return true;
    }
    u32 count = 0;
    if (!DosOps::read_from_slot(*this, b, slot, buffer, n, count)) {
        error = b.ok() ? b.r32(cur().process + pr_Result2) : 0;
        return false;
    }
    got = count;
    return true;
}

bool Dos::seek_handle(u32 fh, i32 offset, u32 mode, u32& old_position, u32& error) {
    old_position = 0;
    error = 0;
    const FunctionSlot& s = slots_[slot_of(dos_lvo::Seek)];
    if (m_ != nullptr && exec_ != nullptr && exec_->patched(s)) {
        const CallResult c = exec_->call_patched(
            s, kSeek, base_, args_of<kSeek>(fh, static_cast<u32>(offset), mode));
        if (c.state != CallState::Refused) {
            if (c.state != CallState::Ran || c.d0 == 0xFFFFFFFFu) {
                error = last_error(exec_->this_task());
                return false;
            }
            old_position = c.d0;
            return true;
        }
    }
    return seek_handle_body(fh, offset, mode, old_position, error);
}

// body of: Seek seek_handle
bool Dos::seek_handle_body(u32 fh, i32 offset, u32 mode, u32& old_position, u32& error) {
    old_position = 0;
    error = 0;
    if (m_ == nullptr) {
        error = ERROR_INVALID_LOCK;
        return false;
    }
    Bus b(*m_);
    return DosOps::seek_setup(*this, b, fh, offset, mode, old_position, error);
}

bool Dos::handle_size(u32 fh, u32& size, u32& error) {
    size = 0;
    error = 0;
    if (m_ == nullptr) {
        error = ERROR_INVALID_LOCK;
        return false;
    }
    const i64 slot = DosOps::handle_slot(*this, fh);
    if (slot < 0) {
        error = ERROR_INVALID_LOCK;
    } else if (files_[slot].stream == Stream::Console || files_[slot].stream == Stream::Con) {
        error = ERROR_ACTION_NOT_KNOWN;
    } else {
        size = DosOps::fs_size(*this, files_[slot].entry);
        return true;
    }
    Bus b(*m_);
    DosOps::set_io_err(*this, b, error);
    return false;
}

void Dos::set_file_closed(FileClosed hook, void* ctx) {
    file_closed_ = hook;
    file_closed_ctx_ = ctx;
}

void Dos::set_clock(u64 (*now_ticks)()) {
    now_ticks_ = now_ticks;
    if (now_ticks_ == nullptr || m_ == nullptr) {
        return;
    }
    ram_.stamp_zero_dates();
    if (ram_volume_node_ != 0) {
        Bus b(*m_);
        if (b.r32(ram_volume_node_ + dol_VolumeDate + ds_Days) == 0 &&
            b.r32(ram_volume_node_ + dol_VolumeDate + ds_Minute) == 0 &&
            b.r32(ram_volume_node_ + dol_VolumeDate + ds_Tick) == 0) {
            const RamFs::Date& d = ram_.node(0).date;
            b.w32(ram_volume_node_ + dol_VolumeDate + ds_Days, d.days);
            b.w32(ram_volume_node_ + dol_VolumeDate + ds_Minute, d.minute);
            b.w32(ram_volume_node_ + dol_VolumeDate + ds_Tick, d.tick);
        }
    }
}

bool Dos::set_var(const char* name, const char* value, u32 flags) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::SetVar)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 name_copy = args.string(name);
        const u32 size = value != nullptr ? length_of(value) : 0;
        const u32 value_copy = value != nullptr ? args.bytes(value, size) : 0;
        if (name_copy == 0 || (value != nullptr && value_copy == 0)) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            return false;
        }
        const CallResult c = exec_->call_patched(
            s, kSetVar, base_, args_of<kSetVar>(name_copy, value_copy, size, flags));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    return set_var_body(name, value, flags);
}

// body of: SetVar set_var
bool Dos::set_var_body(const char* name, const char* value, u32 flags) {
    if (m_ == nullptr) {
        return false;
    }
    if (name == nullptr) {
        set_last_error(ERROR_REQUIRED_ARG_MISSING);
        return false;
    }
    if (length_of(name) >= kMaxName) {
        set_last_error(ERROR_INVALID_COMPONENT_NAME);
        return false;
    }
    Bus b(*m_);
    const u8* data = reinterpret_cast<const u8*>(value);
    const u32 size = value != nullptr ? length_of(value) : 0;
    return DosOps::set_var_impl(*this, b, name, data, size, value != nullptr, flags);
}

i32 Dos::get_var(const char* name, char* out, u32 size, u32 flags) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::GetVar)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && out != nullptr && size != 0 &&
        (size & 0x80000000) == 0 && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 name_copy = args.string(name);
        const u32 buffer = args.buffer(size);
        if (name_copy == 0 || buffer == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            return -1;
        }
        const CallResult c = exec_->call_patched(
            s, kGetVar, base_, args_of<kGetVar>(name_copy, buffer, size, flags));
        if (c.state != CallState::Refused) {
            if (c.state != CallState::Ran || c.d0 == 0xFFFFFFFFu) {
                return -1;
            }
            // Only a binary variable asked for without a NUL fills the
            // whole buffer.
            const bool ended = (flags & GVF_DONT_NULL_TERM) == 0;
            const u32 room = ended ? size - 1 : size;
            const u32 n = c.d0 < room ? c.d0 : room;
            if (!args.copy_out(buffer, out, n)) {
                LogLine().text("dos: a patch's variable is not in guest memory").send();
                return -1;
            }
            if (n < size) {
                out[n] = '\0';
            }
            return static_cast<i32>(n);
        }
    }
    return get_var_body(name, out, size, flags);
}

// body of: GetVar get_var
i32 Dos::get_var_body(const char* name, char* out, u32 size, u32 flags) {
    if (m_ == nullptr) {
        return -1;
    }
    if (name == nullptr) {
        set_last_error(ERROR_REQUIRED_ARG_MISSING);
        return -1;
    }
    if (length_of(name) >= kMaxName) {
        set_last_error(ERROR_INVALID_COMPONENT_NAME);
        return -1;
    }
    Bus b(*m_);
    return DosOps::get_var_impl(*this, b, name,
                                DosOps::VarOut{nullptr, 0, reinterpret_cast<u8*>(out)}, size,
                                flags);
}

bool Dos::delete_var(const char* name, u32 flags) {
    const FunctionSlot& s = slots_[slot_of(dos_lvo::DeleteVar)];
    if (m_ != nullptr && exec_ != nullptr && name != nullptr && exec_->patched(s)) {
        GuestArgs args(*exec_);
        const u32 copy = args.string(name);
        if (copy == 0) {
            LogLine().text("dos: no memory to hand ").text(name).text(" to a patch").send();
            return false;
        }
        const CallResult c = exec_->call_patched(
            s, kDeleteVar, base_, args_of<kDeleteVar>(copy, flags));
        if (c.state != CallState::Refused) {
            return c.state == CallState::Ran && c.d0 != 0;
        }
    }
    return delete_var_body(name, flags);
}

// body of: DeleteVar delete_var
bool Dos::delete_var_body(const char* name, u32 flags) {
    if (m_ == nullptr) {
        return false;
    }
    if (name == nullptr) {
        set_last_error(ERROR_REQUIRED_ARG_MISSING);
        return false;
    }
    if (length_of(name) >= kMaxName) {
        set_last_error(ERROR_INVALID_COMPONENT_NAME);
        return false;
    }
    Bus b(*m_);
    return DosOps::delete_var_impl(*this, b, name, flags);
}

void Dos::list_local_vars(u32 type,
                          void (*visit)(void* ctx, const char* name, const char* value),
                          void* ctx, u32 process) const {
    const ProcContext& p = context_for(process);
    if (m_ == nullptr || visit == nullptr || p.process == 0) {
        return;
    }
    Bus b(*m_);
    u32 node = b.r32(p.process + pr_LocalVars + LH_HEAD);
    for (u32 n = 0; n < kMaxVars; ++n) {
        const u32 succ = b.r32(node + LN_SUCC);
        if (!b.ok() || succ == 0) {
            return;
        }
        if (b.r8(node + LN_TYPE) == (type & 0xFF)) {
            char name[kMaxName];
            if (b.string(b.r32(node + LN_NAME), name, kMaxName)) {
                const u32 value = b.r32(node + lv_Value);
                const u32 length = b.r32(node + lv_Len);
                char val[kMaxArgs + 1];
                u32 out_len = 0;
                for (; out_len < length && out_len < kMaxArgs; ++out_len) {
                    const u32 c = b.r8(value + out_len);
                    if (!b.ok() || c == '\n') {
                        break;
                    }
                    val[out_len] = static_cast<char>(c);
                }
                if (!b.ok()) {
                    return;
                }
                val[out_len] = '\0';
                visit(ctx, name, val);
            } else if (!b.ok()) {
                return;
            }
        }
        node = succ;
    }
}

bool Dos::list_env_vars(void (*visit)(void* ctx, const char* name), void* ctx) {
    if (m_ == nullptr || visit == nullptr) {
        return false;
    }
    Bus b(*m_);
    u8 vol = kVolDf0;
    char resolved[kMaxPath];
    u32 error = 0;
    if (!DosOps::resolve(*this, b, "ENV:", vol, resolved, error)) {
        if (b.ok()) {
            set_last_error(error);
        }
        return false;
    }
    struct EnvVisit {
        void (*visit)(void* ctx, const char* name);
        void* ctx;
    } ev{visit, ctx};
    const u32 err = DosOps::fs_list(
        *this, vol, resolved,
        [](void* p, const DirEntry& e) {
            const EnvVisit& w = *static_cast<const EnvVisit*>(p);
            w.visit(w.ctx, e.name);
        },
        &ev);
    if (err != 0) {
        set_last_error(err);
        return false;
    }
    return b.ok();
}

}
