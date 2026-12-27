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

#include "failing_memory.hpp"
#include "libs/keymap_library/keymap_library.hpp"
#include "libs/sombrero/reaction/fields_ndk.hpp"
#include "reaction_rig.hpp"

#include <utility>

// The rig of ReAction's classes with a keyboard to type on, a clock, and
// the gadgets a form is filled in with.

namespace reaction_test {

inline constexpr u32 kIdcmp = IDCMP_GADGETUP | IDCMP_GADGETDOWN | IDCMP_IDCMPUPDATE;
inline constexpr u32 kNowhere = 0xFFFFFF00;
inline constexpr u32 kUnknown = 0xDEADBEEF;
inline constexpr u16 kUp = 0x80;
inline constexpr u16 kShift = 0x01;
inline constexpr u16 kCtrl = 0x08;
inline constexpr u16 kAlt = 0x10;
inline constexpr u16 kCommand = 0x80;

class FormRig : public ReactionRig {
public:
    KeymapLibrary keymap;
    static inline u64 time = 1000000;

    explicit FormRig(u32 depth = 8) : ReactionRig(depth) {
        for (const char* name :
             {"gadgets/string.gadget", "gadgets/integer.gadget", "gadgets/checkbox.gadget",
              "gadgets/radiobutton.gadget", "gadgets/chooser.gadget",
              "gadgets/fuelgauge.gadget"}) {
            CHECK(r.exec.open_library(name, 0) != 0);
        }
        CHECK(keymap.init(r.machine, r.exec));
        r.intuition.set_keymap_library(&keymap);
        r.intuition.set_clock([] { return time; });
        TaskHost host;
        host.now_us = [](void*) { return time; };
        r.exec.set_task_host(host);
    }

    std::string text_at(u32 at) {
        std::string text;
        for (u32 c = r.get8(at); c != 0 && text.size() < 70000; c = r.get8(++at)) {
            text.push_back(static_cast<char>(c));
        }
        return text;
    }
    std::string text(u32 field) { return text_at(get(field, STRINGA_TextVal)); }

    // The raw key of a character of the American keyboard.
    static u16 code_of(char c) {
        static constexpr std::pair<const char*, u16> kRows[] = {
            {"1234567890-=", 0x01}, {"qwertyuiop[]", 0x10}, {"asdfghjkl;'", 0x20},
            {"zxcvbnm,./", 0x31},   {" ", 0x40}};
        for (const auto& [row, first] : kRows) {
            if (const char* at = std::strchr(row, c); at != nullptr && c != 0) {
                return static_cast<u16>(first + (at - row));
            }
        }
        CHECK(false);
        return 0;
    }
    void tap(u32 code, u16 qualifier = 0) {
        key(static_cast<u16>(code), qualifier);
        key(static_cast<u16>(code | kUp), qualifier);
    }
    void type(const char* chars, u16 qualifier = 0) {
        for (; *chars != '\0'; ++chars) {
            const bool capital = *chars >= 'A' && *chars <= 'Z';
            tap(code_of(static_cast<char>(capital ? *chars + 0x20 : *chars)),
                static_cast<u16>(qualifier | (capital ? kShift : 0)));
        }
    }
    void command(char letter) { tap(code_of(letter), kCommand); }
    void ticks(u32 count) {
        for (u32 i = 0; i < count; ++i) {
            time += 100000;
            r.intuition.intui_ticks();
        }
    }
    // Presses the object x and y from its corner, long after the last time.
    void press_in(u32 object, i32 x, i32 y) {
        time += 5000000;
        press(left(object) + x, top(object) + y);
    }
    void click_in(u32 object, i32 x, i32 y) {
        press_in(object, x, y);
        release(left(object) + x, top(object) + y);
    }
    std::vector<Message> all() {
        std::vector<Message> found;
        for (Message m = next(); m.cls != 0; m = next()) {
            found.push_back(m);
        }
        return found;
    }
    // How often one of the class came, and the last one of them.
    u32 count(const std::vector<Message>& in, u32 cls, Message* last = nullptr) {
        u32 n = 0;
        for (const Message& m : in) {
            if (m.cls == cls) {
                ++n;
                if (last != nullptr) {
                    *last = m;
                }
            }
        }
        return n;
    }
    // A window with the objects under one another.
    u32 show(const std::vector<u32>& objects, i32 wide = 300, i32 high = 160) {
        open_window(wide, high, kIdcmp);
        TagList tags{{LAYOUT_SpaceOuter, 1}};
        for (const u32 object : objects) {
            tags.push_back({LAYOUT_AddChild, object});
            tags.push_back({CHILD_WeightedHeight, 0});
        }
        const u32 root = column(tags);
        attach(root);
        return root;
    }
};

inline const std::pair<chrome::Theme, const char*> kThemes[] = {
    {chrome::Theme::Workbench31, "classic"},
    {chrome::Theme::Hombre, "hombre"},
    {chrome::Theme::OS4, "os4"},
    {chrome::Theme::Elementary, "elementary"}};

// Each theme at 4 and at 256 colours: draw(rig, name of the picture).
inline void in_every_theme(const char* name,
                           const std::function<void(FormRig&, const std::string&)>& draw) {
    for (const u32 depth : {2u, 8u}) {
        std::vector<std::vector<u8>> seen;
        for (const auto& [theme, theme_name] : kThemes) {
            chrome::set_theme(theme);
            FormRig s(depth);
            draw(s, std::string(name) + "_" + theme_name + (depth == 2 ? "_4" : "_256"));
            seen.push_back(s.picture());
        }
        for (usize i = 1; i < seen.size(); ++i) {
            CHECK_EQ(seen[i] != seen[i - 1], depth == 8);
        }
    }
    chrome::set_theme(chrome::kDefaultTheme);
}

// A hook whose code is the test's own: the class of a native dispatcher
// starts with a hook.
struct TestHook {
    std::function<u32(u32 object, u32 message)> run;
    u32 calls = 0;
    u32 at = 0;
    TestHook(ReactionRig& s, const char* name, std::function<u32(u32, u32)> with)
        : run(std::move(with)) {
        at = s.boopsi().make_native_class(
            name, s.boopsi().find_class_named("rootclass"), 0,
            [](void* ctx, u32, u32 object, u32 message) {
                TestHook& hook = *static_cast<TestHook*>(ctx);
                ++hook.calls;
                return hook.run(object, message);
            },
            this);
        CHECK(at != 0);
    }
};

// A class made from another whose objects can dispose of one of them on a
// method.
struct Killer {
    ReactionRig& rig;
    u32 method = 0;
    u32 kill = 0;
    u32 seen = 0;
    u32 cl = 0;
    Killer(ReactionRig& s, u32 super, const char* name) : rig(s) {
        cl = s.boopsi().make_native_class(name, super, 4, dispatch, this);
        CHECK(cl != 0);
    }
    static u32 dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
        Killer& self = *static_cast<Killer*>(ctx);
        if (self.kill != 0 && self.rig.r.get32(msg) == self.method) {
            const u32 kill = std::exchange(self.kill, 0);
            ++self.seen;
            self.rig.boopsi().dispose_object(kill);
            if (kill == object) {
                return 0;
            }
        }
        return self.rig.boopsi().call_super(cl, object, msg);
    }
};

}
