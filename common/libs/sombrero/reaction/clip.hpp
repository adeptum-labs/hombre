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

#include "../../exec/exec.hpp"
#include "../core/shared.hpp"

namespace hombre {

class Dos;

namespace reaction {

// The text the editing gadgets copy and paste: a FTXT clip in unit 0 of the
// disk's clipboard.device, where other programs find it. The device works
// through dos.library and so needs a process, which the input a gadget is
// edited with does not come from: a process of its own does the reading and
// the writing, started when the first such gadget is made, and what is
// pasted comes a little later. Without the device, or dos.library, what was
// copied last is kept here.

class Clip {
public:
    // helper: sets Hombre up
    void init(m68k::Machine& m, Exec& exec, Dos* dos);
    // Starts the process if there is none; to be called from a program's.
    void start();  // helper: sets Hombre up
    void copy(const sombrero::Chars& text);  // helper: hands on the text
    // Asks for the text on the clipboard: the number to call answer with.
    u32 ask();  // helper: hands on the text
    // Whether the text asked for is there, and what it is.
    bool answer(u32 number, sombrero::Chars& text) const;  // helper: hands on the text

    // The text of an IFF FTXT clip, all its CHRS chunks, and the clip of a
    // text. False for another clip, or without memory.
    static bool read_clip(const u8* bytes, u32 length, sombrero::Chars& text);  // helper: a format
    static bool make_clip(const sombrero::Chars& text, sombrero::Chars& bytes);  // helper: a format

private:
    static void body(void* ctx);
    void work();
    bool transfer(bool write, sombrero::Chars& bytes);
    bool call(u32 lvo, u32 name, u32 request, bool& held);

    m68k::Machine* machine_ = nullptr;
    Exec* exec_ = nullptr;
    Dos* dos_ = nullptr;
    u32 process_ = 0;
    bool starting_ = false;
    bool write_ = false;      // the text is still to go to the device
    bool device_ = false;     // the last text copied is there
    sombrero::Chars copied_;
    sombrero::Chars found_;
    u32 asked_ = 0;
    u32 answered_ = 0;
};

}

}
