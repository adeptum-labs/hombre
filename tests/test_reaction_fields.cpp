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

// string.gadget and integer.gadget: what is typed, marked, copied and taken
// back, what the program hears of it and may do with a hook, and what stays
// safe when objects go away, buffers are written over or memory runs out.

#include "form_rig.hpp"

#include <cmath>

using namespace reaction_test;

namespace {

u32 line(FormRig& s, TagList tags = {}) {
    tags.insert(tags.begin(), {{GA_ID, 7}, {GA_RelVerify, 1}, {GA_TabCycle, 1},
                               {ICA_TARGET, ICTARGET_IDCMP}});
    return s.make(s.classes.string.STRING_GetClass(), tags);
}

u32 number(FormRig& s, TagList tags = {}) {
    tags.insert(tags.begin(), {{GA_ID, 8}, {GA_RelVerify, 1}, {GA_TabCycle, 1},
                               {ICA_TARGET, ICTARGET_IDCMP}});
    return s.make(s.classes.integer.INTEGER_GetClass(), tags);
}

void activate(FormRig& s, u32 root, u32 object) {
    CHECK(s.classes.layout.ActivateLayoutGadget(root, s.window, 0, object));
}

void a_text_is_set_and_told() {
    FormRig s;
    const u32 f = line(s);
    CHECK(s.text(f).empty());
    CHECK_EQ(s.get(f, STRINGA_MaxChars), 128u);
    CHECK_EQ(s.get(f, STRINGA_MinVisible), 4u);
    CHECK_EQ(s.get(f, STRINGA_AllowMarking), 1u);
    CHECK_EQ(s.get(f, STRINGA_Mark), 0xFFFFFFFFu);
    CHECK_EQ(s.set(f, {{STRINGA_TextVal, s.str("Hello there")}}), 1u);
    CHECK(s.text(f) == "Hello there");
    CHECK_EQ(s.set(f, {{STRINGA_Mark, 6u << 16 | 9}}), 1u);
    CHECK_EQ(s.get(f, STRINGA_Mark), 6u << 16 | 9u);
    CHECK_EQ(s.get(f, STRINGA_BufferPos), 9u);
    s.set(f, {{STRINGA_Mark, 0xFFFFFFFF}});
    CHECK_EQ(s.get(f, STRINGA_Mark), 0xFFFFFFFFu);
    s.set(f, {{STRINGA_BufferPos, 3}, {STRINGA_TextVal, 0}});
    CHECK(s.text(f).empty());
    CHECK_EQ(s.get(f, STRINGA_BufferPos), 0u);
    const u32 info = s.r.get32(f + gg_SpecialInfo);
    s.set(f, {{STRINGA_TextVal, s.str("abc")}});
    CHECK_EQ(s.r.get16(info + si_NumChars), 3u);
    CHECK(s.text_at(s.r.get32(info + si_Buffer)) == "abc");
    // A number in a string's field.
    const u32 n = line(s, {{STRINGA_LongVal, 0u - 42}});
    CHECK(s.text(n) == "-42");
    CHECK_EQ(s.get(n, STRINGA_LongVal), 0u - 42);
    // The most characters, with the NUL.
    const u32 small = line(s, {{STRINGA_MaxChars, 5}, {STRINGA_TextVal, s.str("abcdefgh")}});
    CHECK(s.text(small) == "abcd");
    // The cursor begins where the program says, and at the end otherwise.
    const u32 placed = line(s, {{STRINGA_BufferPos, 2}, {STRINGA_TextVal, s.str("abcdef")}});
    CHECK_EQ(s.get(placed, STRINGA_BufferPos), 2u);
    const u32 ended = line(s, {{STRINGA_TextVal, s.str("abcdef")}});
    CHECK_EQ(s.get(ended, STRINGA_BufferPos), 6u);
}

void a_buffer_of_the_program_is_used() {
    FormRig s;
    const u32 buffer = s.guest(2000);
    s.r.str(buffer, "http://");
    const u32 f = line(s, {{STRINGA_MaxChars, 2000}, {STRINGA_Buffer, buffer}});
    CHECK_EQ(s.get(f, STRINGA_TextVal), buffer);
    CHECK(s.text(f) == "http://");
    const u32 root = s.show({f});
    activate(s, root, f);
    s.type("abc");
    CHECK(s.text_at(buffer) == "http://abc");
    s.tap(kKeyReturn);
    // What the program writes there itself is taken at the next drawing.
    s.r.str(buffer, "other");
    s.r.intuition.refresh_glist(root, s.window, 1);
    activate(s, root, f);
    s.tap(kKeyEnd);
    s.type("s");
    CHECK(s.text(f) == "others");
}

// Buffers for no more than the closing NUL, among memory of the program's.
void a_field_of_no_characters_keeps_to_its_buffers() {
    FormRig s;
    constexpr u32 kRoom = 64;
    const u32 room = s.guest(3 * kRoom);
    TestHook hook(s, "nohook", [](u32, u32) { return 0u; });
    for (const u32 asks : {0u, hook.at}) {
        for (u32 i = 0; i < 3 * kRoom; ++i) {
            s.r.put8(room + i, i % kRoom == 0 ? 0 : 0x55);
        }
        const u32 text = line(s, {{STRINGA_MaxChars, 1}, {STRINGA_EditHook, asks},
                                  {STRINGA_Buffer, room}, {STRINGA_UndoBuffer, room + kRoom},
                                  {STRINGA_WorkBuffer, room + 2 * kRoom},
                                  {STRINGA_TextVal, s.str("too long")}});
        const u32 digits = number(s, {{INTEGER_MaxChars, 0}, {INTEGER_Number, 1234},
                                      {STRINGA_EditHook, asks},
                                      {STRINGA_Buffer, room}, {STRINGA_UndoBuffer, room + kRoom},
                                      {STRINGA_WorkBuffer, room + 2 * kRoom}});
        const u32 root = s.show({text, digits});
        for (const u32 field : {text, digits}) {
            activate(s, root, field);
            s.type("12");
            s.tap(kKeyReturn);
        }
        CHECK(s.text(text).empty());
        for (u32 i = 0; i < 3 * kRoom; ++i) {
            CHECK_EQ(s.r.get8(room + i), i % kRoom == 0 ? 0u : 0x55u);
        }
        s.r.intuition.close_window(s.window);
    }
    CHECK(hook.calls != 0);
}

void keys_edit_the_text() {
    FormRig s;
    const u32 f = line(s);
    const u32 root = s.show({f});
    activate(s, root, f);
    s.type("One two three");
    CHECK(s.text(f) == "One two three");
    s.tap(kKeyLeft);
    s.tap(kKeyBackspace);
    CHECK(s.text(f) == "One two thre");
    s.tap(kKeyLeft, kAlt);
    s.tap(kKeyLeft, kAlt);
    s.type("x");
    CHECK(s.text(f) == "One xtwo thre");
    s.tap(kKeyBackspace, kShift);
    CHECK(s.text(f) == "two thre");
    s.tap(kKeyRight);
    s.tap(kKeyRight);
    s.tap(kKeyRight);
    s.tap(kKeyDelete, kShift);
    CHECK(s.text(f) == "two");
    s.tap(kKeyLeft, kShift);
    s.type("a");
    CHECK(s.text(f) == "atwo");
    s.tap(kKeyRight, kCtrl);
    s.type("z");
    CHECK(s.text(f) == "atwoz");
    s.tap(kKeyHome);
    s.tap(kKeyDelete);
    CHECK(s.text(f) == "twoz");
    CHECK_EQ(s.get(f, STRINGA_BufferPos), 0u);
    // Marked with the keys, and typed over.
    s.tap(kKeyRight, kShift | kCtrl);
    s.tap(kKeyRight, kShift | kCtrl);
    CHECK_EQ(s.get(f, STRINGA_Mark), 0u << 16 | 2u);
    s.type("k");
    CHECK(s.text(f) == "koz");
    // Undone, made again, and all given back.
    s.command('z');
    CHECK(s.text(f) == "twoz");
    s.command('y');
    CHECK(s.text(f) == "koz");
    s.command('q');
    CHECK(s.text(f).empty());
    CHECK_EQ(s.count(s.all(), IDCMP_GADGETUP), 0u);
}

void what_is_marked_is_copied() {
    FormRig s;
    const u32 f = line(s, {{STRINGA_TextVal, s.str("alpha beta")}});
    const u32 g = line(s);
    const u32 secret = line(s, {{STRINGA_HookType, SHK_PASSWORD}, {STRINGA_TextVal, s.str("key")}});
    const u32 root = s.show({f, g, secret});
    activate(s, root, f);
    s.tap(kKeyLeft, kAlt | kShift);
    s.command('c');
    CHECK(s.text(f) == "alpha beta");
    s.command('x');
    CHECK(s.text(f) == "alpha ");
    activate(s, root, g);
    s.command('v');
    s.command('v');
    CHECK(s.text(g) == "betabeta");
    activate(s, root, secret);
    s.command('a');
    s.command('c');
    activate(s, root, g);
    s.command('a');
    s.command('v');
    CHECK(s.text(g) == "beta");
    // Nothing marked: nothing cut.
    s.command('x');
    CHECK(s.text(g) == "beta");
    s.set(g, {{STRINGA_AllowMarking, 0}});
    s.command('a');
    CHECK_EQ(s.get(g, STRINGA_Mark), 0xFFFFFFFFu);
}

void a_clip_is_an_iff_text() {
    Chars text;
    const u8 chars[] = {'a', 'b', 'c'};
    CHECK(text.copy(chars, 3));
    Chars bytes;
    CHECK(Clip::make_clip(text, bytes));
    CHECK_EQ(bytes.size(), 24u);
    CHECK(std::memcmp(bytes.data(), "FORM\0\0\0\x10" "FTXTCHRS\0\0\0\3abc\0", 24) == 0);
    Chars back;
    CHECK(Clip::read_clip(bytes.data(), bytes.size(), back));
    CHECK(back == text);
    // Two chunks, another between them, and one that says it is longer.
    const u8 two[] = "FORM\0\0\0\x30" "FTXTCHRS\0\0\0\1a\0FONS\0\0\0\2xxCHRS\xFF\xFF\xFF\xFF" "bc";
    CHECK(Clip::read_clip(two, sizeof two - 1, back));
    CHECK(back == text);
    CHECK(!Clip::read_clip(two, 11, back));
    const u8 other[] = "FORM\0\0\0\x04ILBM";
    CHECK(!Clip::read_clip(other, sizeof other - 1, back));
}

void the_pointer_places_and_marks() {
    FormRig s;
    const u32 f = line(s, {{STRINGA_TextVal, s.str("alpha beta gamma")}});
    const u32 g = s.button("Other", 9);
    s.show({f, g});
    const i32 y = s.height(f) / 2;
    s.click_in(f, 2, y);
    CHECK_EQ(s.get(f, STRINGA_BufferPos), 0u);
    s.click_in(f, s.width(f) - 4, y);
    CHECK_EQ(s.get(f, STRINGA_BufferPos), 16u);
    // Eight pixels a character.
    s.click_in(f, 8 * 8, y);
    const u32 at = s.get(f, STRINGA_BufferPos);
    CHECK(at >= 6 && at <= 8);
    s.press(s.left(f) + 8 * 8, s.top(f) + y);
    s.release(s.left(f) + 8 * 8, s.top(f) + y);
    CHECK_EQ(s.get(f, STRINGA_Mark), 6u << 16 | 10u);
    s.press(s.left(f) + 8 * 8, s.top(f) + y);
    s.release(s.left(f) + 8 * 8, s.top(f) + y);
    CHECK_EQ(s.get(f, STRINGA_Mark), 16u);
    s.press(s.left(f) + 8 * 8, s.top(f) + y);
    s.release(s.left(f) + 8 * 8, s.top(f) + y);
    CHECK_EQ(s.get(f, STRINGA_Mark), 0xFFFFFFFFu);
    // Dragged over.
    s.press_in(f, 2, y);
    s.pointer(s.left(f) + 5 * 8 + 5, s.top(f) + y, true, false, false);
    s.release(s.left(f) + 5 * 8 + 5, s.top(f) + y);
    CHECK_EQ(s.get(f, STRINGA_Mark), 5u);
    s.pointer(s.left(f) + 100, s.top(f) + y, false, false, false);
    CHECK_EQ(s.get(f, STRINGA_Mark), 5u);
    (void)s.all();
    // A press on another gadget ends the editing and works there.
    s.type("X");
    s.click(g);
    const auto told = s.all();
    ReactionRig::Message m;
    CHECK_EQ(s.count(told, IDCMP_IDCMPUPDATE, &m), 1u);
    CHECK_EQ(m.tag(GA_ID), 7u);
    CHECK(s.text_at(m.tag(STRINGA_TextVal)) == "X beta gamma");
    CHECK_EQ(s.count(told, IDCMP_GADGETUP, &m), 1u);
    CHECK_EQ(m.id, 9u);
}

void return_and_tab_end_it() {
    FormRig s;
    const u32 f = line(s);
    const u32 g = line(s, {{GA_ID, 17}});
    const u32 root = s.show({f, g});
    activate(s, root, f);
    s.type("a");
    CHECK_EQ(s.all().size(), 0u);
    s.tap(kKeyReturn);
    std::vector<ReactionRig::Message> told = s.all();
    ReactionRig::Message m;
    CHECK_EQ(s.count(told, IDCMP_GADGETUP, &m), 1u);
    CHECK_EQ(m.id, 7u);
    CHECK_EQ(m.code, 0u);
    CHECK_EQ(s.count(told, IDCMP_IDCMPUPDATE), 1u);
    // Nothing changed: the program hears that it ended, not of the text.
    activate(s, root, f);
    s.tap(kKeyReturn);
    told = s.all();
    CHECK_EQ(s.count(told, IDCMP_GADGETUP), 1u);
    CHECK_EQ(s.count(told, IDCMP_IDCMPUPDATE), 0u);
    activate(s, root, f);
    s.tap(kKeyTab);
    s.type("second");
    CHECK(s.text(g) == "second");
    s.tap(kKeyTab, kShift);
    s.type("b");
    CHECK(s.text(f) == "ab" || s.text(f) == "ba");
    s.tap(kKeyEscape);
    s.type("c");
    CHECK_EQ(s.text(f).size(), 2u);
    (void)s.all();
    // Help ends it where that was asked for.
    activate(s, root, f);
    s.tap(kKeyHelp);
    CHECK_EQ(s.count(s.all(), IDCMP_GADGETUP), 0u);
    s.set(f, {{STRINGA_ExitHelp, 1}});
    s.tap(kKeyHelp);
    CHECK_EQ(s.count(s.all(), IDCMP_GADGETUP, &m), 1u);
    CHECK_EQ(m.code, u32{kKeyHelp});
}

void changes_are_told_as_they_come() {
    FormRig s;
    const u32 f = line(s, {{STRINGA_InterimUpdates, 1}});
    const u32 root = s.show({f});
    activate(s, root, f);
    s.type("ab");
    CHECK_EQ(s.count(s.all(), IDCMP_IDCMPUPDATE), 2u);
    s.tap(kKeyLeft);
    CHECK_EQ(s.all().size(), 0u);
    s.tap(kKeyReturn);
    // The last one, which is not interim.
    CHECK_EQ(s.count(s.all(), IDCMP_IDCMPUPDATE), 1u);
}

void kinds_of_text_let_only_theirs_in() {
    const std::tuple<u32, const char*, const char*> kKinds[] = {
        {SHK_IPADDRESS, "192.x168.1.20", "192.168.1.20"},
        {SHK_FLOAT, "-1.5x.2", "-1.52"},
        {SHK_HEXIDECIMAL, "12gafz", "12af"},
        {SHK_UPPERCASE, "abC1", "ABC1"},
        {SHK_PASSWORD, "open", "open"},
        {SHK_CUSTOM, "a.1-", "a.1-"}};
    for (const auto& [kind, typed, wanted] : kKinds) {
        FormRig one;
        const u32 f = line(one, {{STRINGA_HookType, kind}});
        const u32 root = one.show({f});
        activate(one, root, f);
        one.type(typed);
        CHECK(one.text(f) == wanted);
        CHECK_EQ(one.get(f, STRINGA_HookType), kind);
    }
    FormRig s;
    const u32 key = line(s, {{STRINGA_HookType, SHK_HOTKEY}});
    const u32 root = s.show({key});
    activate(s, root, key);
    s.tap(0x23, kCtrl | kAlt);
    CHECK(s.text(key) == "control lalt f");
    s.tap(kKeyF10);
    CHECK(s.text(key) == "f10");
    s.tap(kKeyDelete, kCommand);
    CHECK(s.text(key) == "rcommand del");
}

void a_full_field_takes_what_replaces() {
    FormRig s;
    const u32 f = line(s, {{STRINGA_MaxChars, 5}, {STRINGA_TextVal, s.str("abcd")}});
    const u32 root = s.show({f});
    activate(s, root, f);
    s.type("x");
    CHECK(s.text(f) == "abcd");
    s.command('a');
    s.type("x");
    CHECK(s.text(f) == "x");
    s.set(f, {{STRINGA_TextVal, s.str("abcd")}, {STRINGA_ReplaceMode, 1}, {STRINGA_BufferPos, 1}});
    s.type("xy");
    CHECK(s.text(f) == "axyd");
    CHECK_EQ(s.get(f, STRINGA_ReplaceMode), 1u);
}

void a_hook_has_its_say() {
    FormRig s;
    u32 end = 0;
    TestHook hook(s, "edithook", [&](u32 work, u32 message) {
        if (s.r.get32(message) != SGH_KEY) {
            return 0u;
        }
        const u32 op = s.r.get16(work + sgw_EditOp);
        const u32 buffer = s.r.get32(work + sgw_WorkBuffer);
        if (op == EO_INSERTCHAR && s.r.get16(work + sgw_Code) == 'x') {
            // Not this one.
            s.r.put32(work + sgw_Actions, SGA_BEEP);
        } else if (op == EO_INSERTCHAR && s.r.get16(work + sgw_Code) == 'y') {
            s.r.str(buffer, "yes");
            s.r.put16(work + sgw_NumChars, 3);
            s.r.put16(work + sgw_BufferPos, 1);
        } else if (op == EO_INSERTCHAR && s.r.get16(work + sgw_Code) == '.') {
            s.r.put32(work + sgw_Actions, SGA_USE | SGA_END);
            s.r.put16(work + sgw_Code, 33);
        } else if (op == EO_ENTER) {
            end = s.r.get32(work + sgw_Actions);
        }
        return ~0u;
    });
    const u32 f = line(s, {{STRINGA_EditHook, hook.at}});
    const u32 root = s.show({f});
    activate(s, root, f);
    s.type("ax");
    CHECK(s.text(f) == "a");
    CHECK_EQ(hook.calls, 2u);
    s.type("y");
    CHECK(s.text(f) == "yes");
    CHECK_EQ(s.get(f, STRINGA_BufferPos), 1u);
    s.command('z');
    CHECK(s.text(f) == "a");
    s.type(".");
    ReactionRig::Message m;
    CHECK_EQ(s.count(s.all(), IDCMP_GADGETUP, &m), 1u);
    CHECK_EQ(m.code, 33u);
    CHECK(s.text(f) == "a.");
    activate(s, root, f);
    s.tap(kKeyReturn);
    CHECK_EQ(end, u32{SGA_USE | SGA_END});
    CHECK_EQ(s.count(s.all(), IDCMP_GADGETUP), 1u);
}

void a_hook_may_dispose_of_the_field() {
    FormRig s;
    u32 f = 0;
    TestHook hook(s, "edithook", [&](u32 work, u32) {
        s.r.put16(work + sgw_NumChars, 0xFFFF);
        s.boopsi().dispose_object(f);
        return ~0u;
    });
    f = line(s, {{STRINGA_EditHook, hook.at}});
    const u32 g = line(s);
    const u32 root = s.show({f, g});
    activate(s, root, f);
    s.type("abc");
    CHECK_EQ(hook.calls, 1u);
    activate(s, root, g);
    s.type("abc");
    CHECK(s.text(g) == "abc");
}

void a_disabled_or_read_only_field_is_left_alone() {
    FormRig s;
    const u32 f = line(s, {{GA_ReadOnly, 1}, {STRINGA_TextVal, 0}});
    const u32 g = line(s, {{GA_Disabled, 1}, {STRINGA_TextVal, s.str("off")}});
    const u32 n = number(s, {{GA_Disabled, 1}, {INTEGER_Number, 5}});
    const u32 root = s.show({f, g, n});
    const std::vector<u8> before = s.picture();
    for (const u32 object : {f, g, n}) {
        s.click(object);
        s.type("a1");
        (void)s.classes.layout.ActivateLayoutGadget(root, s.window, 0, object);
        s.type("a1");
        s.tap(kKeyReturn);
    }
    CHECK(s.text(f).empty());
    CHECK(s.text(g) == "off");
    CHECK_EQ(s.get(n, INTEGER_Number), 5u);
    CHECK_EQ(s.all().size(), 0u);
    CHECK(s.picture() == before);
    s.set(f, {{STRINGA_TextVal, s.str("A status")}});
    s.r.intuition.refresh_glist(root, s.window, 1);
    CHECK(s.picture() != before);
}

void a_long_text_scrolls() {
    FormRig s;
    const std::string words(400, 'w');
    const u32 f = line(s, {{STRINGA_MaxChars, 2000}, {STRINGA_TextVal, s.str(words.c_str())}});
    const u32 root = s.show({f});
    activate(s, root, f);
    CHECK(s.get(f, STRINGA_DispPos) > 300);
    s.tap(kKeyHome);
    CHECK_EQ(s.get(f, STRINGA_DispPos), 0u);
    // Held past the end, more is marked as time passes.
    s.press_in(f, 20, s.height(f) / 2);
    s.pointer(s.left(f) + s.width(f) + 20, s.top(f) + 4, true, false, false);
    const u32 at = s.get(f, STRINGA_BufferPos);
    s.ticks(5);
    CHECK(s.get(f, STRINGA_BufferPos) > at);
    s.release(s.left(f) + s.width(f) + 20, s.top(f) + 4);
    const u32 kept = s.get(f, STRINGA_BufferPos);
    s.ticks(5);
    CHECK_EQ(s.get(f, STRINGA_BufferPos), kept);
}

// --- numbers ----------------------------------------------------------------

void a_number_stays_in_its_range() {
    FormRig s;
    const u32 n = number(s);
    CHECK_EQ(s.get(n, INTEGER_Number), 0u);
    CHECK_EQ(s.get(n, INTEGER_MaxChars), 10u);
    CHECK_EQ(s.get(n, INTEGER_Arrows), 1u);
    CHECK_EQ(s.get(n, INTEGER_SkipVal), 1u);
    s.set(n, {{INTEGER_Minimum, 0u - 5}, {INTEGER_Maximum, 60}, {INTEGER_Number, 99}});
    CHECK_EQ(s.get(n, INTEGER_Number), 60u);
    s.set(n, {{INTEGER_Number, 0u - 70}});
    CHECK_EQ(s.get(n, INTEGER_Number), 0u - 5);
    CHECK_EQ(s.get(n, INTEGER_Minimum), 0u - 5);
    CHECK_EQ(s.get(n, INTEGER_Maximum), 60u);
    const u32 root = s.show({n});
    activate(s, root, n);
    s.command('a');
    s.type("x9y9");
    CHECK(s.text_at(s.get(n, STRINGA_Buffer)) == "99");
    s.tap(kKeyReturn);
    CHECK(s.text_at(s.get(n, STRINGA_Buffer)) == "60");
    const auto told = s.all();
    ReactionRig::Message m;
    CHECK_EQ(s.count(told, IDCMP_GADGETUP, &m), 1u);
    CHECK_EQ(m.code, 60u);
    CHECK_EQ(s.count(told, IDCMP_IDCMPUPDATE, &m), 1u);
    CHECK_EQ(m.tag(INTEGER_Number), 60u);
    activate(s, root, n);
    s.tap(kKeyDown);
    CHECK_EQ(s.get(n, INTEGER_Number), 59u);
    s.tap(kKeyUp);
    s.tap(kKeyUp);
    CHECK_EQ(s.get(n, INTEGER_Number), 60u);
}

void arrows_step_the_number() {
    FormRig s;
    const u32 n = number(s, {{INTEGER_Number, 10}, {INTEGER_Maximum, 40}, {INTEGER_Minimum, 0},
                             {INTEGER_SkipVal, 5}});
    s.show({n});
    const i32 y = s.height(n) / 2;
    const i32 more = s.width(n) - 8;
    const i32 less = s.width(n) - 24;
    const std::vector<u8> before = s.picture();
    s.press_in(n, more, y);
    CHECK_EQ(s.get(n, INTEGER_Number), 15u);
    CHECK(s.picture() != before);
    s.release(s.left(n) + more, s.top(n) + y);
    auto told = s.all();
    CHECK_EQ(s.count(told, IDCMP_GADGETUP), 1u);
    CHECK_EQ(s.count(told, IDCMP_IDCMPUPDATE), 2u);
    s.click_in(n, less, y);
    s.click_in(n, less, y);
    CHECK_EQ(s.get(n, INTEGER_Number), 5u);
    // Held, it goes on after a moment, up to the end.
    s.press_in(n, more, y);
    s.ticks(3);
    CHECK_EQ(s.get(n, INTEGER_Number), 10u);
    s.ticks(4);
    CHECK_EQ(s.get(n, INTEGER_Number), 25u);
    s.pointer(s.left(n) + 5, s.top(n) + y, true, false, false);
    s.ticks(4);
    CHECK_EQ(s.get(n, INTEGER_Number), 25u);
    s.pointer(s.left(n) + more, s.top(n) + y, true, false, false);
    s.ticks(20);
    CHECK_EQ(s.get(n, INTEGER_Number), 40u);
    s.release(s.left(n) + more, s.top(n) + y);
    (void)s.all();
    // At the end there is nothing to tell.
    s.click_in(n, more, y);
    CHECK_EQ(s.count(s.all(), IDCMP_IDCMPUPDATE), 0u);
}

// --- in a layout --------------------------------------------------------------

void fields_ask_for_room() {
    FormRig s;
    s.open_window(400, 200, kIdcmp);
    const u32 four = line(s);
    const u32 twenty = line(s, {{STRINGA_MinVisible, 20}});
    const u32 n = number(s, {{INTEGER_MinVisible, 4}});
    const u32 bare = number(s, {{INTEGER_MinVisible, 4}, {INTEGER_Arrows, 0}});
    std::vector<i32> widths;
    for (const u32 object : {four, twenty, n, bare}) {
        const u32 root = s.row({{LAYOUT_AddChild, object}, {CHILD_WeightedWidth, 0},
                                {LAYOUT_AddChild, s.space({})}});
        s.attach(root);
        widths.push_back(s.width(object));
        CHECK(s.r.intuition.remove_glist(s.window, root, 1) != 0xFFFFFFFF);
        s.boopsi().dispose_object(root);
    }
    CHECK(widths[1] >= widths[0] + 16 * 8);
    CHECK_EQ(widths[2], widths[3] + 32);
    // Asked of the class, for a gadget not made yet.
    const u32 domain = s.guest(20);
    s.r.put32(domain, GM_DOMAIN);
    s.r.put32(domain + gpd_Which, GDOMAIN_MINIMUM);
    s.r.put32(domain + gpd_Attrs, s.list({{STRINGA_MinVisible, 20}}));
    const u32 cl = s.classes.string.STRING_GetClass();
    CHECK(s.boopsi().coerce_method(cl, cl, domain) != 0);
    CHECK(s.r.get16(domain + gpd_Domain + 4) >= 160);
}

// A field takes no more of a layout's height than its line needs, while what
// is made of several rows, or has marks to show, grows.
void one_line_stays_one_line() {
    FormRig s;
    const u32 rows = s.guest(8);
    s.r.put32(rows, s.str("Row"));
    const auto size = [&](u32 object, u32 which) {
        const u32 msg = s.guest(28);
        s.r.put32(msg, GM_DOMAIN);
        s.r.put32(msg + gpd_Which, which);
        CHECK(s.boopsi().coerce_method(s.boopsi().class_of(object), object, msg) != 0);
        return std::pair{s.r.get16(msg + gpd_Domain + 4), s.r.get16(msg + gpd_Domain + 6)};
    };
    auto& c = s.classes;
    const auto check_of = [&] { return s.make(c.checkbox.CHECKBOX_GetClass(), {}); };
    const auto chooser = [&](u32 hidden) {
        return s.make(c.chooser.CHOOSER_GetClass(), {{CHOOSER_PopUp, 1},
                                                     {CHOOSER_LabelArray, rows},
                                                     {CHOOSER_Hidden, hidden}});
    };
    for (const u32 object : {line(s, {}), number(s, {}), check_of(), chooser(0)}) {
        const auto most = size(object, GDOMAIN_MAXIMUM);
        CHECK_EQ(most.first, 0x7FFFu);
        CHECK_EQ(most.second, size(object, GDOMAIN_NOMINAL).second);
        CHECK_EQ(most.second, size(object, GDOMAIN_MINIMUM).second);
        s.boopsi().dispose_object(object);
    }
    const u32 hidden = chooser(1);
    CHECK(size(hidden, GDOMAIN_MAXIMUM) == (std::pair{0u, 0u}));
    s.boopsi().dispose_object(hidden);
    const u32 gauge = s.make(c.fuelgauge.FUELGAUGE_GetClass(), {});
    CHECK_EQ(size(gauge, GDOMAIN_MAXIMUM).second, 0x7FFFu);
    s.boopsi().dispose_object(gauge);

    // Below a page that wants all there is.
    s.open_window(300, 160, kIdcmp);
    const u32 page = s.space({});
    const u32 status = line(s, {{STRINGA_TextVal, s.str("Ready")}});
    s.attach(s.column({{LAYOUT_AddChild, page}, {LAYOUT_AddChild, status}}));
    CHECK(s.height(status) < 24);
    CHECK(s.height(page) > 100);
}

// How much brighter the one is than the other, as the eye has it.
double contrast(const std::array<u8, 3>& one, const std::array<u8, 3>& other) {
    const auto light = [](const std::array<u8, 3>& rgb) {
        constexpr double kShare[] = {0.2126, 0.7152, 0.0722};
        double sum = 0.05;
        for (u32 i = 0; i < 3; ++i) {
            sum += kShare[i] * std::pow(rgb[i] / 255.0, 2.2);
        }
        return sum;
    };
    return std::max(light(one), light(other)) / std::min(light(one), light(other));
}

// A disabled text can be read in the colours of each theme, and stands out
// less than one that is not disabled.
void disabled_text_can_be_read() {
    for (const auto& [theme, name] : kThemes) {
        chrome::set_theme(theme);
        FormRig s;
        const u32 on = line(s, {{STRINGA_TextVal, s.str("Some text")}});
        const u32 off = line(s, {{STRINGA_TextVal, s.str("Some text")}, {GA_Disabled, 1}});
        const u32 tick_on = s.make(s.classes.checkbox.CHECKBOX_GetClass(),
                                   {{GA_Text, s.str("Some text")}});
        const u32 tick_off = s.make(s.classes.checkbox.CHECKBOX_GetClass(),
                                    {{GA_Text, s.str("Some text")}, {GA_Disabled, 1}});
        s.show({on, off, tick_on, tick_off});
        const auto pixels = s.picture();
        const auto rgb = s.colours();
        const u32 wide = s.r.get16(s.window + wd_Width);
        // The mean contrast of the pixels inked in both with their ground.
        const auto measure = [&](u32 plain, u32 ghost, i32 from) {
            double sums[2]{};
            u32 inked = 0;
            for (i32 y = 3; y < s.height(plain) - 3; ++y) {
                for (i32 x = from; x < from + 60; ++x) {
                    const auto at = [&](u32 object) {
                        return pixels[static_cast<usize>((s.top(object) + y) *
                                                             static_cast<i32>(wide) +
                                                         s.left(object) + x)];
                    };
                    if (at(plain) == 0) {
                        continue;
                    }
                    ++inked;
                    sums[0] += contrast(rgb[at(plain)], rgb[0]);
                    sums[1] += contrast(rgb[at(ghost)], rgb[0]);
                }
            }
            CHECK(inked > 50);
            return std::pair{sums[0] / inked, sums[1] / inked};
        };
        for (const auto& [plain, ghost] :
             {measure(on, off, 6), measure(tick_on, tick_off, 30)}) {
            CHECK(ghost >= 2.0);
            CHECK(plain >= 4.5);
            if (theme == chrome::Theme::OS4 || theme == chrome::Theme::Elementary) {
                CHECK(ghost <= plain * 0.6);
            }
        }
    }
    chrome::set_theme(chrome::kDefaultTheme);
}

void subclasses_work() {
    FormRig s;
    Killer mine(s, s.classes.string.STRING_GetClass(), "mystring");
    Killer mine_too(s, s.classes.integer.INTEGER_GetClass(), "myinteger");
    const u32 f = s.make(mine.cl, {{STRINGA_TextVal, s.str("a")}, {GA_ID, 3}, {GA_RelVerify, 1}});
    const u32 n = s.make(mine_too.cl, {{INTEGER_Number, 5}, {GA_ID, 4}, {GA_RelVerify, 1}});
    const u32 root = s.show({f, n});
    activate(s, root, f);
    s.type("b");
    CHECK(s.text(f) == "ab");
    activate(s, root, n);
    s.type("6");
    s.tap(kKeyReturn);
    CHECK_EQ(s.get(n, INTEGER_Number), 56u);
}

void a_field_goes_while_it_is_used() {
    for (const bool numeric : {false, true}) {
        FormRig s(1);
        Killer mine(s, numeric ? s.classes.integer.INTEGER_GetClass()
                               : s.classes.string.STRING_GetClass(), "mine");
        const TagList tags{{GA_ID, 3}, {GA_RelVerify, 1}, {GA_TabCycle, 1},
                           {STRINGA_InterimUpdates, 1}, {ICA_TARGET, ICTARGET_IDCMP}};
        for (const u32 method : {GM_RENDER, GM_LAYOUT, GM_DOMAIN, GM_HITTEST, GM_GOACTIVE,
                                 GM_HANDLEINPUT, GM_GOINACTIVE, OM_SET, OM_NOTIFY}) {
            for (const bool other : {false, true}) {
                const u32 f = s.make(mine.cl, tags);
                const u32 g = s.make(mine.cl, tags);
                const u32 root = s.show({f, g}, 200, 80);
                mine.method = method;
                mine.kill = other ? g : f;
                s.press_in(f, s.width(f) - 5, s.height(f) / 2);
                s.ticks(8);
                s.release(s.left(f), s.top(f));
                s.type("12");
                s.tap(kKeyTab);
                s.type("12");
                s.r.intuition.refresh_glist(root, s.window, 1);
                s.set(root, {{GA_Disabled, 1}});
                s.classes.layout.RethinkLayout(root, s.window, 0, 1);
                CHECK_EQ(mine.kill, 0u);
                CHECK(s.r.intuition.remove_glist(s.window, root, 1) != 0xFFFFFFFF);
                s.boopsi().dispose_object(root);
                s.r.intuition.close_window(s.window);
            }
        }
    }
}

void a_window_closes_while_it_is_edited() {
    FormRig s;
    const u32 f = line(s);
    const u32 root = s.show({f});
    activate(s, root, f);
    s.type("abc");
    s.r.intuition.close_window(s.window);
    CHECK(s.text(f) == "abc");
    s.open_window(300, 100, kIdcmp);
    s.attach(root);
    activate(s, root, f);
    s.type("d");
    CHECK(s.text(f) == "abcd");
}

void bad_pointers_do_no_harm() {
    FormRig s;
    for (const u32 cl : {s.classes.string.STRING_GetClass(),
                         s.classes.integer.INTEGER_GetClass()}) {
        const u32 bad = s.boopsi().new_object(
            cl, 0, s.list({{STRINGA_Buffer, kNowhere}, {STRINGA_WorkBuffer, 0x31}}));
        const u32 f = s.make(cl, {{GA_ID, 1}, {GA_RelVerify, 1}});
        TagList tags{{LAYOUT_AddChild, f}};
        if (bad != 0) {
            tags.push_back({LAYOUT_AddChild, bad});
        }
        s.open_window(300, 120, kIdcmp);
        const u32 root = s.column(tags);
        s.attach(root);
        for (const u32 tag : {STRINGA_TextVal, STRINGA_Font, STRINGA_EditHook, STRINGA_AltKeyMap,
                              GA_TextAttr}) {
            s.set(f, {{tag, kNowhere}});
            activate(s, root, f);
            s.type("12");
            s.r.intuition.refresh_glist(root, s.window, 1);
            s.set(f, {{tag, 0}});
        }
        // A program writes over what the object keeps.
        for (const u32 at : {si_Buffer, si_UndoBuffer, si_BufferPos, si_MaxChars, si_Extension}) {
            s.r.put32(s.r.get32(f + gg_SpecialInfo) + at, 0xFFFFFFFF);
            activate(s, root, f);
            s.type("12");
            s.tap(kKeyReturn);
        }
        for (const u32 method : {GM_DOMAIN, GM_LAYOUT, GM_RENDER, GM_HITTEST, GM_GOACTIVE,
                                 GM_HANDLEINPUT, GM_GOINACTIVE, GM_KEYTEST, GM_KEYGOACTIVE,
                                 OM_SET, OM_GET, OM_NOTIFY, OM_UPDATE}) {
            s.send(f, {method, kNowhere, kNowhere, kNowhere, kNowhere, kNowhere, 0});
            s.send(f, {method, 0, 0, 0, 0, 0, 0});
        }
        CHECK(s.r.intuition.remove_glist(s.window, root, 1) != 0xFFFFFFFF);
        s.boopsi().dispose_object(root);
        s.r.intuition.close_window(s.window);
    }
}

void fields_do_without_memory() {
    FormRig s;
    const u32 f = line(s, {{STRINGA_TextVal, s.str("abc")}});
    const u32 n = number(s);
    const u32 root = s.show({f, n});
    const u32 text = s.str("Longer text");
    const u32 tags = s.list({{STRINGA_TextVal, text}});
    for (u32 allowed = 0; allowed < 40; ++allowed) {
        const FailingMemory some(allowed);
        const u32 made =
            s.boopsi().new_object(s.classes.string.STRING_GetClass(), 0, tags);
        if (made != 0) {
            s.boopsi().dispose_object(made);
        }
        s.boopsi().set_attrs(f, tags, 0);
        (void)s.classes.layout.ActivateLayoutGadget(root, s.window, 0, f);
        s.type("ab");
        s.command('a');
        s.command('x');
        s.command('v');
        s.command('z');
        (void)s.classes.layout.ActivateLayoutGadget(root, s.window, 0, n);
        s.type("12");
        s.tap(kKeyReturn);
    }
    s.set(f, {{STRINGA_TextVal, text}});
    activate(s, root, f);
    s.tap(kKeyEnd);
    s.type("s");
    CHECK(s.text(f) == "Longer texts");
}

void every_theme_draws_the_fields() {
    in_every_theme("fields", [](FormRig& s, const std::string& name) {
        const u32 f = line(s, {{STRINGA_TextVal, s.str("Being edited")}, {STRINGA_Mark, 6u << 16 | 12}});
        const u32 root = s.column({{LAYOUT_SpaceOuter, 1}});
        const std::pair<const char*, u32> rows[] = {
            {"Active", f},
            {"Plain", line(s, {{STRINGA_TextVal, s.str("Some text")}})},
            {"Centred", line(s, {{STRINGA_TextVal, s.str("Some text")},
                                 {STRINGA_Justification, GACT_STRINGCENTER}})},
            {"Disabled", line(s, {{STRINGA_TextVal, s.str("Some text")}, {GA_Disabled, 1}})},
            {"Read only", line(s, {{STRINGA_TextVal, s.str("Some text")}, {GA_ReadOnly, 1}})},
            {"Password", line(s, {{STRINGA_TextVal, s.str("Some text")},
                                  {STRINGA_HookType, SHK_PASSWORD}})},
            {"Pens", line(s, {{STRINGA_TextVal, s.str("Some text")}, {STRINGA_Pens, 3u << 16 | 2}})},
            {"Number", number(s, {{INTEGER_Number, 1234}})},
            {"Disabled", number(s, {{INTEGER_Number, 1234}, {GA_Disabled, 1}})}};
        for (const auto& [label, object] : rows) {
            s.set(root, {{LAYOUT_AddChild, object}, {CHILD_Label, s.label(label)},
                         {CHILD_WeightedHeight, 0}});
        }
        s.open_window(300, 240, kIdcmp);
        s.attach(root);
        activate(s, root, f);
        s.save(name.c_str());
    });
}

}

int main() {
    a_text_is_set_and_told();
    a_buffer_of_the_program_is_used();
    a_field_of_no_characters_keeps_to_its_buffers();
    keys_edit_the_text();
    what_is_marked_is_copied();
    a_clip_is_an_iff_text();
    the_pointer_places_and_marks();
    return_and_tab_end_it();
    changes_are_told_as_they_come();
    kinds_of_text_let_only_theirs_in();
    a_full_field_takes_what_replaces();
    a_hook_has_its_say();
    a_hook_may_dispose_of_the_field();
    a_disabled_or_read_only_field_is_left_alone();
    a_long_text_scrolls();
    a_number_stays_in_its_range();
    arrows_step_the_number();
    fields_ask_for_room();
    one_line_stays_one_line();
    disabled_text_can_be_read();
    subclasses_work();
    a_field_goes_while_it_is_used();
    a_window_closes_while_it_is_edited();
    bad_pointers_do_no_harm();
    fields_do_without_memory();
    every_theme_draws_the_fields();
    return check::finish("ReAction fields");
}
