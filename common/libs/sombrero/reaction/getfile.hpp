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

#include "requester_gadget.hpp"

// gadgets/getfile.gadget: a file or drawer, chosen with asl.library's file
// requester or, without GETFILE_ReadOnly, typed.
//
// The field shows the drawer and the file, only the file with
// GETFILE_FilePartOnly and only the drawer with GETFILE_DrawersOnly. What is
// typed there is taken apart in the same way.
//
// GETFILE_FullFile gives the drawer's whole path, unless
// GETFILE_FullFileExpand is FALSE; of a drawer that is not there, what was
// set. A program that is no process gets what was set too.
//
// GETFILE_Filelist is a list of what the last GFILE_REQUEST gave, with the
// whole paths as names, or NULL. It is the program's until it sends
// GFILE_FREELIST with it, or disposes of the object; one that no program
// asked for goes with the next request, unless several files were to be
// chosen. With GETFILE_LBNodeStruct the nodes are listbrowser.gadget's,
// with the path in the first column; without that gadget there is no list.
//
// GETFILE_PopCache and the others of later systems are ignored.

namespace hombre::reaction {

inline constexpr u32 GETFILE_Dummy = 0x85060000;
inline constexpr u32 GETFILE_TitleText = GETFILE_Dummy + 1;
inline constexpr u32 GETFILE_LeftEdge = GETFILE_Dummy + 2;
inline constexpr u32 GETFILE_TopEdge = GETFILE_Dummy + 3;
inline constexpr u32 GETFILE_Width = GETFILE_Dummy + 4;
inline constexpr u32 GETFILE_Height = GETFILE_Dummy + 5;
inline constexpr u32 GETFILE_File = GETFILE_Dummy + 6;
inline constexpr u32 GETFILE_Drawer = GETFILE_Dummy + 7;
inline constexpr u32 GETFILE_FullFile = GETFILE_Dummy + 8;
inline constexpr u32 GETFILE_FullFileExpand = GETFILE_Dummy + 9;
inline constexpr u32 GETFILE_Pattern = GETFILE_Dummy + 10;
inline constexpr u32 GETFILE_DoSaveMode = GETFILE_Dummy + 11;
inline constexpr u32 GETFILE_DoMultiSelect = GETFILE_Dummy + 12;
inline constexpr u32 GETFILE_DoPatterns = GETFILE_Dummy + 13;
inline constexpr u32 GETFILE_DrawersOnly = GETFILE_Dummy + 14;
inline constexpr u32 GETFILE_FilterFunc = GETFILE_Dummy + 15;
inline constexpr u32 GETFILE_RejectIcons = GETFILE_Dummy + 16;
inline constexpr u32 GETFILE_RejectPattern = GETFILE_Dummy + 17;
inline constexpr u32 GETFILE_AcceptPattern = GETFILE_Dummy + 18;
inline constexpr u32 GETFILE_FilterDrawers = GETFILE_Dummy + 19;
inline constexpr u32 GETFILE_Filelist = GETFILE_Dummy + 20;
inline constexpr u32 GETFILE_LBNodeStruct = GETFILE_Dummy + 21;
inline constexpr u32 GETFILE_ReadOnly = GETFILE_Dummy + 22;
inline constexpr u32 GETFILE_FilePartOnly = GETFILE_Dummy + 23;

inline constexpr u32 GFILE_REQUEST = 0x620001;
inline constexpr u32 GFILE_FREELIST = 0x620002;

class GetFile : public RequesterGadget {
public:
    static constexpr const char* kLeaf = "getfile.gadget";

    // helper: sets Hombre up
    constexpr GetFile() : RequesterGadget(kKind) {}
    // helper: sets Hombre up
    bool init(const Host&);

    u32 GETFILE_GetClass();  // gate: GETFILE_GetClass

private:
    static const Item kItems[];
    static const Kind kKind;
    // A list that a program may have, by its address.
    struct List {
        u32 object = 0;
        bool browser = false;  // its nodes are listbrowser.gadget's
        bool given = false;    // the program was told of it
        u32 older = 0;         // the object's list before this one
        u32 newer = 0;
    };
    struct Lists {
        u32 newest = 0;
    };

    static void get_class_vector(void* ctx, m68k::Machine& m);
    u32 get_class_body() const { return class_ptr(); }

    void changed(u32 object, u32 rows) override;
    u32 value_of(u32 object, u32 row, bool asked) override;
    Chars label(u32 object) override;
    bool editable(const Record&) const override;
    u32 mark(const Record&) const override;
    void entered(u32 object, const Chars& text) override;
    u32 chosen(u32 object, u32 requester, u16 version) override;
    bool other_method(u32 object, u32 msg, u32& result) override;
    void disposing(u32 object) override;

    const Value* value(u32 object, u32 attr) const;
    bool on(u32 object, u32 attr) const;
    Chars text(u32 object, u32 attr) const;
    void split(u32 object, const Chars& path);
    Chars full(u32 object);
    // The drawer's whole path, the drawer as it is without one.
    Chars expanded(const Chars& drawer);
    Chars path_of(u32 lock);
    void make_list(u32 object, u32 requester);
    u32 build_list(const NothrowArray<u8>& names, u32 count, bool browser);
    void free_list(u32 list);

    Records<List> lists_;
    Records<Lists> objects_;  // that have lists
};

}
