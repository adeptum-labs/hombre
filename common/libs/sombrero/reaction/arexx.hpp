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

#include "class_library.hpp"

// arexx.class: a program's ARexx host as an object. It owns a public port
// with the host's name, answers the commands that come there with the
// program's functions and sends commands and scripts to others.
//
// The object is there without rexxsyslib.library too, and without RexxMast:
// its port has its name, and AM_EXECUTE runs the host's own commands. Only
// what goes to another host needs the library, and a script RexxMast's port,
// REXX; AM_EXECUTE tells of what is missing in ape_RC and ape_RC2.
//
// A command goes to the function whose ac_Name is its first word, whatever
// its case. The function runs in the task that sent the object the method.
// The rest of the line is read with ReadArgs for its template; a line that
// does not fit is answered with 10 and the DOS error, and the function is
// not called. A command that comes to the port and is none of the program's
// goes on to REXX as a script, and whoever sent it hears how that ended.
//
// AM_EXECUTE with no port, or with the host's own, runs a command of the
// table at once and gives its results. Anything else, or a name that is not
// in the table, is sent: to the port, or to REXX. ape_Result stays good until
// the next AM_EXECUTE. ape_IO is closed in every case.
//
// Messages that were sent must come back before their port may go, so
// OM_DISPOSE waits for them; the port has no name from then on, and a script
// that still wants the host finds none. AM_FLUSH and OM_DISPOSE answer the
// commands that wait with 20.
//
// AREXX_HostName may be longer than 80 characters. A host without
// AREXX_Commands is made all the same and has no commands, so
// RXERR_NO_COMMAND_LIST does not occur. AREXX_MsgPort can be read; given to
// OM_NEW it is ignored. The RC2 variable of a script is set only by a
// rexxsyslib.library of version 45 on, which has the function for it.

namespace hombre::reaction {

inline constexpr u32 AREXX_Dummy = 0x85030000;
inline constexpr u32 AREXX_HostName = AREXX_Dummy + 1;
inline constexpr u32 AREXX_DefExtension = AREXX_Dummy + 2;
inline constexpr u32 AREXX_Commands = AREXX_Dummy + 3;
inline constexpr u32 AREXX_ErrorCode = AREXX_Dummy + 4;
inline constexpr u32 AREXX_SigMask = AREXX_Dummy + 5;
inline constexpr u32 AREXX_NoSlot = AREXX_Dummy + 6;
inline constexpr u32 AREXX_ReplyHook = AREXX_Dummy + 7;
inline constexpr u32 AREXX_MsgPort = AREXX_Dummy + 8;
inline constexpr u32 RXERR_NO_PORT_NAME = 2;
inline constexpr u32 RXERR_PORT_ALREADY_EXISTS = 3;
inline constexpr u32 RXERR_OUT_OF_MEMORY = 4;

inline constexpr u32 AM_HANDLEEVENT = 0x590001;
inline constexpr u32 AM_EXECUTE = 0x590002;
inline constexpr u32 AM_FLUSH = 0x590003;

// struct apExecute, struct ARexxCmd and struct RexxMsg, by the offsets of
// their fields.
inline constexpr u32 ape_CommandString = 4;
inline constexpr u32 ape_PortName = 8;
inline constexpr u32 ape_RC = 12;
inline constexpr u32 ape_RC2 = 16;
inline constexpr u32 ape_Result = 20;
inline constexpr u32 ape_IO = 24;
inline constexpr u32 ac_Name = 0;
inline constexpr u32 ac_Func = 6;
inline constexpr u32 ac_ArgTemplate = 10;
inline constexpr u32 ac_ArgList = 18;
inline constexpr u32 ac_RC = 22;
inline constexpr u32 ac_RC2 = 26;
inline constexpr u32 ac_Result = 30;
inline constexpr u32 ARexxCmd_SIZEOF = 34;
inline constexpr u32 rm_LibBase = 24;
inline constexpr u32 rm_Action = 28;
inline constexpr u32 rm_Result1 = 32;
inline constexpr u32 rm_Result2 = 36;
inline constexpr u32 rm_Args = 40;
inline constexpr u32 rm_Stdin = 116;
inline constexpr u32 rm_Stdout = 120;
inline constexpr u32 RexxMsg_SIZEOF = 128;
inline constexpr u32 RXCOMM = 0x01000000;
inline constexpr u32 RXCODEMASK = 0xFF000000;
inline constexpr u32 RXFF_RESULT = 1u << 17;

class ARexx : public ClassLibrary {
public:
    static constexpr const char* kLeaf = "arexx.class";

    // helper: sets Hombre up
    bool init(const Host&);

    u32 AREXX_GetClass();  // gate: AREXX_GetClass

private:
    struct Record {
        u32 port = 0;
        u32 name = 0;        // the port's, and the extension: the object's own
        u32 extension = 0;
        u32 commands = 0;
        u32 hook = 0;
        u32 result = 0;      // what the last AM_EXECUTE gave
        u32 away = 0;        // the messages that have not come back
    };
    // A message the object sent, by its address.
    struct Sent {
        u32 library = 0;  // which stays open until the message is back
        u32 asked = 0;    // the message whose command it carries on, or 0
        u32 io = 0;       // to be closed when it is back
    };
    struct Outcome {
        u32 rc = 0;
        u32 rc2 = 0;
        bool has_result = false;
        Chars result;
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg);
    u32 make(native::Bus& b, u32 cl, u32 object, u32 msg);
    // Gives the object its port; 0, or the RXERR_ code of what is wrong.
    u32 open(u32 object, const Chars& host, bool slot);
    bool slotted(native::Bus& b, const Chars& host, Chars& name);
    void set(u32 object, u32 list);
    void dispose(u32 object);

    void handle(u32 object);
    void flush(u32 object);
    void execute(u32 object, u32 msg);
    // A message of the object's came back; with tell the hook hears of it.
    void returned(u32 object, u32 message, bool tell);
    void asked(u32 object, u32 message);
    void refuse(u32 message, u32 rc, u32 rc2);
    // Whether the command is one of the program's; if so it was run.
    bool run(u32 object, const Chars& line, u32 message, Outcome&);
    u32 find_command(native::Bus& b, u32 table, const u8* word, u32 length);
    // 0, or the ERR10_ code of what kept the command here.
    u32 send(u32 object, const Chars& line, u32 port_name, u32 io, u32 asked, u32 flags);
    void close_io(u32 io);

    Records<Record> records_;
    Records<Sent> sent_;
};

}
