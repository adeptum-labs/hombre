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

// getfile.gadget, getfont.gadget and getscreenmode.gadget: the tags their
// requesters get and what comes back, the field and the button under the
// mouse and the keyboard, what the targets hear, what they look like, and
// what happens without a requester, without memory, and when the object goes
// while its requester is open.

#include "dos_reaction_rig.hpp"
#include "failing_memory.hpp"
#include "libs/sombrero/reaction/listbrowser_ndk.hpp"

#include <map>
#include <memory>

using namespace reaction_test;

namespace {

constexpr u32 kNowhere = 0xFFFFFF00;
constexpr u32 kIdcmp = IDCMP_GADGETUP | IDCMP_IDCMPUPDATE | IDCMP_VANILLAKEY;
constexpr u32 kAsl = 0x80080000;
constexpr u32 kId = 7;


// asl.library: it notes the tags it gets, and the test is the user.
class AslRig : public DosReactionRig {
public:
    Library asl;
    std::map<u32, u32> tags;         // of the last requester
    std::map<u32, std::string> texts;
    std::function<bool(u32 requester)> user;
    u32 type = 0xFFFFFFFF;
    u32 requesters = 0;  // that have not been freed
    std::vector<std::unique_ptr<GuestFunction>> functions;

    explicit AslRig(u32 depth = 8, u16 version = 40, const std::vector<AdfFile>& files = {})
        : DosReactionRig(depth, files) {
        asl = {"asl.library",
               version,
               {{48, [this](m68k::Machine& m) {
                     type = m.cpu.d[0];
                     ++requesters;
                     native::set_result(m, r.exec.alloc_vec(64, MEMF_CLEAR));
                 }},
                {54, [this](m68k::Machine& m) {
                     --requesters;
                     r.exec.free_vec(m.cpu.a[0]);
                 }},
                {60, [this](m68k::Machine& m) {
                     const u32 requester = m.cpu.a[0];
                     read_tags(m.cpu.a[1]);
                     const bool ok = user && user(requester);
                     native::set_result(m, ok ? 1 : 0);
                 }}}};
    }
    void read_tags(u32 at) {
        tags.clear();
        texts.clear();
        for (; r.get32(at) != 0; at += 8) {
            const u32 tag = r.get32(at);
            CHECK(!tags.contains(tag));
            tags[tag] = r.get32(at + 4);
            // The title and the names; the numbers are below any memory
            // that has a string.
            if (tags[tag] > 0x10000 && tags[tag] < 0x02000000 && tag != kAsl + 2) {
                texts[tag] = text(tags[tag]);
            }
        }
    }
    bool has(u32 tag) const { return tags.contains(kAsl + tag); }
    u32 tag(u32 which) {
        CHECK(has(which));
        return tags[kAsl + which];
    }
    std::string said(u32 which) {
        CHECK(has(which));
        return texts[kAsl + which];
    }

    u32 file(TagList t = {}) { return made(classes.files.GETFILE_GetClass(), std::move(t)); }
    u32 font(TagList t = {}) { return made(classes.fonts.GETFONT_GetClass(), std::move(t)); }
    u32 mode(TagList t = {}) {
        return made(classes.modes.GETSCREENMODE_GetClass(), std::move(t));
    }
    u32 made(u32 cl, TagList t) {
        t.insert(t.begin(), {{GA_ID, kId}, {GA_RelVerify, 1}});
        return make(cl, t);
    }
    std::string string(u32 object, u32 attr) { return text(get(object, attr)); }

    // The object in a window of its own, under a label with a key.
    u32 root = 0;
    void show(u32 object, i32 width = 260) {
        root = column({{LAYOUT_SpaceOuter, 1},
                       {LAYOUT_AddChild, object},
                       {CHILD_Label, label("_File")},
                       {LAYOUT_AddChild, button("Other", 9)}});
        open_window(width, 120, kIdcmp);
        attach(root);
        while (next().cls != 0) {
        }
    }
    // The pointer over the middle of the button, or of the field.
    void button_place(u32 object, i32& x, i32& y) {
        middle(object, x, y);
        x = left(object) + width(object) - 8;
    }
    void type_text(const char* text) {
        static const std::map<char, u16> kKeys = {
            {'a', 0x20}, {'b', 0x35}, {'c', 0x33}, {'m', 0x37}, {'r', 0x13}, {'x', 0x32},
            {'q', 0x10}, {'/', 0x3A}, {':', 0x29}, {'1', 0x01}, {'.', 0x39}};
        for (; *text != 0; ++text) {
            const u16 shift = *text == ':' ? 1 : 0;
            key(kKeys.at(*text), shift);
            key(kKeys.at(*text) | 0x80, shift);
        }
    }
    void press_key(u16 code, u16 qualifier = 0) {
        key(code, qualifier);
        key(code | 0x80, qualifier);
    }
};

// --- what the requesters get and give ----------------------------------------

void a_file_is_chosen() {
    AslRig s;
    s.offer(s.asl);
    const u32 hook = s.guest(20);
    const u32 object = s.file({{GETFILE_TitleText, s.str("Pick one")},
                               {GETFILE_Drawer, s.str("Work:Sources")},
                               {GETFILE_File, s.str("a.c")},
                               {GETFILE_Pattern, s.str("#?.c")},
                               {GETFILE_DoPatterns, 1},
                               {GETFILE_RejectIcons, 1},
                               {GETFILE_DoSaveMode, 1},
                               {GETFILE_FilterFunc, hook},
                               {GETFILE_AcceptPattern, s.str("x")},
                               {GETFILE_LeftEdge, 17},
                               {GETFILE_FullFileExpand, 0}});
    CHECK(s.string(object, GETFILE_FullFile) == "Work:Sources/a.c");
    s.show(object);
    s.user = [&](u32 requester) {
        CHECK_EQ(s.type, 0u);
        CHECK_EQ(s.tag(2), s.window);
        CHECK_EQ(s.tag(43), 1u);
        CHECK(s.said(1) == "Pick one");
        CHECK(s.said(8) == "a.c");
        CHECK(s.said(9) == "Work:Sources");
        CHECK(s.said(10) == "#?.c");
        CHECK(s.said(62) == "x");
        CHECK(!s.has(61));
        CHECK_EQ(s.tag(44), 1u);
        CHECK_EQ(s.tag(45), 0u);
        CHECK_EQ(s.tag(46), 1u);
        CHECK_EQ(s.tag(47), 0u);
        CHECK_EQ(s.tag(49), hook);
        CHECK_EQ(s.tag(60), 1u);
        CHECK_EQ(s.tag(3), 17u);
        CHECK(!s.has(4) && !s.has(5) && !s.has(6));
        s.r.put32(requester + 4, s.str("b.h"));
        s.r.put32(requester + 8, s.str("Work:"));
        s.r.put32(requester + 52, s.str("#?.h"));
        s.r.put16(requester + 22, 11);
        s.r.put16(requester + 24, 22);
        s.r.put16(requester + 26, 333);
        s.r.put16(requester + 28, 144);
        return true;
    };
    CHECK_EQ(s.send(object, {GFILE_REQUEST, s.window}), 1u);
    CHECK_EQ(s.requesters, 0u);
    CHECK_EQ(s.asl.opens(), 0u);
    CHECK(s.string(object, GETFILE_File) == "b.h");
    CHECK(s.string(object, GETFILE_Drawer) == "Work:");
    CHECK(s.string(object, GETFILE_FullFile) == "Work:b.h");
    CHECK(s.string(object, GETFILE_Pattern) == "#?.h");
    CHECK_EQ(s.get(object, GETFILE_LeftEdge), 11u);
    CHECK_EQ(s.get(object, GETFILE_TopEdge), 22u);
    CHECK_EQ(s.get(object, GETFILE_Width), 333u);
    CHECK_EQ(s.get(object, GETFILE_Height), 144u);

    // Cancelled: only where the requester was is kept.
    s.user = [&](u32 requester) {
        s.r.put32(requester + 4, s.str("never"));
        s.r.put16(requester + 22, 99);
        return false;
    };
    CHECK_EQ(s.send(object, {GFILE_REQUEST, 0}), 0u);
    CHECK(!s.has(2) && !s.has(43));
    CHECK(s.string(object, GETFILE_File) == "b.h");
    CHECK_EQ(s.get(object, GETFILE_LeftEdge), 99u);

    // No file chosen is none, but for drawers.
    s.user = [&](u32 requester) {
        s.r.put32(requester + 4, s.str(""));
        s.r.put32(requester + 8, s.str("RAM:"));
        return true;
    };
    CHECK_EQ(s.send(object, {GFILE_REQUEST, s.window}), 0u);
    s.set(object, {{GETFILE_DrawersOnly, 1}});
    CHECK_EQ(s.send(object, {GFILE_REQUEST, s.window}), 1u);
    CHECK_EQ(s.tag(47), 1u);
    CHECK(s.string(object, GETFILE_Drawer) == "RAM:");
    CHECK(s.string(object, GETFILE_FullFile) == "RAM:");
    // A window that is not open is none.
    CHECK_EQ(s.send(object, {GFILE_REQUEST, 0x1234}), 1u);
    CHECK(!s.has(2));
}

void without_a_requester_nothing_changes() {
    AslRig s;
    const u32 object = s.file({{GETFILE_File, s.str("x")}});
    CHECK_EQ(s.send(object, {GFILE_REQUEST, 0}), 0u);
    CHECK(s.string(object, GETFILE_File) == "x");
    CHECK(s.string(object, GETFILE_Drawer) == "");
    CHECK(s.get(object, GETFILE_Drawer) != 0);
    CHECK_EQ(s.send(s.font(), {GFONT_REQUEST, 0}), 0u);
    CHECK_EQ(s.send(s.mode(), {GSM_REQUEST, 0}), 0u);
}

void a_full_name_is_taken_apart() {
    AslRig s(8, 40, {{"Docs/Deep/a.txt", {'x'}}});
    const u32 object = s.file({{GETFILE_FullFile, s.str("Work:a/b/c")},
                               {GETFILE_FullFileExpand, 0}});
    const struct {
        const char* full;
        const char* drawer;
        const char* file;
    } kNames[] = {{"Work:a/b/c", "Work:a/b", "c"}, {"Work:c", "Work:", "c"},
                  {"c", "", "c"},                  {"Work:a/", "Work:a/", ""},
                  {"/c", "/", "c"},                {"a//c", "a//", "c"},
                  {"", "", ""},                    {"a/c", "a", "c"}};
    for (const auto& n : kNames) {
        s.set(object, {{GETFILE_FullFile, s.str(n.full)}});
        CHECK(s.string(object, GETFILE_Drawer) == n.drawer);
        CHECK(s.string(object, GETFILE_File) == n.file);
        CHECK(s.string(object, GETFILE_FullFile) == n.full);
    }
    // The whole path, of a file that need not be there.
    s.set(object, {{GETFILE_FullFileExpand, 1}, {GETFILE_FullFile, s.str("SYS:docs/deep/new")}});
    CHECK(s.string(object, GETFILE_FullFile) == "TestDisk:Docs/Deep/new");
    CHECK(s.string(object, GETFILE_Drawer) == "SYS:docs/deep");
    s.set(object, {{GETFILE_FullFile, s.str("SYS:none/new")}});
    CHECK(s.string(object, GETFILE_FullFile) == "SYS:none/new");
    s.set(object, {{GETFILE_DrawersOnly, 1}, {GETFILE_FullFile, s.str("SYS:docs/deep")}});
    CHECK(s.string(object, GETFILE_FullFile) == "TestDisk:Docs/Deep");
    CHECK(s.string(object, GETFILE_File) == "");
    // Set again, the copy is written again, whatever a program did to it.
    const u32 at = s.get(object, GETFILE_Drawer);
    s.r.put8(at, 0);
    CHECK(s.string(object, GETFILE_Drawer) == "SYS:docs/deep");
}

void many_files_make_a_list() {
    AslRig s(8, 40, {{"Docs/a", {'x'}}, {"Docs/b", {'y'}}, {"C/c", {'y'}}});
    s.offer(s.asl);
    const auto lock = [&](const char* name) {
        u32 d0 = 0;
        CHECK(s.r.exec.call_library(s.dos.dos_base(), dos_lvo::Lock,
                                    {.d = {0, s.str(name), 0xFFFFFFFE}}, d0));
        CHECK(d0 != 0);
        return d0;
    };
    const u32 docs = lock("SYS:Docs");
    const u32 c = lock("SYS:C");
    s.user = [&](u32 requester) {
        const u32 args = s.guest(24);
        const std::pair<u32, const char*> kArgs[] = {{docs, "a"}, {docs, "b"}, {c, "c"}};
        for (u32 i = 0; i < 3; ++i) {
            s.r.put32(args + i * 8, kArgs[i].first);
            s.r.put32(args + i * 8 + 4, s.str(kArgs[i].second));
        }
        s.r.put32(requester + 4, s.str("a"));
        s.r.put32(requester + 8, s.str("SYS:Docs"));
        s.r.put32(requester + 32, 3);
        s.r.put32(requester + 36, args);
        return true;
    };
    const auto names = [&](u32 list) {
        std::vector<std::string> out;
        for (u32 node = s.r.get32(list); s.r.get32(node) != 0; node = s.r.get32(node)) {
            out.push_back(s.text(s.r.get32(node + LN_NAME)));
        }
        return out;
    };
    const std::vector<std::string> kAll = {"TestDisk:Docs/a", "TestDisk:Docs/b", "TestDisk:C/c"};
    const u32 object = s.file({{GETFILE_DoMultiSelect, 1}});
    CHECK_EQ(s.get(object, GETFILE_Filelist), 0u);
    CHECK_EQ(s.send(object, {GFILE_REQUEST, 0}), 1u);
    const u32 first = s.get(object, GETFILE_Filelist);
    CHECK(names(first) == kAll);
    // Each list stays until it is given back, or its object goes.
    s.send(object, {GFILE_REQUEST, 0});
    const u32 second = s.get(object, GETFILE_Filelist);
    CHECK(second != first);
    CHECK(names(first) == kAll);
    s.send(object, {GFILE_FREELIST, first});
    s.send(object, {GFILE_FREELIST, first});
    s.send(object, {GFILE_FREELIST, 0x1234});
    CHECK(names(second) == kAll);
    CHECK_EQ(s.get(object, GETFILE_Filelist), second);
    s.send(object, {GFILE_FREELIST, second});
    CHECK_EQ(s.get(object, GETFILE_Filelist), 0u);
    // One alone is a list too, which goes with the next if nobody read it.
    s.set(object, {{GETFILE_DoMultiSelect, 0}});
    s.user = [file = s.str("a"), drawer = s.str("SYS:Docs"), &s](u32 requester) {
        s.r.put32(requester + 4, file);
        s.r.put32(requester + 8, drawer);
        return true;
    };
    const auto ask = [&] { s.send(object, {GFILE_REQUEST, 0}); };
    ask();
    const u32 free_before = s.r.exec.free_bytes();
    ask();
    ask();
    CHECK_EQ(s.r.exec.free_bytes(), free_before);
    CHECK(names(s.get(object, GETFILE_Filelist)) ==
          (std::vector<std::string>{"TestDisk:Docs/a"}));
    ask();
    CHECK(s.r.exec.free_bytes() < free_before);

    const u32 rows = s.file({{GETFILE_DoMultiSelect, 1}, {GETFILE_LBNodeStruct, 1}});
    s.send(rows, {GFILE_REQUEST, 0});
    s.set(rows, {{GETFILE_ReadOnly, 1}});  // is of OM_NEW alone
    s.boopsi().dispose_object(rows);
    s.send(object, {GFILE_REQUEST, 0});
    s.boopsi().dispose_object(object);
}

void rows_of_the_list_browser() {
    AslRig s;
    s.offer(s.asl);
    CHECK(s.r.exec.open_library("gadgets/listbrowser.gadget", 0) != 0);
    s.user = [file = s.str("a"), drawer = s.str("Nowhere:"), &s](u32 requester) {
        s.r.put32(requester + 4, file);
        s.r.put32(requester + 8, drawer);
        return true;
    };
    // What the first request leaves behind for good is there already.
    const u32 tags = s.list({{GETFILE_LBNodeStruct, 1}});
    const u32 storage = s.guest(4);
    const u32 text_tags = s.list({{LBNA_Column, 0}, {LBNCA_Text, storage}});
    u32 before = 0;
    for (u32 i = 0; i < 3; ++i) {
        const u32 object = s.boopsi().new_object(s.classes.files.GETFILE_GetClass(), 0, tags);
        const u32 request[] = {GFILE_REQUEST, 0};
        CHECK_EQ(s.boopsi().send(s.boopsi().class_of(object), object, request, 2), 1u);
        const u32 list = s.get(object, GETFILE_Filelist);
        const u32 node = s.r.get32(list);
        CHECK(s.r.get32(node) == list + 4);
        s.classes.listbrowser.GetListBrowserNodeAttrsA(node, text_tags);
        CHECK(s.text(s.r.get32(storage)) == "Nowhere:a");
        s.boopsi().dispose_object(object);
        CHECK(i < 2 || s.r.exec.free_bytes() == before);
        before = s.r.exec.free_bytes();
    }
}

u32 attr(AslRig& s, const char* name, u32 size, u32 style = 0, u32 flags = 0) {
    const u32 at = s.guest(8);
    s.r.put32(at, name != nullptr ? s.str(name) : 0);
    s.r.put16(at + 4, size);
    s.r.put8(at + 6, style);
    s.r.put8(at + 7, flags);
    return at;
}

void a_font_is_chosen() {
    AslRig s(8, 40, {{"Fonts/Serif.otag", {'x'}}, {"Fonts/topaz.font", {'x'}}});
    s.offer(s.asl);
    const u32 object = s.font({{GETFONT_TextAttr, attr(s, "helvetica.font", 13, 2, 0x40)},
                               {GETFONT_OTagOnly, 1},
                               {GETFONT_DoStyle, 1},
                               {GETFONT_MaxHeight, 60}});
    CHECK_EQ(s.get(object, GETFONT_SoftStyle), 2u);
    s.show(object);
    s.user = [&](u32 requester) {
        CHECK_EQ(s.type, 1u);
        CHECK(s.said(10) == "helvetica.font");
        CHECK_EQ(s.tag(11), 13u);
        CHECK_EQ(s.tag(12), 2u);
        CHECK_EQ(s.tag(13), 0x40u);
        CHECK_EQ(s.tag(14), 1u);
        CHECK_EQ(s.tag(15), 0u);
        CHECK_EQ(s.tag(16), 6u);
        CHECK_EQ(s.tag(17), 60u);
        CHECK_EQ(s.tag(46), 1u);
        CHECK_EQ(s.tag(3), 30u);
        CHECK_EQ(s.tag(4), 20u);
        CHECK_EQ(s.tag(5), 300u);
        CHECK_EQ(s.tag(6), 200u);
        // This requester does not know of outlines: the hook does.
        const auto shown = [&](const char* name) {
            return call_hook(s.boopsi(), s.tag(49), requester, attr(s, name, 10)) != 0;
        };
        CHECK(shown("serif.font"));
        CHECK(!shown("topaz.font"));
        CHECK(!shown(nullptr));
        s.r.put32(requester + 8, s.str("Serif.font"));
        s.r.put16(requester + 12, 24);
        s.r.put8(requester + 14, 1);
        s.r.put8(requester + 15, 0x62);
        s.r.put8(requester + 16, 5);
        s.r.put8(requester + 17, 6);
        s.r.put8(requester + 18, 1);
        s.r.put16(requester + 24, 0xFFFF);
        return true;
    };
    CHECK_EQ(s.send(object, {GFONT_REQUEST, s.window}), 1u);
    u32 font = s.get(object, GETFONT_TextAttr);
    CHECK(s.text(s.r.get32(font)) == "Serif.font");
    CHECK_EQ(s.r.get16(font + 4), 24u);
    CHECK_EQ(s.r.get8(font + 6), 1u);
    CHECK_EQ(s.r.get8(font + 7), 0x62u);
    CHECK_EQ(s.get(object, GETFONT_FrontPen), 5u);
    CHECK_EQ(s.get(object, GETFONT_BackPen), 6u);
    CHECK_EQ(s.get(object, GETFONT_DrawMode), 1u);
    CHECK_EQ(s.get(object, GETFONT_CharSet), 0u);
    // A program cuts the name in place.
    s.r.put8(s.r.get32(font) + 5, 0);
    font = s.get(object, GETFONT_TextAttr);
    CHECK(s.text(s.r.get32(font)) == "Serif.font");
    CHECK_EQ(s.get(s.font(), GETFONT_TextAttr), 0u);
    CHECK_EQ(s.get(s.font({{GETFONT_TextAttr, 0}}), GETFONT_TextAttr), 0u);
}

void a_newer_requester_knows_outlines_and_character_sets() {
    AslRig s(8, 47);
    s.offer(s.asl);
    const u32 object = s.font({{GETFONT_OTagOnly, 1}, {GETFONT_DoCharSet, 1}});
    s.user = [&](u32 requester) {
        CHECK(!s.has(49));
        CHECK(!s.has(134));
        CHECK(!s.has(10));
        CHECK_EQ(s.tag(136), 1u);
        CHECK_EQ(s.tag(135), 1u);
        const u32 name = s.str("a.font");
        s.r.put32(requester + 8, name);
        s.r.put32(requester + 32, name);
        s.r.put8(requester + 38, 0x80);
        s.r.put32(requester + 40, s.list({{0x80000003, 111}}));
        return true;
    };
    CHECK_EQ(s.send(object, {GFONT_REQUEST, 0}), 1u);
    CHECK_EQ(s.get(object, GETFONT_CharSet), 111u);
}

void a_mode_is_chosen() {
    AslRig s;
    s.offer(s.asl);
    const u32 object = s.mode({{GETSCREENMODE_DisplayID, 0x8000},
                               {GETSCREENMODE_MinDepth, 0},
                               {GETSCREENMODE_MaxDepth, 32}});
    CHECK_EQ(s.get(object, GETSCREENMODE_DisplayID), 0x8000u);
    s.user = [&](u32 requester) {
        CHECK_EQ(s.type, 2u);
        CHECK_EQ(s.tag(100), 0x8000u);
        CHECK_EQ(s.tag(101), 640u);
        CHECK_EQ(s.tag(102), 200u);
        CHECK_EQ(s.tag(103), 2u);
        CHECK_EQ(s.tag(104), 1u);
        CHECK_EQ(s.tag(105), 1u);
        CHECK_EQ(s.tag(114), 0x20u);
        CHECK_EQ(s.tag(120), 0u);
        CHECK_EQ(s.tag(121), 32u);
        CHECK(!s.has(3) && !s.has(122) && !s.has(123));
        s.r.put32(requester, 0x50031000);
        s.r.put32(requester + 4, 800);
        s.r.put32(requester + 8, 600);
        s.r.put16(requester + 12, 24);
        s.r.put16(requester + 14, 2);
        s.r.put16(requester + 16, 0);
        s.r.put16(requester + 26, 40);
        s.r.put16(requester + 36, 41);
        return true;
    };
    CHECK_EQ(s.send(object, {GSM_REQUEST, 0}), 1u);
    CHECK_EQ(s.get(object, GETSCREENMODE_DisplayID), 0x50031000u);
    CHECK_EQ(s.get(object, GETSCREENMODE_DisplayWidth), 800u);
    CHECK_EQ(s.get(object, GETSCREENMODE_DisplayHeight), 600u);
    CHECK_EQ(s.get(object, GETSCREENMODE_DisplayDepth), 24u);
    CHECK_EQ(s.get(object, GETSCREENMODE_OverscanType), 2u);
    CHECK_EQ(s.get(object, GETSCREENMODE_AutoScroll), 0u);
    CHECK_EQ(s.get(object, GETSCREENMODE_LeftEdge), 40u);
    CHECK_EQ(s.get(object, GETSCREENMODE_InfoLeftEdge), 41u);
}

// --- the user ----------------------------------------------------------------

void the_button_tells_the_program() {
    AslRig s;
    const u32 object = s.file({{GETFILE_ReadOnly, 1}, {GETFILE_File, s.str("a")}});
    s.show(object);
    i32 x = 0;
    i32 y = 0;
    s.button_place(object, x, y);
    const std::vector<u8> before = s.picture();
    s.press(x, y);
    CHECK(s.picture() != before);
    CHECK_EQ(s.next().cls, 0u);
    s.pointer(x - 60, y, true, false, false);
    CHECK(s.picture() == before);
    s.pointer(x, y, true, false, false);
    s.release(x, y);
    CHECK(s.picture() == before);
    AslRig::Message m = s.next();
    CHECK_EQ(m.cls, IDCMP_GADGETUP);
    CHECK_EQ(m.id, kId);
    CHECK_EQ(m.code, kId);
    // Let go beside it, and pressed where there is only text.
    s.press(x, y);
    s.release(x, y + 60);
    s.middle(object, x, y);
    s.press(x, y);
    s.release(x, y);
    CHECK_EQ(s.next().cls, 0u);
    CHECK(s.picture() == before);
    s.set(object, {{GA_Disabled, 1}});
    s.button_place(object, x, y);
    s.press(x, y);
    s.release(x, y);
    CHECK_EQ(s.next().cls, 0u);
    s.set(object, {{GA_Disabled, 0}, {GA_ReadOnly, 1}});
    CHECK_EQ(s.get(object, GA_ReadOnly), 1u);
    s.press(x, y);
    s.release(x, y);
    CHECK_EQ(s.next().cls, 0u);
}

void a_file_is_typed() {
    AslRig s;
    const u32 object = s.file({{GETFILE_FullFile, s.str("RAM:a")},
                               {GETFILE_FullFileExpand, 0},
                               {ICA_TARGET, ICTARGET_IDCMP}});
    s.show(object);
    i32 x = 0;
    i32 y = 0;
    s.middle(object, x, y);
    s.press(x, y);
    s.release(x, y);
    s.type_text("bc");
    CHECK_EQ(s.next().cls, 0u);
    CHECK(s.string(object, GETFILE_File) == "a");
    s.press_key(0x44);
    AslRig::Message update = s.next();
    AslRig::Message up = s.next();
    if (update.cls == IDCMP_GADGETUP) {
        std::swap(update, up);
    }
    CHECK_EQ(up.cls, IDCMP_GADGETUP);
    CHECK_EQ(up.id, kId);
    CHECK_EQ(up.code, 0u);
    CHECK_EQ(update.cls, IDCMP_IDCMPUPDATE);
    CHECK_EQ(update.tag(GA_ID), kId);
    CHECK(s.text(update.tag(GETFILE_FullFile)) == "RAM:abc");
    CHECK(s.text(update.tag(GETFILE_File)) == "abc");
    CHECK(s.string(object, GETFILE_File) == "abc");
    CHECK(s.string(object, GETFILE_Drawer) == "RAM:");

    // Escape puts it back, and so does undoing; nothing is told.
    s.click(object);
    s.type_text("x");
    s.press_key(0x45);
    CHECK(s.string(object, GETFILE_File) == "abc");
    s.click(object);
    s.press_key(0x32, 0x80);  // right Amiga and X
    s.press_key(0x10, 0x80);  // and Q
    s.press_key(0x44);
    CHECK(s.string(object, GETFILE_File) == "abc");
    while (s.next().cls != 0) {
    }

    // What the program sets meanwhile does not take the text from the user.
    s.click(object);
    s.type_text("x");
    s.set(object, {{GETFILE_File, s.str("other")}});
    s.press_key(0x41);
    s.press_key(0x44);
    CHECK(s.string(object, GETFILE_File) == "abc");
    while (s.next().cls != 0) {
    }

    // The cursor: to the start, a word on, and what is before it goes.
    s.click(object);
    s.press_key(0x4F, 1);
    s.press_key(0x46);
    s.press_key(0x4E, 1);
    s.press_key(0x41);
    s.press_key(0x44);
    CHECK(s.string(object, GETFILE_FullFile) == "AM:ab");
    while (s.next().cls != 0) {
    }

    // What was typed counts when the user clicks elsewhere, or goes on with
    // the tabulator; his click does what it does there.
    s.click(object);
    s.type_text("m");
    s.press(20, 110);
    s.release(20, 110);
    CHECK(s.string(object, GETFILE_File) == "abm");
    s.click(object);
    s.type_text("a");
    s.press_key(0x42);
    CHECK(s.string(object, GETFILE_File) == "abma");
    while (s.next().cls != 0) {
    }

    // From the field straight to the button.
    s.click(object);
    s.type_text("r");
    s.button_place(object, x, y);
    s.press(x, y);
    s.release(x, y);
    bool told = false;
    for (AslRig::Message m = s.next(); m.cls != 0; m = s.next()) {
        told = told || (m.cls == IDCMP_GADGETUP && m.code == kId);
    }
    CHECK(told);
    CHECK(s.string(object, GETFILE_File) == "abmar");

    // A part of it is marked with the mouse and typed over.
    s.set(object, {{GETFILE_FullFile, s.str("aaaa")}});
    s.middle(object, x, y);
    s.press(s.left(object) + 2, y);
    s.pointer(x, y, true, false, false);
    s.release(x, y);
    s.type_text("b");
    s.press_key(0x44);
    CHECK(s.string(object, GETFILE_FullFile) == "b");
}

void parts_of_the_name_are_typed() {
    AslRig s;
    const u32 object = s.file({{GETFILE_Drawer, s.str("RAM:")},
                               {GETFILE_File, s.str("a")},
                               {GETFILE_FilePartOnly, 1},
                               {GETFILE_FullFileExpand, 0}});
    s.show(object);
    s.click(object);
    s.type_text("b");
    s.press_key(0x44);
    CHECK(s.string(object, GETFILE_FullFile) == "RAM:ab");
    s.set(object, {{GETFILE_DrawersOnly, 1}});
    s.click(object);
    s.type_text("c/a");
    s.press_key(0x44);
    CHECK(s.string(object, GETFILE_Drawer) == "RAM:c/a");
    CHECK(s.string(object, GETFILE_File) == "ab");
}

void the_keyboard_presses_the_button() {
    for (const bool typed : {false, true}) {
        AslRig s;
        const u32 object = s.file({{GETFILE_ReadOnly, typed ? 0u : 1u}});
        s.show(object);
        const std::vector<u8> before = s.picture();
        // The key of its label.
        s.key(0x23);
        s.key(0xA3);
        const AslRig::Message plain = s.next();
        CHECK_EQ(plain.cls, IDCMP_VANILLAKEY);  // this window has no active group
        CHECK_EQ(s.classes.layout.ActivateLayoutGadget(s.root, s.window, 0, object), 1u);
        CHECK(s.picture() != before);
        if (typed) {
            s.type_text("ab");
            s.press_key(0x44);
            CHECK(s.string(object, GETFILE_File) == "ab");
            CHECK_EQ(s.next().code, 0u);
        } else {
            s.press_key(0x40);
            const AslRig::Message m = s.next();
            CHECK_EQ(m.cls, IDCMP_GADGETUP);
            CHECK_EQ(m.code, kId);
            CHECK(s.picture() == before);
        }
    }
}

void changes_show_in_the_window() {
    AslRig s;
    const u32 object = s.font({{GETFONT_TextAttr, attr(s, "aa.font", 8)}});
    s.show(object);
    const std::vector<u8> before = s.picture();
    const u32 info = s.r.intuition.make_gadget_info(s.window);
    s.set(object, {{GETFONT_TextAttr, attr(s, "aa.font", 9)}}, info);
    const std::vector<u8> after = s.picture();
    CHECK(after != before);
    s.set(object, {{GETFONT_TextAttr, attr(s, "aa.font", 8)}}, info);
    CHECK(s.picture() == before);
    s.r.intuition.free_gadget_info(info);
    // So does what the user chose.
    s.offer(s.asl);
    s.user = [&](u32 requester) {
        s.r.put32(requester + 8, s.str("aa.font"));
        s.r.put16(requester + 12, 9);
        return true;
    };
    CHECK_EQ(s.send(object, {GFONT_REQUEST, s.window}), 1u);
    CHECK(s.picture() == after);
}

void a_string_names_the_key() {
    AslRig s;
    const u32 text = s.guest(0x103);
    // Its address ends in another character.
    const u32 at = (text & ~0xFFu) + 'K' + ('K' < (text & 0xFF) ? 0x100 : 0);
    s.r.str(at, "Qx");
    for (const u32 object : {s.file({{GA_ActivateKey, at}}), s.font({{GA_ActivateKey, at}}),
                             s.mode({{GA_ActivateKey, at}})}) {
        const auto hit = [&](char typed) {
            return s.send(object, {GM_KEYTEST, 0, 0, static_cast<u32>(typed)}) == GMR_GADGETHIT;
        };
        CHECK(hit('q'));
        CHECK(hit('Q'));
        CHECK(!hit('k'));
        CHECK(!hit('x'));
        s.set(object, {{GA_ActivateKey, 0}});
        CHECK(!hit('q'));
        CHECK(!hit('\0'));
    }
}

void the_domain_is_one_line() {
    AslRig s;
    for (const u32 object : {s.file(), s.font(), s.mode()}) {
        const auto domain = [&](u32 which) {
            const u32 msg = s.guest(28);
            s.r.put32(msg, GM_DOMAIN);
            s.r.put32(msg + gpd_Which, which);
            CHECK_EQ(s.boopsi().coerce_method(s.boopsi().class_of(object), object, msg), 1u);
            return std::pair{s.r.get16(msg + gpd_Domain + 4), s.r.get16(msg + gpd_Domain + 6)};
        };
        const auto least = domain(GDOMAIN_MINIMUM);
        const auto most = domain(GDOMAIN_MAXIMUM);
        CHECK(least.first >= 80 && least.first < 140);
        CHECK(least.second >= 12 && least.second < 24);
        CHECK(most.first > 1000);
        CHECK_EQ(most.second, least.second);
    }
}

// --- what goes wrong ---------------------------------------------------------

void the_object_goes_while_memory_is_found() {
    AslRig s;
    s.offer(s.asl);
    const std::string long_text(3000, 'x');
    const u32 title = s.str(long_text.c_str());
    const u32 named = attr(s, long_text.c_str(), 13);
    for (const bool font : {false, true}) {
        const u32 object =
            font ? s.font({{GETFONT_TextAttr, named}}) : s.file({{GETFILE_TitleText, title}});
        PatchedAlloc alloc(s, 3000, [&] { s.boopsi().dispose_object(object); });
        s.send(object, {font ? GFONT_REQUEST : GFILE_REQUEST, 0});
        CHECK(alloc.ran);
        CHECK_EQ(s.requesters, 0u);
    }
}

void the_object_goes_while_its_requester_is_open() {
    AslRig s;
    s.offer(s.asl);
    u32 object = 0;
    s.user = [&](u32 requester) {
        s.r.put32(requester + 4, s.str("a"));
        s.boopsi().dispose_object(object);
        return true;
    };
    object = s.file({{GETFILE_File, s.str("x")}});
    CHECK_EQ(s.send(object, {GFILE_REQUEST, 0}), 0u);
    object = s.font({{GETFONT_TextAttr, attr(s, "x.font", 8)}});
    CHECK_EQ(s.send(object, {GFONT_REQUEST, 0}), 0u);
    object = s.mode();
    CHECK_EQ(s.send(object, {GSM_REQUEST, 0}), 0u);
    CHECK_EQ(s.requesters, 0u);
    CHECK_EQ(s.asl.opens(), 0u);

    // Its window closes meanwhile.
    s.open_window(200, 100, kIdcmp);
    object = s.file();
    s.user = [&](u32 requester) {
        s.r.put32(requester + 4, s.str("a"));
        s.r.intuition.close_window(s.window);
        return true;
    };
    CHECK_EQ(s.send(object, {GFILE_REQUEST, s.window}), 1u);
}

// A program's own Text() types into the field it draws for.
void a_font_function_changes_the_text() {
    AslRig s;
    const u32 object = s.file({{GETFILE_File, s.str("abc")}, {GETFILE_FilePartOnly, 1}});
    s.show(object);
    i32 x = 0;
    i32 y = 0;
    s.middle(object, x, y);
    s.press(s.left(object) + s.width(object) / 2, y);
    s.release(s.left(object) + s.width(object) / 2, y);
    s.press_key(0x4E, 1);
    bool typed = false;
    GuestFunction text(s, "text", [&](u32, u32, u32) {
        if (!std::exchange(typed, true)) {
            s.type_text("x");
            s.press_key(0x41);
            s.press_key(0x41);
            s.type_text("m");
        }
        return 0u;
    });
    const u32 graphics = s.r.graphics.graphics_base();
    u32 before = 0;
    CHECK(s.r.exec.call_library(s.r.exec.exec_base(), exec_lvo::SetFunction,
                                {.d = {text.code()}, .a = {0u - graphics_lvo::Text, graphics}},
                                before));
    const u32 info = s.r.intuition.make_gadget_info(s.window);
    s.set(object, {{GA_ReadOnly, 0}}, info);
    s.r.intuition.free_gadget_info(info);
    CHECK(typed);
    s.press_key(0x44);
    CHECK(s.string(object, GETFILE_File) == "abm");
}

void a_target_disposes_of_what_told_it() {
    AslRig s;
    s.offer(s.asl);
    u32 object = 0;
    s.user = [&](u32 requester) {
        s.r.put32(requester + 4, s.str("a"));
        return true;
    };
    struct Watch {
        AslRig& s;
        u32& object;
    } watch{s, object};
    const u32 cl = s.boopsi().make_native_class(
        "disposer", s.boopsi().find_class_named("rootclass"), 0,
        [](void* ctx, u32 c, u32 o, u32 msg) {
            Watch& w = *static_cast<Watch*>(ctx);
            if (w.s.r.get32(msg) == OM_UPDATE) {
                w.s.boopsi().dispose_object(w.object);
                return 0u;
            }
            return w.s.boopsi().call_super(c, o, msg);
        },
        &watch);
    const u32 disposer = s.make(cl, {});
    object = s.make(s.watched(s.classes.files.GETFILE_GetClass(), "myfile"),
                    {{ICA_TARGET, disposer}});
    CHECK_EQ(s.send(object, {GFILE_REQUEST, 0}), 1u);
    CHECK(s.is_gone(object));
    CHECK_EQ(s.requesters, 0u);
}

void bad_pointers_are_harmless() {
    AslRig s;
    s.offer(s.asl);
    s.user = [&](u32 requester) {
        s.r.put32(requester + 4, kNowhere);
        s.r.put32(requester + 8, kNowhere);
        s.r.put32(requester + 32, 0xFFFFFFFF);
        s.r.put32(requester + 36, kNowhere);
        return true;
    };
    const u32 file = s.file({{GETFILE_File, s.str("x")}, {GETFILE_DoMultiSelect, 1}});
    s.set(file, {{GETFILE_File, kNowhere}});
    CHECK(s.string(file, GETFILE_File) == "x");
    s.send(file, {GFILE_REQUEST, kNowhere});
    const u32 font = s.font();
    s.set(font, {{GETFONT_TextAttr, kNowhere}});
    s.send(font, {GFONT_REQUEST, 0});
    // A list of modes that never ends.
    const u32 list = s.guest(16);
    const u32 node = s.guest(64);
    s.r.put32(list, node);
    s.r.put32(node, node);
    const u32 mode = s.mode({{GETSCREENMODE_CustomSMList, list}});
    s.set(mode, {{GETSCREENMODE_CustomSMList, kNowhere}});
    s.send(mode, {GSM_REQUEST, 0});
    CHECK_EQ(s.requesters, 0u);
}

void they_do_without_memory() {
    AslRig s;
    s.offer(s.asl);
    s.user = [&](u32 requester) {
        s.r.put32(requester + 4, s.r.get32(requester + 52));
        return true;
    };
    const u32 tags = s.list({{GETFILE_FullFile, s.str("RAM:a")},
                             {GETFILE_TitleText, s.str("title")},
                             {GETFILE_LBNodeStruct, 0}});
    const u32 cl = s.classes.files.GETFILE_GetClass();
    u32 object = 0;
    for (u32 allowed = 0; allowed < 60; ++allowed) {
        const FailingMemory few(allowed);
        const u32 made = s.boopsi().new_object(cl, 0, tags);
        if (made != 0) {
            s.boopsi().send(cl, made, std::initializer_list<u32>{GFILE_REQUEST, 0}.begin(), 2);
            s.boopsi().dispose_object(made);
        }
        object = made;
    }
    CHECK(object != 0);
    CHECK_EQ(s.requesters, 0u);
    CHECK_EQ(s.asl.opens(), 0u);
}

// --- subclasses and looks ----------------------------------------------------

void classes_made_from_them_work() {
    AslRig s;
    const u32 mine = s.watched(s.classes.files.GETFILE_GetClass(), "myfile");
    const u32 object = s.make(mine, {{GA_ID, 3}, {GA_RelVerify, 1}, {GETFILE_File, s.str("a")}});
    CHECK(s.string(object, GETFILE_File) == "a");
    s.show(object);
    i32 x = 0;
    i32 y = 0;
    s.button_place(object, x, y);
    s.press(x, y);
    s.release(x, y);
    CHECK_EQ(s.next().id, 3u);
    s.set(s.root, {{LAYOUT_RemoveChild, object}});
    CHECK(s.is_gone(object));
}

void every_theme_draws_them() {
    constexpr std::pair<chrome::Theme, const char*> kThemes[] = {
        {chrome::Theme::Workbench31, "workbench"},
        {chrome::Theme::Hombre, "hombre"},
        {chrome::Theme::OS4, "os4"},
        {chrome::Theme::Elementary, "elementary"}};
    for (const u32 depth : {2u, 8u}) {
        std::vector<std::vector<u8>> seen;
        for (const auto& [theme, name] : kThemes) {
            chrome::set_theme(theme);
            AslRig s(depth);
            const u32 typed = s.file({{GETFILE_FullFile, s.str("Work:Downloads/page.html")}});
            const u32 root = s.column(
                {{LAYOUT_SpaceOuter, 1},
                 {LAYOUT_AddChild, typed},
                 {CHILD_Label, s.label("_File")},
                 {LAYOUT_AddChild,
                  s.file({{GETFILE_ReadOnly, 1},
                          {GETFILE_DrawersOnly, 1},
                          {GETFILE_Drawer, s.str("RAM:Clipboards")}})},
                 {CHILD_Label, s.label("Chosen")},
                 {LAYOUT_AddChild, s.font({{GETFONT_TextAttr, attr(s, "CGTimes.font", 14)}})},
                 {CHILD_Label, s.label("F_ont")},
                 {LAYOUT_AddChild, s.mode({{GETSCREENMODE_DisplayID, 0x8000}})},
                 {CHILD_Label, s.label("_Mode")},
                 {LAYOUT_AddChild,
                  s.file({{GETFILE_File, s.str("not now")}, {GA_Disabled, 1}})},
                 {CHILD_Label, s.label("Off")},
                 {LAYOUT_AddChild, s.font({{GETFONT_TextAttr, attr(s, "topaz.font", 8)},
                                           {GA_Disabled, 1}})},
                 {CHILD_Label, s.label("Off too")}});
            s.open_window(300, 170, kIdcmp);
            s.attach(root);
            s.click(typed);
            s.save((std::string("requesters_") + name + std::to_string(depth)).c_str());
            seen.push_back(s.picture());
        }
        CHECK((seen[0] == seen[1]) == (depth == 2));
        CHECK((seen[1] == seen[2]) == (depth == 2));
    }
    chrome::set_theme(chrome::kDefaultTheme);
}

}

int main() {
    a_file_is_chosen();
    without_a_requester_nothing_changes();
    a_full_name_is_taken_apart();
    many_files_make_a_list();
    rows_of_the_list_browser();
    a_font_is_chosen();
    a_newer_requester_knows_outlines_and_character_sets();
    a_mode_is_chosen();
    the_button_tells_the_program();
    a_file_is_typed();
    parts_of_the_name_are_typed();
    the_keyboard_presses_the_button();
    changes_show_in_the_window();
    a_string_names_the_key();
    the_domain_is_one_line();
    the_object_goes_while_memory_is_found();
    the_object_goes_while_its_requester_is_open();
    a_font_function_changes_the_text();
    a_target_disposes_of_what_told_it();
    bad_pointers_are_harmless();
    they_do_without_memory();
    classes_made_from_them_work();
    every_theme_draws_them();
    return check::finish("test_requester_gadgets");
}
