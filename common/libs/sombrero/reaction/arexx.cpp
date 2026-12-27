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

#include "arexx.hpp"

#include "../../dos/dos_lvo.hpp"
#include "../../dos/dos_ndk.hpp"
#include "../../exec/exec_lvo.hpp"
#include "library_use.hpp"

#include <algorithm>
#include <iterator>

namespace hombre::reaction {

using namespace ndk;
using native::Bus;

namespace {

constexpr const char* kRexx = "rexxsyslib.library";
constexpr const char* kDos = "dos.library";
constexpr const char* kRexxPort = "REXX";
constexpr const char* kExtension = "rexx";

// rexxsyslib.library
constexpr u32 kCreateArgstring = 126;
constexpr u32 kDeleteArgstring = 132;
constexpr u32 kCreateRexxMsg = 144;
constexpr u32 kDeleteRexxMsg = 150;
constexpr u32 kIsRexxMsg = 168;
constexpr u32 kSetRexxVarFromMsg = 498;
constexpr u32 kVariableVersion = 45;
constexpr u32 kMostArgstring = 0xFFFF;

constexpr u32 RC_ERROR = 10;
constexpr u32 RC_FATAL = 20;
constexpr u32 ERR10_001 = 1;   // program not found
constexpr u32 ERR10_003 = 3;   // no memory available
constexpr u32 ERR10_009 = 9;   // symbol or string too long
constexpr u32 ERR10_010 = 10;  // invalid message packet
constexpr u32 ERR10_013 = 13;  // host environment not found
constexpr u32 ERR10_014 = 14;  // required library not found

constexpr u32 kDosRdArgs = 2;    // DOS_RDARGS
constexpr u32 kNoPrompt = 4;     // RDAF_NOPROMPT

u8 upper(u8 c) {
    return (c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)
               ? static_cast<u8>(c - 0x20)
               : c;
}

bool blank(u8 c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

u32 past_blanks(const Chars& line, u32 at) {
    while (at < line.size() && blank(line[at])) {
        ++at;
    }
    return at;
}

u32 past_word(const Chars& line, u32 at) {
    while (at < line.size() && !blank(line[at])) {
        ++at;
    }
    return at;
}

bool make_upper(Chars& chars) {
    Chars made;
    u8* out = nullptr;
    if (!made.start(chars.size(), out)) {
        return false;
    }
    std::transform(chars.data(), chars.data() + chars.size(), out, upper);
    chars = std::move(made);
    return true;
}

// The number's decimal digits; returns how many.
u32 digits_of(u32 number, u8 (&out)[10]) {
    u8 backwards[10];
    u32 count = 0;
    do {
        backwards[count++] = static_cast<u8>('0' + number % 10);
        number /= 10;
    } while (number != 0);
    std::reverse_copy(backwards, backwards + count, out);
    return count;
}

// The slot of the port called name if that is host, a dot and a number from
// 1 on; 0 for any other name.
u32 slot_of(Bus& b, u32 name, const Chars& host) {
    for (u32 i = 0; i < host.size(); ++i) {
        if (b.r8(name + i) != host[i] || !b.ok()) {
            return 0;
        }
    }
    u32 at = name + host.size();
    if (b.r8(at++) != '.') {
        return 0;
    }
    u32 slot = 0;
    for (u32 c = b.r8(at); c != 0; c = b.r8(++at)) {
        if (c < '0' || c > '9' || slot > 0x0FFFFFFF || (c == '0' && slot == 0) || !b.ok()) {
            return 0;
        }
        slot = slot * 10 + (c - '0');
    }
    return slot;
}

u32 exec_call(Exec& exec, u32 lvo, const LibraryCall& args) {
    u32 d0 = 0;
    return exec.call_library(exec.exec_base(), lvo, args, d0) ? d0 : 0;
}

}

bool ARexx::init(const Host& host) {
    static constexpr ClassDef kClasses[] = {{kLeaf, "rootclass", 0, dispatch}};
    static constexpr NativeVector kFunctions[] = {{get_class_vector, "AREXX_GetClass"}};
    records_.clear();
    sent_.clear();
    return offer(host, kLeaf, "", kClasses, std::size(kClasses), kFunctions,
                 std::size(kFunctions));
}

void ARexx::get_class_vector(void* ctx, m68k::Machine& m) {
    native::set_result(m, owner<ARexx>(ctx).get_class_body());
}

u32 ARexx::AREXX_GetClass() {
    static constexpr FunctionDef kDef{kGetClassLvo, "AREXX_GetClass", get_class_vector, 0,
                                      {},           false,            0,                true};
    u32 result = 0;
    return patched(kDef, {}, result) ? result : get_class_body();
}

u32 ARexx::dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    ARexx& self = owner<ARexx>(ctx);
    Bus b(*self.machine_);
    const u32 method = b.r32(msg);
    if (!b.ok()) {
        return 0;
    }
    if (method == OM_NEW) {
        return self.make(b, cl, object, msg);
    }
    const Record* r = self.records_.find(object);
    if (r == nullptr) {
        return self.boopsi().call_super(cl, object, msg);
    }
    switch (method) {
    case OM_SET:
    case OM_UPDATE:
        self.set(object, b.r32(msg + 4));
        return self.boopsi().call_super(cl, object, msg);
    case OM_GET: {
        u32 value = 0;
        switch (b.r32(msg + 4)) {
        case AREXX_HostName:
            value = r->name;
            break;
        case AREXX_SigMask:
            value = 1u << (b.r8(r->port + mp_SigBit) & 31);
            break;
        case AREXX_ReplyHook:
            value = r->hook;
            break;
        case AREXX_MsgPort:
            value = r->port;
            break;
        default:
            return self.boopsi().call_super(cl, object, msg);
        }
        b.w32(b.r32(msg + 8), value);
        return b.ok() ? 1 : 0;
    }
    case OM_DISPOSE:
        self.dispose(object);
        return self.boopsi().call_super(cl, object, msg);
    case AM_HANDLEEVENT:
        self.handle(object);
        return 0;
    case AM_EXECUTE:
        self.execute(object, msg);
        return 0;
    case AM_FLUSH:
        self.flush(object);
        return 0;
    default:
        return self.boopsi().call_super(cl, object, msg);
    }
}

// --- the object --------------------------------------------------------------

u32 ARexx::make(Bus& b, u32 cl, u32 object, u32 msg) {
    const u32 list = b.r32(msg + 4);
    const u32 error_at = tags::data(b, AREXX_ErrorCode, list, 0);
    const bool slot = tags::data(b, AREXX_NoSlot, list, 0) == 0;
    const u32 host_at = tags::data(b, AREXX_HostName, list, 0);
    const u32 extension_at = tags::data(b, AREXX_DefExtension, list, 0);
    Chars host;
    Chars extension;
    const bool read = read_text(b, host_at, host) && read_text(b, extension_at, extension) &&
                      make_upper(host);
    const u32 made = read ? boopsi().call_super(cl, object, msg) : 0;
    u32 error = RXERR_OUT_OF_MEMORY;
    const bool kept = made != 0 && records_.add(made) != nullptr;
    if (kept) {
        error = host.empty() ? RXERR_NO_PORT_NAME : open(made, host, slot);
        if (error == 0) {
            const u32 text = extension_at != 0
                                 ? put_text(*exec_, extension)
                                 : put_text(*exec_, reinterpret_cast<const u8*>(kExtension),
                                            __builtin_strlen(kExtension));
            if (Record* r = records_.find(made); r != nullptr) {
                r->extension = text;
            } else {
                exec_->free_vec(text);
            }
            error = text != 0 ? 0 : RXERR_OUT_OF_MEMORY;
        }
    }
    // A program that replaced AllocMem may have disposed of the object.
    const bool gone = kept && records_.find(made) == nullptr;
    if (error == 0 && !gone) {
        set(made, list);
        return made;
    }
    if (made != 0 && !gone) {
        const u32 dispose[] = {OM_DISPOSE};
        boopsi().send(cl, made, dispose, 1);
    }
    if (error_at != 0) {
        b.w32(error_at, error != 0 ? error : RXERR_OUT_OF_MEMORY);
    }
    return 0;
}

// The host's name with the first slot that is free.
bool ARexx::slotted(Bus& b, const Chars& host, Chars& name) {
    NothrowArray<u32> taken;
    ListLoop loop;
    for (u32 node = b.r32(exec_->exec_base() + PortList); node != 0 && !loop.met(node);
         node = b.r32(node)) {
        const u32 next = b.r32(node);
        const u32 port_name = b.r32(node + LN_NAME);
        if (next == 0 || !b.ok()) {
            break;
        }
        const u32 slot = port_name != 0 ? slot_of(b, port_name, host) : 0;
        if (slot != 0 && !taken.push_back(slot)) {
            return false;
        }
    }
    std::sort(taken.begin(), taken.end());
    u32 slot = 1;
    for (const u32 one : taken) {
        slot += one == slot ? 1 : 0;
    }
    u8 digits[10];
    const u32 count = digits_of(slot, digits);
    u8* to = nullptr;
    Chars fresh;
    if (!fresh.start(host.size() + 1 + count, to)) {
        return false;
    }
    to = std::copy_n(host.data(), host.size(), to);
    *to++ = '.';
    std::copy_n(digits, count, to);
    name = std::move(fresh);
    return true;
}

u32 ARexx::open(u32 object, const Chars& host, bool slot) {
    Bus b(*machine_);
    const u32 port = exec_->create_port();
    // No other port of the name comes between the look and the port.
    const ForbidScope alone(*exec_);
    Chars full = host;
    const u32 name = slot && !slotted(b, host, full) ? 0 : put_text(*exec_, full);
    Record* r = records_.find(object);
    const bool taken =
        name != 0 && exec_call(*exec_, exec_lvo::FindPort, {.a = {0, name}}) != 0;
    if (r = records_.find(object);
        r == nullptr || port == 0 || name == 0 || taken || !b.ok()) {
        exec_->delete_port(port);
        exec_->free_vec(name);
        return taken ? RXERR_PORT_ALREADY_EXISTS : RXERR_OUT_OF_MEMORY;
    }
    r->port = port;
    r->name = name;
    b.w32(port + LN_NAME, name);
    b.w8(port + LN_PRI, 0);
    exec_call(*exec_, exec_lvo::AddPort, {.a = {0, port}});
    return b.ok() ? 0 : RXERR_OUT_OF_MEMORY;
}

void ARexx::set(u32 object, u32 list) {
    Bus b(*machine_);
    for (Tags t(b, list); t.next();) {
        Record* r = records_.find(object);
        if (r == nullptr) {
            return;
        }
        if (t.tag == AREXX_Commands) {
            r->commands = t.data;
        } else if (t.tag == AREXX_ReplyHook) {
            r->hook = t.data;
        }
    }
}

void ARexx::dispose(u32 object) {
    const Record* const found = records_.find(object);
    const u32 port = found != nullptr ? found->port : 0;
    if (port != 0) {
        exec_call(*exec_, exec_lvo::RemPort, {.a = {0, port}});
        flush(object);
    }
    bool back = true;
    for (const Record* r = records_.find(object); r != nullptr && r->away != 0 && back;
         r = records_.find(object)) {
        u32 message = 0;
        back = exec_->call_library(exec_->exec_base(), exec_lvo::WaitPort, {.a = {port}}, message);
        flush(object);
    }
    const Record* r = records_.find(object);
    if (r == nullptr) {
        return;
    }
    const Record was = *r;
    records_.remove(object);
    if (!back) {
        // The task has ended: a message that still comes back finds the
        // port, and nobody to signal.
        Bus b(*machine_);
        b.w8(port + mp_Flags, PA_IGNORE);
        return;
    }
    exec_->delete_port(port);
    for (const u32 text : {was.name, was.extension, was.result}) {
        exec_->free_vec(text);
    }
}

// --- what comes to the port --------------------------------------------------

void ARexx::handle(u32 object) {
    Bus b(*machine_);
    for (const Record* r = records_.find(object); r != nullptr; r = records_.find(object)) {
        const u32 message = exec_->get_message(r->port);
        if (message == 0 || native::run_ended(*machine_)) {
            return;
        }
        if (b.r8(message + LN_TYPE) == NT_REPLYMSG) {
            returned(object, message, true);
        } else {
            asked(object, message);
        }
    }
}

void ARexx::flush(u32 object) {
    Bus b(*machine_);
    for (const Record* r = records_.find(object); r != nullptr; r = records_.find(object)) {
        const u32 message = exec_->get_message(r->port);
        if (message == 0) {
            return;
        }
        if (b.r8(message + LN_TYPE) == NT_REPLYMSG) {
            returned(object, message, false);
        } else {
            refuse(message, RC_FATAL, ERR10_013);
        }
    }
}

// Answers a message that is not to be, or could not be, carried out. One
// that is no message of ARexx's is only given back.
void ARexx::refuse(u32 message, u32 rc, u32 rc2) {
    const LibraryUse rexx(*exec_, kRexx);
    if (rexx.call(kIsRexxMsg, {.a = {message}}) != 0) {
        Bus b(*machine_);
        b.w32(message + rm_Result1, rc);
        b.w32(message + rm_Result2, rc2);
    }
    exec_->reply_message(message);
}

void ARexx::close_io(u32 io) {
    if (io != 0) {
        LibraryUse(*exec_, kDos).call(dos_lvo::Close, {.d = {0, io}});
    }
}

void ARexx::returned(u32 object, u32 message, bool tell) {
    const Sent* found = sent_.find(message);
    const Sent sent = found != nullptr ? *found : Sent{};
    Record* r = records_.find(object);
    const u32 hook = r != nullptr ? r->hook : 0;
    if (found != nullptr) {
        sent_.remove(message);
        if (r != nullptr && r->away != 0) {
            --r->away;
        }
    }
    if (tell && hook != 0) {
        call_hook(boopsi(), hook, object, message);
    }
    if (found == nullptr) {
        return;  // the program sent it itself
    }
    Bus b(*machine_);
    const u32 rc = b.r32(message + rm_Result1);
    const u32 rc2 = b.r32(message + rm_Result2);
    const bool has_result = rc == 0 && rc2 != 0 && (b.r32(message + rm_Action) & RXFF_RESULT) != 0;
    const auto rexx = [&](u32 lvo, u32 argument) {
        u32 unused = 0;
        exec_->call_library(sent.library, lvo, {.a = {argument}}, unused);
    };
    if (sent.asked != 0) {
        // The result string is the asker's from here on.
        b.w32(sent.asked + rm_Result1, rc);
        b.w32(sent.asked + rm_Result2, rc2);
        exec_->reply_message(sent.asked);
    } else if (has_result) {
        rexx(kDeleteArgstring, rc2);
    }
    if (const u32 line = b.r32(message + rm_Args); line != 0 && b.ok()) {
        rexx(kDeleteArgstring, line);
    }
    rexx(kDeleteRexxMsg, message);
    exec_->close_library(sent.library);
    close_io(sent.io);
}

void ARexx::asked(u32 object, u32 message) {
    const LibraryUse rexx(*exec_, kRexx);
    if (rexx.call(kIsRexxMsg, {.a = {message}}) == 0) {
        exec_->reply_message(message);
        return;
    }
    Bus b(*machine_);
    const u32 action = b.r32(message + rm_Action);
    Chars line;
    if ((action & RXCODEMASK) != RXCOMM || b.r32(message + rm_Args) == 0) {
        refuse(message, RC_ERROR, ERR10_010);
        return;
    }
    if (!read_text(b, b.r32(message + rm_Args), line)) {
        refuse(message, RC_ERROR, ERR10_003);
        return;
    }
    Outcome out;
    if (!run(object, line, message, out)) {
        const u32 error = send(object, line, 0, 0, message, action & RXFF_RESULT);
        if (error != 0) {
            refuse(message, RC_ERROR, error == ERR10_013 ? ERR10_001 : error);
        }
        return;
    }
    u32 second = out.rc != 0 ? out.rc2 : 0;
    if (out.rc == 0 && out.has_result && (action & RXFF_RESULT) != 0) {
        const GuestText text(*exec_, out.result);
        second = text.at() == 0 ? 0
                                : rexx.call(kCreateArgstring, {.d = {out.result.size()},
                                                               .a = {text.at()}});
    }
    if (out.rc != 0 && rexx.version() >= kVariableVersion) {
        u8 digits[10];
        const u32 length = digits_of(out.rc2, digits);
        const GuestText name(*exec_, "RC2");
        const GuestText value(*exec_, digits, length);
        if (name.at() != 0 && value.at() != 0) {
            rexx.call(kSetRexxVarFromMsg, {.a = {name.at(), value.at(), message}});
        }
    }
    b.w32(message + rm_Result1, out.rc);
    b.w32(message + rm_Result2, second);
    exec_->reply_message(message);
}

// --- commands ----------------------------------------------------------------

// The table's entry for the word, 0 without one.
u32 ARexx::find_command(Bus& b, u32 table, const u8* word, u32 length) {
    for (u32 at = table; at != 0 && length != 0; at += ARexxCmd_SIZEOF) {
        const u32 name = b.r32(at + ac_Name);
        if (name == 0 || b.r32(at + ac_Func) == 0 || !b.ok()) {
            break;
        }
        u32 same = 0;
        while (same < length &&
               upper(static_cast<u8>(b.r8(name + same))) == upper(word[same]) && b.ok()) {
            ++same;
        }
        if (same == length && b.r8(name + length) == 0 && b.ok()) {
            return at;
        }
    }
    return 0;
}

bool ARexx::run(u32 object, const Chars& line, u32 message, Outcome& out) {
    Bus b(*machine_);
    const u32 first = past_blanks(line, 0);
    const u32 end = past_word(line, first);
    const Record* r = records_.find(object);
    const u32 command =
        r != nullptr ? find_command(b, r->commands, line.data() + first, end - first) : 0;
    if (command == 0) {
        return false;
    }
    const LibraryUse dos(*exec_, kDos);
    const u32 pattern = b.r32(command + ac_ArgTemplate);
    u32 reader = 0;
    u32 array = 0;
    u32 text = 0;
    bool fits = true;
    if (pattern != 0) {
        u32 items = 1;
        for (u32 at = pattern; items < kMostText && b.r8(at) != 0 && b.ok(); ++at) {
            items += b.r8(at) == ',' ? 1 : 0;
        }
        const u32 from = past_blanks(line, end);
        Chars rest;
        u8* to = nullptr;
        if (rest.start(line.size() - from + 1, to)) {
            *std::copy(line.data() + from, line.data() + line.size(), to) = '\n';
            text = put_text(*exec_, rest);
        }
        array = exec_->alloc_vec(items * 4, MEMF_PUBLIC | MEMF_CLEAR);
        reader = text != 0 && array != 0
                     ? dos.call(dos_lvo::AllocDosObject, {.d = {0, kDosRdArgs, 0}})
                     : 0;
        out.rc2 = ERROR_NO_FREE_STORE;
        if (fits = reader != 0; fits) {
            b.w32(reader + RDA_Source + CS_Buffer, text);
            b.w32(reader + RDA_Source + CS_Length, rest.size());
            b.w32(reader + RDA_Source + CS_CurChr, 0);
            b.w32(reader + RDA_Flags, kNoPrompt);
            fits = dos.call(dos_lvo::ReadArgs, {.d = {0, pattern, array, reader}}) != 0;
            out.rc2 = fits ? 0 : dos.call(dos_lvo::IoErr, {});
        }
        out.rc = fits ? 0 : RC_ERROR;
    }
    if (fits) {
        // A command may run the same one again.
        const u32 outer = b.r32(command + ac_ArgList);
        b.w32(command + ac_ArgList, array);
        for (const u32 field : {ac_RC, ac_RC2, ac_Result}) {
            b.w32(command + field, 0);
        }
        // The function runs as a library's would, from a base that puts its
        // vector where the function is.
        u32 unused = 0;
        const u32 function = b.r32(command + ac_Func);
        const bool ran = exec_->call_library(function + LIB_VECTSIZE, LIB_VECTSIZE,
                                             {.a = {command, message}}, unused, true);
        out.rc = ran ? b.r32(command + ac_RC) : RC_FATAL;
        out.rc2 = b.r32(command + ac_RC2);
        const u32 result = b.r32(command + ac_Result);
        out.has_result = ran && out.rc == 0 && result != 0 && read_text(b, result, out.result);
        b.w32(command + ac_ArgList, outer);
        if (array != 0) {
            dos.call(dos_lvo::FreeArgs, {.d = {0, reader}});
        }
    }
    if (reader != 0) {
        dos.call(dos_lvo::FreeDosObject, {.d = {0, kDosRdArgs, reader}});
    }
    exec_->free_vec(array);
    exec_->free_vec(text);
    return true;
}

void ARexx::execute(u32 object, u32 msg) {
    Bus b(*machine_);
    const u32 port_name = b.r32(msg + ape_PortName);
    const u32 rc_at = b.r32(msg + ape_RC);
    const u32 rc2_at = b.r32(msg + ape_RC2);
    const u32 result_at = b.r32(msg + ape_Result);
    const u32 io = b.r32(msg + ape_IO);
    Chars line;
    Chars to;
    Chars own;
    Outcome out;
    u32 result = 0;
    const Record* const found = records_.find(object);
    if (found == nullptr || !read_text(b, b.r32(msg + ape_CommandString), line) ||
        !read_text(b, port_name, to) || !read_text(b, found->name, own)) {
        out.rc = RC_ERROR;
        out.rc2 = ERR10_003;
        close_io(io);
    } else if ((to.empty() || to == own) && run(object, line, 0, out)) {
        result = out.has_result ? put_text(*exec_, out.result) : 0;
        Record* r = records_.find(object);
        if (r != nullptr) {
            exec_->free_vec(std::exchange(r->result, result));
        } else {
            exec_->free_vec(std::exchange(result, 0));
        }
        close_io(io);
    } else {
        out.rc2 = send(object, line, to.empty() || to == own ? 0 : port_name, io, 0, 0);
        out.rc = out.rc2 != 0 ? RC_ERROR : 0;
        if (out.rc != 0) {
            close_io(io);
        }
    }
    const std::pair<u32, u32> answers[] = {
        {rc_at, out.rc}, {rc2_at, out.rc != 0 ? out.rc2 : 0}, {result_at, result}};
    for (const auto& [at, value] : answers) {
        if (at != 0) {
            Bus(*machine_).w32(at, value);
        }
    }
}

u32 ARexx::send(u32 object, const Chars& line, u32 port_name, u32 io, u32 asked, u32 flags) {
    LibraryUse rexx(*exec_, kRexx);
    if (!rexx) {
        return ERR10_014;
    }
    const Record* r = records_.find(object);
    if (r == nullptr || line.size() > kMostArgstring) {
        return r == nullptr ? ERR10_013 : ERR10_009;
    }
    const u32 name = r->name;
    const u32 message = rexx.call(kCreateRexxMsg, {.d = {name}, .a = {r->port, r->extension}});
    const GuestText text(*exec_, line);
    const GuestText server(*exec_, kRexxPort);
    const u32 argument =
        message != 0 && text.at() != 0
            ? rexx.call(kCreateArgstring, {.d = {line.size()}, .a = {text.at()}})
            : 0;
    port_name = port_name != 0 ? port_name : server.at();
    u32 error = ERR10_003;
    if (argument != 0 && port_name != 0 && sent_.add(message) != nullptr) {
        Bus b(*machine_);
        b.w32(message + rm_Args, argument);
        b.w32(message + rm_Action, RXCOMM | flags);
        const u32 in = asked != 0 ? b.r32(asked + rm_Stdin) : io;
        const u32 out = asked != 0 ? b.r32(asked + rm_Stdout) : io;
        b.w32(message + rm_Stdin, in);
        b.w32(message + rm_Stdout, out);
        // The port must not go between the look and the message.
        const ForbidScope alone(*exec_);
        const u32 port = exec_call(*exec_, exec_lvo::FindPort, {.a = {0, port_name}});
        Record* now = records_.find(object);
        if (Sent* sent = sent_.find(message);
            port != 0 && now != nullptr && sent != nullptr && b.ok()) {
            ++now->away;
            *sent = Sent{rexx.release(), asked, io};
            exec_->post_message(port, message);
            return 0;
        }
        sent_.remove(message);
        error = ERR10_013;
    }
    if (argument != 0) {
        rexx.call(kDeleteArgstring, {.a = {argument}});
    }
    if (message != 0) {
        rexx.call(kDeleteRexxMsg, {.a = {message}});
    }
    return error;
}

}
