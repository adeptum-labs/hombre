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

// arexx.class: the name of the port, the commands that come to it, those the
// program gives itself, what is sent to others and comes back, and what
// happens without rexxsyslib.library, without REXX, without memory, and when
// the object goes meanwhile.

#include "dos_reaction_rig.hpp"
#include "failing_memory.hpp"

#include <memory>

using namespace reaction_test;

namespace {

constexpr u32 kNowhere = 0xFFFFFF00;
constexpr u32 kFindPort = 390;
constexpr u32 kAddPort = 354;

// rexxsyslib.library as far as the class uses it. A message's own mark tells
// that it is one of ARexx's.
class RexxRig : public DosReactionRig {
public:
    u32 messages = 0;  // that are there
    u32 strings = 0;
    std::vector<std::pair<std::string, std::string>> variables;
    Library rexx;
    u32 server = 0;    // the port REXX

    static constexpr u32 kMark = 0x52455858;

    explicit RexxRig(u16 version = 45, bool offered = true) {
        rexx = {"rexxsyslib.library",
                version,
                {{126, [this](m68k::Machine& m) {
                      native::set_result(m, argument(text_of(m.cpu.a[0], m.cpu.d[0])));
                  }},
                 {132, [this](m68k::Machine& m) {
                      CHECK_EQ(r.get32(m.cpu.a[0] - 8), kMark);
                      r.put32(m.cpu.a[0] - 8, 0);
                      r.exec.free_vec(m.cpu.a[0] - 8);
                      --strings;
                  }},
                 {144, [this](m68k::Machine& m) {
                      const u32 at = r.exec.alloc_vec(RexxMsg_SIZEOF, MEMF_CLEAR);
                      r.put8(at + LN_TYPE, NT_MESSAGE);
                      r.put32(at + 14, m.cpu.a[0]);
                      r.put32(at + 108, m.cpu.d[0]);
                      r.put32(at + 112, m.cpu.a[1]);
                      r.put32(at + rm_LibBase, kMark);
                      ++messages;
                      native::set_result(m, at);
                  }},
                 {150, [this](m68k::Machine& m) {
                      CHECK_EQ(r.get32(m.cpu.a[0] + rm_LibBase), kMark);
                      r.put32(m.cpu.a[0] + rm_LibBase, 0);
                      r.exec.free_vec(m.cpu.a[0]);
                      --messages;
                  }},
                 {168, [this](m68k::Machine& m) {
                      native::set_result(m, r.get32(m.cpu.a[0] + rm_LibBase) == kMark ? 1 : 0);
                  }},
                 {498, [this](m68k::Machine& m) {
                      variables.push_back({text(m.cpu.a[0]), text(m.cpu.a[1])});
                      native::set_result(m, 0);
                  }}}};
        if (version < 45) {
            rexx.functions.pop_back();
        }
        if (offered) {
            offer(rexx);
        }
    }

    std::string text_of(u32 at, u32 length) {
        std::string out;
        for (u32 i = 0; i < length; ++i) {
            out += static_cast<char>(r.get8(at + i));
        }
        return out;
    }
    u32 argument(const std::string& chars) {
        const u32 at = r.exec.alloc_vec(static_cast<u32>(chars.size()) + 9, MEMF_CLEAR);
        r.put32(at, kMark);
        r.str(at + 8, chars.c_str());
        ++strings;
        return at + 8;
    }
    u32 port(const char* name) {
        const u32 at = r.exec.create_port();
        r.put32(at + LN_NAME, str(name));
        exec_call(kAddPort, {.a = {0, at}});
        return at;
    }
    u32 exec_call(u32 lvo, const LibraryCall& args) {
        u32 d0 = 0;
        CHECK(r.exec.call_library(r.exec.exec_base(), lvo, args, d0));
        return d0;
    }
    u32 find_port(const char* name) { return exec_call(kFindPort, {.a = {0, str(name)}}); }

    // A message of a script's, with its command, for the port.
    u32 script(u32 to, const char* command, u32 reply, u32 flags = RXFF_RESULT) {
        const u32 at = r.exec.alloc_vec(RexxMsg_SIZEOF, MEMF_CLEAR);
        r.put32(at + 14, reply);
        r.put32(at + rm_LibBase, kMark);
        r.put32(at + rm_Action, RXCOMM | flags);
        r.put32(at + rm_Args, str(command));
        r.put32(at + rm_Stdin, 0x111);
        r.put32(at + rm_Stdout, 0x222);
        CHECK(r.exec.post_message(to, at));
        return at;
    }

    u32 host(const TagList& tags) {
        return boopsi().new_object(classes.arexx.AREXX_GetClass(), 0, list(tags));
    }
    std::string name(u32 object) { return text(get(object, AREXX_HostName)); }

    struct Answer {
        u32 rc, rc2;
        std::string result;
    };
    Answer execute(u32 object, const char* command, const char* to = nullptr, u32 io = 0) {
        const u32 at = guest(12);
        for (u32 i = 0; i < 3; ++i) {
            r.put32(at + i * 4, 0xDEAD);
        }
        send(object, {AM_EXECUTE, str(command), to != nullptr ? str(to) : 0, at, at + 4, at + 8,
                      io});
        return {r.get32(at), r.get32(at + 4), text(r.get32(at + 8))};
    }
};

// The program's commands, whose functions are the test's.
struct Commands {
    RexxRig& s;
    u32 table;
    std::vector<std::unique_ptr<GuestFunction>> functions;

    struct Command {
        const char* name;
        const char* pattern;
        std::function<void(u32 command, u32 message)> run;
    };
    Commands(RexxRig& rig, const std::vector<Command>& commands)
        : s(rig), table(rig.guest(static_cast<u32>(commands.size() + 1) * ARexxCmd_SIZEOF)) {
        u32 at = table;
        for (const Command& c : commands) {
            functions.push_back(std::make_unique<GuestFunction>(
                s, c.name, [run = c.run](u32 command, u32, u32 message) {
                    run(command, message);
                    return 0u;
                }));
            s.r.put32(at + ac_Name, s.str(c.name));
            s.r.put32(at + ac_Func, functions.back()->code());
            s.r.put32(at + ac_ArgTemplate, c.pattern != nullptr ? s.str(c.pattern) : 0);
            at += ARexxCmd_SIZEOF;
        }
    }
    u32 calls(u32 which) const { return functions[which]->calls; }
};

void a_host_has_a_name_of_its_own() {
    RexxRig s;
    const u32 error = s.guest(4);
    const u32 first = s.host({{AREXX_HostName, s.str("MyProg")}});
    CHECK(first != 0);
    CHECK(s.name(first) == "MYPROG.1");
    CHECK_EQ(s.find_port("MYPROG.1"), s.get(first, AREXX_MsgPort));
    const u32 port = s.get(first, AREXX_MsgPort);
    CHECK_EQ(s.get(first, AREXX_SigMask), 1u << s.r.get8(port + mp_SigBit));
    const u32 second = s.host({{AREXX_HostName, s.str("MYPROG")}});
    CHECK(s.name(second) == "MYPROG.2");
    s.port("MYPROG.3");
    s.port("MYPROG.04");
    s.port("MYPROG.x");
    s.port("MYPROGRAM.4");
    CHECK(s.name(s.host({{AREXX_HostName, s.str("MYPROG")}})) == "MYPROG.4");
    s.boopsi().dispose_object(first);
    CHECK_EQ(s.find_port("MYPROG.1"), 0u);
    CHECK(s.name(s.host({{AREXX_HostName, s.str("MYPROG")}})) == "MYPROG.1");

    // Without a slot the name is there once.
    const TagList plain{{AREXX_HostName, s.str("NETSURF")},
                        {AREXX_NoSlot, 1},
                        {AREXX_ErrorCode, error}};
    const u32 only = s.host(plain);
    CHECK(s.name(only) == "NETSURF");
    CHECK_EQ(s.r.get32(error), 0u);
    CHECK_EQ(s.host(plain), 0u);
    CHECK_EQ(s.r.get32(error), RXERR_PORT_ALREADY_EXISTS);
    s.boopsi().dispose_object(only);
    CHECK(s.host(plain) != 0);
    CHECK_EQ(s.host({{AREXX_ErrorCode, error}}), 0u);
    CHECK_EQ(s.r.get32(error), RXERR_NO_PORT_NAME);
}

void commands_come_to_their_functions() {
    RexxRig s;
    std::string url;
    u32 tab = 0;
    u32 seen = 0;
    const Commands c(
        s, {{"OPEN", "URL/A,NEWTAB/S,T=TAB/K/N",
             [&](u32 command, u32 message) {
                 const u32 list = s.r.get32(command + ac_ArgList);
                 url = s.text(s.r.get32(list));
                 tab = s.r.get32(list + 8) != 0 ? s.r.get32(s.r.get32(list + 8)) : 0;
                 seen = message;
                 CHECK_EQ(s.r.get32(list + 4) != 0, tab == 7);
                 s.r.put32(command + ac_Result, s.str("done"));
             }},
            {"QUIT", nullptr,
             [&](u32 command, u32) {
                 CHECK_EQ(s.r.get32(command + ac_ArgList), 0u);
                 s.r.put32(command + ac_RC, 5);
                 s.r.put32(command + ac_RC2, 1234567890);
                 s.r.put32(command + ac_Result, s.str("unheard"));
             }}});
    const u32 reply = s.r.exec.create_port();
    const u32 object = s.host({{AREXX_HostName, s.str("P")}, {AREXX_Commands, c.table}});
    const u32 port = s.get(object, AREXX_MsgPort);

    u32 message = s.script(port, "  open \"http://a b/\" TAB 7 NEWTAB", reply);
    s.send(object, {AM_HANDLEEVENT});
    CHECK_EQ(s.r.exec.get_message(reply), message);
    CHECK_EQ(s.r.get8(message + LN_TYPE), NT_REPLYMSG);
    CHECK(url == "http://a b/");
    CHECK_EQ(tab, 7u);
    CHECK_EQ(seen, message);
    CHECK_EQ(s.r.get32(message + rm_Result1), 0u);
    CHECK(s.text(s.r.get32(message + rm_Result2)) == "done");
    CHECK_EQ(s.strings, 1u);
    CHECK_EQ(s.r.get32(c.table + ac_ArgList), 0u);

    // Two at once, one whose sender wants no result.
    message = s.script(port, "OPEN x", reply, 0);
    const u32 second = s.script(port, "Quit", reply);
    s.send(object, {AM_HANDLEEVENT});
    CHECK_EQ(s.r.exec.get_message(reply), message);
    CHECK_EQ(s.r.get32(message + rm_Result2), 0u);
    CHECK_EQ(s.r.exec.get_message(reply), second);
    CHECK_EQ(s.r.get32(second + rm_Result1), 5u);
    CHECK_EQ(s.r.get32(second + rm_Result2), 1234567890u);
    CHECK_EQ(s.strings, 1u);
    CHECK_EQ(s.variables.size(), usize{1});
    CHECK(s.variables[0].first == "RC2");
    CHECK(s.variables[0].second == "1234567890");

    // A line the template does not take.
    message = s.script(port, "OPEN", reply);
    s.send(object, {AM_HANDLEEVENT});
    CHECK_EQ(s.r.exec.get_message(reply), message);
    CHECK_EQ(s.r.get32(message + rm_Result1), 10u);
    CHECK_EQ(s.r.get32(message + rm_Result2), 116u);  // a required argument is missing
    CHECK_EQ(c.calls(0), 2u);
    CHECK_EQ(s.rexx.opens(), 0u);
}

void an_old_library_sets_no_variable() {
    RexxRig s(36);
    const Commands c(s, {{"FAIL", nullptr, [&](u32 command, u32) {
                              s.r.put32(command + ac_RC, 20);
                          }}});
    const u32 reply = s.r.exec.create_port();
    const u32 object = s.host({{AREXX_HostName, s.str("P")}, {AREXX_Commands, c.table}});
    const u32 message = s.script(s.get(object, AREXX_MsgPort), "FAIL", reply);
    s.send(object, {AM_HANDLEEVENT});
    CHECK_EQ(s.r.exec.get_message(reply), message);
    CHECK_EQ(s.r.get32(message + rm_Result1), 20u);
}

void the_program_runs_its_own_commands() {
    RexxRig s(45, false);  // there is no rexxsyslib.library
    const Commands c(s, {{"ECHO", "TEXT/F",
                          [&](u32 command, u32 message) {
                              CHECK_EQ(message, 0u);
                              s.r.put32(command + ac_Result,
                                        s.r.get32(s.r.get32(command + ac_ArgList)));
                          }},
                         {"FAIL", nullptr, [&](u32 command, u32) {
                              s.r.put32(command + ac_RC, 10);
                              s.r.put32(command + ac_RC2, 77);
                          }}});
    const u32 object = s.host(
        {{AREXX_HostName, s.str("NETSURF")}, {AREXX_NoSlot, 1}, {AREXX_Commands, c.table}});
    CHECK(object != 0);
    RexxRig::Answer a = s.execute(object, "echo Hello there");
    CHECK_EQ(a.rc, 0u);
    CHECK(a.result == "Hello there");
    a = s.execute(object, "ECHO again", "NETSURF");
    CHECK(a.result == "again");
    a = s.execute(object, "FAIL");
    CHECK_EQ(a.rc, 10u);
    CHECK_EQ(a.rc2, 77u);
    CHECK(a.result == "");
    // Nobody to send it to: what is missing is told.
    a = s.execute(object, "some.script");
    CHECK_EQ(a.rc, 10u);
    CHECK_EQ(a.rc2, 14u);
    a = s.execute(object, "ECHO x", "OTHER");
    CHECK_EQ(a.rc, 10u);
    CHECK_EQ(c.calls(0), 2u);
    // Without the places for the results too.
    s.send(object, {AM_EXECUTE, s.str("ECHO x"), 0, 0, 0, 0, 0});
    CHECK_EQ(c.calls(0), 3u);
    s.boopsi().dispose_object(object);
}

void what_is_sent_comes_back_to_the_hook() {
    RexxRig s;
    u32 heard = 0;
    u32 object = 0;
    GuestFunction hook(s, "replyhook", [&](u32, u32 of, u32 message) {
        CHECK_EQ(of, object);
        CHECK_EQ(s.r.get32(message + rm_Result1), 5u);
        heard = message;
        return 0u;
    });
    object = s.host({{AREXX_HostName, s.str("P")},
                     {AREXX_DefExtension, s.str("nsrx")},
                     {AREXX_ReplyHook, hook.hook()}});
    CHECK_EQ(s.get(object, AREXX_ReplyHook), hook.hook());
    RexxRig::Answer a = s.execute(object, "Work:a.nsrx 1 2");
    CHECK_EQ(a.rc, 10u);
    CHECK_EQ(a.rc2, 13u);  // no REXX
    CHECK_EQ(s.messages, 0u);
    CHECK_EQ(s.strings, 0u);
    CHECK_EQ(s.rexx.opens(), 0u);

    const u32 server = s.port("REXX");
    const u32 other = s.port("OTHER.1");
    a = s.execute(object, "Work:a.nsrx 1 2");
    CHECK_EQ(a.rc, 0u);
    CHECK_EQ(a.rc2, 0u);
    const u32 message = s.r.exec.get_message(server);
    CHECK(message != 0);
    CHECK_EQ(s.r.get32(message + rm_Action), RXCOMM);
    CHECK(s.text(s.r.get32(message + rm_Args)) == "Work:a.nsrx 1 2");
    CHECK(s.text(s.r.get32(message + 108)) == "P.1");
    CHECK(s.text(s.r.get32(message + 112)) == "nsrx");
    CHECK_EQ(s.rexx.opens(), 1u);
    s.r.put32(message + rm_Result1, 5);
    CHECK(s.r.exec.reply_message(message));
    s.send(object, {AM_HANDLEEVENT});
    CHECK_EQ(heard, message);
    CHECK_EQ(hook.calls, 1u);
    CHECK_EQ(s.messages, 0u);
    CHECK_EQ(s.strings, 0u);
    CHECK_EQ(s.rexx.opens(), 0u);

    // To a port it names, whatever the table has.
    s.execute(object, "HELLO", "OTHER.1");
    CHECK(s.r.exec.get_message(other) != 0);
    CHECK_EQ(s.r.exec.get_message(server), 0u);
}

// The file is the object's from the start: closed after the command, when
// the message is back, or when it could not be sent.
void the_file_of_a_command_is_closed() {
    RexxRig s;
    const Commands c(s, {{"GO", nullptr, [](u32, u32) {}}});
    const u32 server = s.port("REXX");
    const u32 object = s.host({{AREXX_HostName, s.str("P")}, {AREXX_Commands, c.table}});
    const u32 name = s.str("RAM:Output");
    const auto dos_call = [&](u32 lvo, u32 d2) {
        u32 d0 = 0;
        CHECK(s.r.exec.call_library(s.dos.dos_base(), lvo, {.d = {0, name, d2}}, d0));
        return d0;
    };
    const auto is_open = [&] {
        const u32 lock = dos_call(dos_lvo::Lock, 0xFFFFFFFF);  // EXCLUSIVE_LOCK
        u32 d0 = 0;
        CHECK(s.r.exec.call_library(s.dos.dos_base(), dos_lvo::UnLock, {.d = {0, lock}}, d0));
        return lock == 0;
    };
    const auto open = [&] {
        const u32 file = dos_call(dos_lvo::Open, 1006);  // MODE_NEWFILE
        CHECK(file != 0 && is_open());
        return file;
    };
    s.execute(object, "GO", nullptr, open());
    CHECK_EQ(c.calls(0), 1u);
    CHECK(!is_open());
    CHECK_EQ(s.execute(object, "x", "NOBODY", open()).rc, 10u);
    CHECK(!is_open());
    const u32 file = open();
    s.execute(object, "script", nullptr, file);
    const u32 message = s.r.exec.get_message(server);
    CHECK_EQ(s.r.get32(message + rm_Stdin), file);
    CHECK_EQ(s.r.get32(message + rm_Stdout), file);
    CHECK(s.r.exec.reply_message(message));
    CHECK(is_open());
    s.send(object, {AM_HANDLEEVENT});
    CHECK(!is_open());
}

void a_command_nobody_knows_is_a_script() {
    RexxRig s;
    const u32 server = s.port("REXX");
    const u32 reply = s.r.exec.create_port();
    const u32 object = s.host({{AREXX_HostName, s.str("P")}});
    const u32 port = s.get(object, AREXX_MsgPort);
    const u32 asked = s.script(port, "myscript 1", reply);
    s.send(object, {AM_HANDLEEVENT});
    CHECK_EQ(s.r.exec.get_message(reply), 0u);
    const u32 message = s.r.exec.get_message(server);
    CHECK(message != 0);
    CHECK_EQ(s.r.get32(message + rm_Action), RXCOMM | RXFF_RESULT);
    CHECK_EQ(s.r.get32(message + rm_Stdin), 0x111u);
    CHECK_EQ(s.r.get32(message + rm_Stdout), 0x222u);
    s.r.put32(message + rm_Result2, s.argument("its result"));
    CHECK(s.r.exec.reply_message(message));
    s.send(object, {AM_HANDLEEVENT});
    CHECK_EQ(s.r.exec.get_message(reply), asked);
    CHECK_EQ(s.r.get32(asked + rm_Result1), 0u);
    CHECK(s.text(s.r.get32(asked + rm_Result2)) == "its result");
    CHECK_EQ(s.messages, 0u);
    CHECK_EQ(s.strings, 1u);

    // One that is no command, and one that is not ARexx's.
    const u32 function = s.script(port, "F", reply);
    s.r.put32(function + rm_Action, 0x02000000);
    const u32 strange = s.script(port, "G", reply);
    s.r.put32(strange + rm_LibBase, 0);
    s.r.put32(strange + rm_Result1, 99);
    s.send(object, {AM_HANDLEEVENT});
    CHECK_EQ(s.r.exec.get_message(reply), function);
    CHECK_EQ(s.r.get32(function + rm_Result1), 10u);
    CHECK_EQ(s.r.exec.get_message(reply), strange);
    CHECK_EQ(s.r.get32(strange + rm_Result1), 99u);
}

void flushing_answers_what_waits() {
    RexxRig s;
    const Commands c(s, {{"OPEN", nullptr, [](u32, u32) {}}});
    const u32 reply = s.r.exec.create_port();
    const u32 object = s.host({{AREXX_HostName, s.str("P")}, {AREXX_Commands, c.table}});
    const u32 port = s.get(object, AREXX_MsgPort);
    const u32 first = s.script(port, "OPEN", reply);
    s.send(object, {AM_FLUSH});
    CHECK_EQ(s.r.exec.get_message(reply), first);
    CHECK_EQ(s.r.get32(first + rm_Result1), 20u);
    const u32 second = s.script(port, "OPEN", reply);
    s.boopsi().dispose_object(object);
    CHECK_EQ(s.r.exec.get_message(reply), second);
    CHECK_EQ(c.calls(0), 0u);
}

// The port goes only when what was sent is back; meanwhile no script finds
// it.
void disposal_waits_for_what_was_sent() {
    RexxRig s;
    const u32 server = s.port("REXX");
    const u32 object = s.host({{AREXX_HostName, s.str("P")}});
    s.execute(object, "one");
    s.execute(object, "two");
    CHECK_EQ(s.messages, 2u);
    u32 waits = 0;
    s.on_idle = [&] {
        ++waits;
        CHECK_EQ(s.find_port("P.1"), 0u);
        const u32 message = s.r.exec.get_message(server);
        CHECK(message != 0);
        CHECK(s.r.exec.reply_message(message));
        return true;
    };
    s.boopsi().dispose_object(object);
    CHECK_EQ(waits, 2u);
    CHECK_EQ(s.messages, 0u);
    CHECK_EQ(s.strings, 0u);
    CHECK_EQ(s.rexx.opens(), 0u);
}

void the_object_goes_in_a_command_or_the_hook() {
    for (const bool by_hook : {false, true}) {
        RexxRig s;
        u32 object = 0;
        const u32 server = s.port("REXX");
        const u32 reply = s.r.exec.create_port();
        GuestFunction hook(s, "replyhook", [&](u32, u32, u32) {
            s.boopsi().dispose_object(object);
            return 0u;
        });
        const Commands c(s, {{"QUIT", "A,B", [&](u32 command, u32) {
                                  s.boopsi().dispose_object(object);
                                  s.r.put32(command + ac_Result, s.str("gone"));
                              }}});
        object = s.host({{AREXX_HostName, s.str("P")},
                         {AREXX_Commands, c.table},
                         {AREXX_ReplyHook, hook.hook()}});
        const u32 port = s.get(object, AREXX_MsgPort);
        if (by_hook) {
            s.execute(object, "script");
            CHECK(s.r.exec.reply_message(s.r.exec.get_message(server)));
            s.send(object, {AM_HANDLEEVENT});
            CHECK_EQ(hook.calls, 1u);
        } else {
            const u32 message = s.script(port, "QUIT 1 2", reply);
            const u32 later = s.script(port, "QUIT", reply);
            s.send(object, {AM_HANDLEEVENT});
            CHECK_EQ(c.calls(0), 1u);
            CHECK_EQ(s.r.exec.get_message(reply), later);
            CHECK_EQ(s.r.exec.get_message(reply), message);
            CHECK(s.text(s.r.get32(message + rm_Result2)) == "gone");
            CHECK(!s.boopsi().is_object(object));
        }
        CHECK_EQ(s.find_port("P.1"), 0u);
        CHECK_EQ(s.messages, 0u);
        // By the program itself.
        object = s.host({{AREXX_HostName, s.str("P")}, {AREXX_Commands, c.table}});
        s.execute(object, "QUIT");
        CHECK_EQ(s.find_port("P.1"), 0u);
    }
}

// Below the class, so that the test knows the object while it is made.
struct Finder {
    RexxRig& s;
    u32 cl;
    u32 made = 0;
    explicit Finder(RexxRig& rig) : s(rig) {
        cl = s.boopsi().make_native_class(
            "finder", s.boopsi().find_class_named("rootclass"), 0,
            [](void* ctx, u32 own, u32 object, u32 msg) {
                Finder& f = *static_cast<Finder*>(ctx);
                const bool makes = f.s.r.get32(msg) == OM_NEW;
                const u32 result = f.s.boopsi().call_super(own, object, msg);
                f.made = makes ? result : f.made;
                return result;
            },
            this);
        CHECK(cl != 0);
    }
};

void the_object_goes_while_memory_is_found() {
    RexxRig s;
    const std::string long_text(3000, 'x');
    const u32 text = s.str(long_text.c_str());
    const u32 name = s.str("HOST");
    Finder finder(s);
    const u32 cl = s.classes.arexx.AREXX_GetClass();
    s.r.put32(cl + cl_Super, finder.cl);
    const u32 error = s.guest(4);
    for (const u32 tag : {AREXX_HostName, AREXX_DefExtension}) {
        s.r.put32(error, 0);
        const u32 list =
            tag == AREXX_HostName
                ? s.list({{AREXX_HostName, text}, {AREXX_ErrorCode, error}})
                : s.list({{AREXX_HostName, name}, {AREXX_DefExtension, text},
                          {AREXX_ErrorCode, error}});
        PatchedAlloc alloc(s, 3000, [&] { s.boopsi().dispose_object(finder.made); });
        CHECK_EQ(s.boopsi().new_object(cl, 0, list), 0u);
        CHECK(alloc.ran);
        CHECK_EQ(s.r.get32(error), RXERR_OUT_OF_MEMORY);
    }
    u32 port = 1;
    CHECK(s.r.exec.call_library(s.r.exec.exec_base(), kFindPort, {.a = {0, s.str("HOST.1")}},
                                port));
    CHECK_EQ(port, 0u);
}

void a_class_made_from_it_works() {
    RexxRig s;
    const Commands c(s, {{"GO", nullptr, [](u32, u32) {}}});
    struct Seen {
        ReactionRig* rig;
        std::vector<u32> methods;
    } seen{&s, {}};
    const u32 mine = s.boopsi().make_native_class(
        "myhost", s.classes.arexx.AREXX_GetClass(), 8,
        [](void* ctx, u32 cl, u32 object, u32 msg) {
            Seen& to = *static_cast<Seen*>(ctx);
            to.methods.push_back(to.rig->r.get32(msg));
            return to.rig->boopsi().call_super(cl, object, msg);
        },
        &seen);
    const u32 object = s.boopsi().new_object(
        mine, 0, s.list({{AREXX_HostName, s.str("P")}, {AREXX_Commands, c.table}}));
    CHECK(object != 0);
    s.execute(object, "GO");
    CHECK_EQ(c.calls(0), 1u);
    s.boopsi().dispose_object(object);
    CHECK(seen.methods == (std::vector<u32>{OM_NEW, AM_EXECUTE, OM_DISPOSE}));
    CHECK_EQ(s.find_port("P.1"), 0u);
}

void bad_pointers_do_no_harm() {
    RexxRig s;
    CHECK_EQ(s.host({{AREXX_HostName, kNowhere}}), 0u);
    CHECK_EQ(s.host({{AREXX_HostName, s.str("P")}, {AREXX_DefExtension, kNowhere}}), 0u);
    const u32 object = s.host({{AREXX_HostName, s.str("P")},
                               {AREXX_Commands, kNowhere},
                               {AREXX_ReplyHook, kNowhere}});
    CHECK(object != 0);
    const u32 table = s.guest(ARexxCmd_SIZEOF * 2);
    s.r.put32(table + ac_Name, kNowhere);
    s.r.put32(table + ac_Func, 0x31);
    s.execute(object, "GO");
    s.set(object, {{AREXX_Commands, table}});
    s.execute(object, "GO");
    s.r.put32(table + ac_Name, s.str("GO"));
    s.r.put32(table + ac_ArgTemplate, kNowhere);
    s.execute(object, "GO");
    s.send(object, {AM_EXECUTE, kNowhere, kNowhere, kNowhere, kNowhere, kNowhere, 0});
    s.send(object, {AM_EXECUTE, 0, 0, 0, 0, 0, 0});
    s.execute(object, "");
    CHECK_EQ(s.messages, 0u);
    CHECK_EQ(s.strings, 0u);
}

// As many blocks as are asked for, then none: whatever step fails, nothing
// is left behind.
void hosts_do_without_memory() {
    RexxRig s;
    const u32 server = s.port("REXX");
    const Commands c(s, {{"GO", "A", [&](u32 command, u32) {
                              s.r.put32(command + ac_Result, s.str("result"));
                          }}});
    const u32 error = s.guest(4);
    const u32 tags = s.list({{AREXX_HostName, s.str("P")},
                             {AREXX_Commands, c.table},
                             {AREXX_ErrorCode, error}});
    const u32 cl = s.classes.arexx.AREXX_GetClass();
    u32 object = 0;
    for (u32 allowed = 0; object == 0; ++allowed) {
        CHECK(allowed < 100);
        const FailingMemory few(allowed);
        object = s.boopsi().new_object(cl, 0, tags);
        CHECK_EQ(s.r.get32(error), RXERR_OUT_OF_MEMORY);
    }
    CHECK(s.name(object) == "P.1");
    const u32 line = s.str("GO x");
    const u32 script = s.str("script");
    for (u32 allowed = 0; allowed < 30; ++allowed) {
        {
            const FailingMemory few(allowed);
            s.send(object, {AM_EXECUTE, line, 0, 0, 0, 0, 0});
            s.send(object, {AM_EXECUTE, script, 0, 0, 0, 0, 0});
        }
        for (u32 m = s.r.exec.get_message(server); m != 0; m = s.r.exec.get_message(server)) {
            CHECK(s.r.exec.reply_message(m));
        }
        s.send(object, {AM_HANDLEEVENT});
        CHECK_EQ(s.messages, 0u);
        CHECK_EQ(s.strings, 0u);
        CHECK_EQ(s.rexx.opens(), 0u);
    }
    CHECK(c.calls(0) > 0);
    s.boopsi().dispose_object(object);
}

}

int main() {
    a_host_has_a_name_of_its_own();
    commands_come_to_their_functions();
    an_old_library_sets_no_variable();
    the_program_runs_its_own_commands();
    what_is_sent_comes_back_to_the_hook();
    the_file_of_a_command_is_closed();
    a_command_nobody_knows_is_a_script();
    flushing_answers_what_waits();
    disposal_waits_for_what_was_sent();
    the_object_goes_in_a_command_or_the_hook();
    the_object_goes_while_memory_is_found();
    a_class_made_from_it_works();
    bad_pointers_do_no_harm();
    hosts_do_without_memory();
    return check::finish("test_arexx_class");
}
