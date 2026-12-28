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


// window.class: a window that fits its layout, what WM_HANDLEINPUT tells of,
// the keys, the menus, the icon, and what stays safe when hooks dispose of
// things or pointers lead nowhere.

#include "failing_memory.hpp"
#include "libs/gadtools/gadtools.hpp"
#include "libs/icon/icon_lvo.hpp"
#include "libs/keymap_library/keymap_library.hpp"
#include "libs/workbench/workbench_lvo.hpp"
#include "reaction_rig.hpp"

using namespace reaction_test;

namespace {

constexpr u32 kNowhere = 0xFFFFFF00;
constexpr u16 kTab = 0x42;
constexpr u16 kKeyF = 0x23;
constexpr u16 kKeyS = 0x21;
constexpr u16 kKeyZ = 0x31;
constexpr u16 kUp = 0x80;
constexpr u32 kUsual = WFLG_CLOSEGADGET | WFLG_DRAGBAR | WFLG_DEPTHGADGET | WFLG_SIZEGADGET |
                       WFLG_ACTIVATE;
u64 g_time = 0;

// What window.class asks of workbench.library and icon.library.
struct Desk {
    struct Icon {
        u32 id, user, text, port, image;
    };
    std::vector<Icon> icons;
    std::vector<u32> windows;
    u32 removed_icons = 0;
    u32 removed_windows = 0;
    std::vector<u32> freed;
    u32 image = 0;
    bool full = false;
};

class WindowRig : public ReactionRig {
public:
    GadTools gadtools;
    KeymapLibrary keymap;
    Desk desk;
    u32 word_at = 0;  // where WM_HANDLEINPUT puts its codes

    explicit WindowRig(u32 depth = 8) : ReactionRig(depth) {
        g_time = 1000000;
        r.intuition.set_clock([] { return g_time; });
        CHECK(gadtools.init(r.machine, r.exec, r.graphics));
        gadtools.set_intuition(&r.intuition);
        CHECK(keymap.init(r.machine, r.exec));
        r.intuition.set_keymap_library(&keymap);
        r.exec.add_library_provider({"workbench.library", 60, make_workbench, this});
        r.exec.add_library_provider({"icon.library", 60, make_icons, this});
        word_at = guest(4);
        desk.image = guest(80);
    }

    static WindowRig& of(void* ctx) { return *static_cast<WindowRig*>(ctx); }
    static u32 make_workbench(void* ctx) {
        static constexpr NativeVector kNone{nullptr, "none"};
        static const NativeVector vectors[] = {
            kNone, kNone, kNone, kNone, kNone, kNone, kNone,
            {[](void* c, m68k::Machine& m) {
                 of(c).desk.windows.push_back(m.cpu.a[0]);
                 native::set_result(m, 0x1111);
             }, "AddAppWindowA"},
            {[](void* c, m68k::Machine& m) {
                 CHECK_EQ(m.cpu.a[0], 0x1111u);
                 ++of(c).desk.removed_windows;
                 native::set_result(m, 1);
             }, "RemoveAppWindow"},
            {[](void* c, m68k::Machine& m) {
                 Desk& d = of(c).desk;
                 if (!d.full) {
                     d.icons.push_back(
                         {m.cpu.d[0], m.cpu.d[1], m.cpu.a[0], m.cpu.a[1], m.cpu.a[3]});
                 }
                 native::set_result(m, d.full ? 0 : 0x2222);
             }, "AddAppIconA"},
            {[](void* c, m68k::Machine& m) {
                 CHECK_EQ(m.cpu.a[0], 0x2222u);
                 ++of(c).desk.removed_icons;
                 native::set_result(m, 1);
             }, "RemoveAppIcon"}};
        return of(ctx).r.exec.make_native_library("workbench.library", 60, vectors,
                                                  std::size(vectors), ctx);
    }
    static u32 make_icons(void* ctx) {
        static std::vector<NativeVector> vectors;
        vectors.assign(icon_lvo::GetDefDiskObject / 6, NativeVector{nullptr, "none"});
        vectors[icon_lvo::FreeDiskObject / 6 - 1] = {
            [](void* c, m68k::Machine& m) { of(c).desk.freed.push_back(m.cpu.a[0]); },
            "FreeDiskObject"};
        vectors[icon_lvo::GetDefDiskObject / 6 - 1] = {
            [](void* c, m68k::Machine& m) {
                native::set_result(m, m.cpu.d[0] == 4 ? of(c).desk.image : 0);
            },
            "GetDefDiskObject"};
        return of(ctx).r.exec.make_native_library(
            "icon.library", 60, vectors.data(), static_cast<u32>(vectors.size()), ctx);
    }

    u32 object(TagList tags) {
        return make(classes.window.WINDOW_GetClass(), tags);
    }
    // Opens the object's window, which the pointer and the pictures are of
    // from then on.
    u32 open(u32 object) {
        window = send(object, {WM_OPEN});
        CHECK(window != 0);
        return window;
    }
    u32 input(u32 object) {
        r.put16(word_at, 0xDEAD);
        return send(object, {WM_HANDLEINPUT, word_at});
    }
    u32 code() { return r.get16(word_at); }
    // Every event waiting, the last one first out of sight.
    std::vector<u32> events(u32 object) {
        std::vector<u32> all;
        for (u32 e = input(object); e != WMHI_LASTMSG; e = input(object)) {
            all.push_back(e);
            CHECK(all.size() < 100);
        }
        return all;
    }
    u32 port() { return r.exec.create_port(); }
    i32 field(u32 at) { return static_cast<__INT16_TYPE__>(r.get16(window + at)); }
    i32 inner_width() {
        return field(wd_Width) - r.get8(window + wd_BorderLeft) - r.get8(window + wd_BorderRight);
    }
    i32 inner_height() {
        return field(wd_Height) - r.get8(window + wd_BorderTop) -
               r.get8(window + wd_BorderBottom);
    }
    void rest(i32 x, i32 y) {
        pointer(x, y, false, false, false);
        g_time += 200000;
        r.intuition.intui_ticks();
    }
};

// What came is what should have come.
void told(const std::vector<u32>& got, const std::vector<u32>& wanted,
          int line = __builtin_LINE()) {
    if (got != wanted) {
        std::fprintf(stderr, "line %d:", line);
        for (const u32 one : got) {
            std::fprintf(stderr, " %x", one);
        }
        std::fprintf(stderr, "\n");
    }
    CHECK(got == wanted);
}

// A hook whose code is the test's own: the class of a native dispatcher
// starts with a hook.
struct TestHook {
    std::function<void(u32 object, u32 message)> run;
    u32 calls = 0;
    u32 at = 0;
    TestHook(WindowRig& s, const char* name, std::function<void(u32, u32)> with)
        : run(std::move(with)) {
        at = s.boopsi().make_native_class(
            name, s.boopsi().find_class_named("rootclass"), 0,
            [](void* ctx, u32, u32 object, u32 message) {
                TestHook& hook = *static_cast<TestHook*>(ctx);
                ++hook.calls;
                if (hook.run) {
                    hook.run(object, message);
                }
                return 0u;
            },
            this);
        CHECK(at != 0);
    }
};

struct Form {
    u32 object = 0;
    u32 root = 0;
    u32 first = 0;
    u32 second = 0;
};

Form make_form(WindowRig& s, TagList more = {}) {
    Form f;
    f.first = s.button("_First", 11, {{GA_TabCycle, 1}});
    f.second = s.button("_Second", 12, {{GA_TabCycle, 1}});
    f.root = s.column({{LAYOUT_SpaceOuter, 1}, {LAYOUT_AddChild, f.first},
                       {LAYOUT_AddChild, f.second}});
    more.insert(more.begin(), {{WA_Flags, kUsual}, {WA_Title, s.str("Form")},
                               {WINDOW_Layout, f.root}});
    f.object = s.object(more);
    return f;
}

void a_window_fits_its_layout() {
    WindowRig s;
    const Form f = make_form(s, {{WA_Left, 40}, {WA_Top, 50}});
    CHECK_EQ(s.get(f.object, WINDOW_Window), 0u);
    CHECK_EQ(s.get(f.object, WINDOW_SigMask), 0u);
    s.open(f.object);
    CHECK_EQ(s.get(f.object, WINDOW_Window), s.window);
    CHECK_EQ(s.send(f.object, {WM_OPEN}), s.window);
    CHECK_EQ(s.field(wd_LeftEdge), 40);
    CHECK_EQ(s.field(wd_TopEdge), 50);
    CHECK_EQ(s.width(f.first), s.inner_width() - 8);
    CHECK_EQ(s.left(f.first), static_cast<i32>(s.r.get8(s.window + wd_BorderLeft)) + 4);
    CHECK_EQ(s.top(f.first), static_cast<i32>(s.r.get8(s.window + wd_BorderTop)) + 4);
    CHECK_EQ(s.top(f.second) + s.height(f.second) + 4,
             static_cast<i32>(s.r.get8(s.window + wd_BorderTop)) + s.inner_height());
    CHECK_EQ(static_cast<i32>(s.get(f.object, WA_InnerWidth)), s.inner_width());
    CHECK_EQ(static_cast<i32>(s.get(f.object, WA_Height)), s.inner_height());
    const u32 port = s.r.get32(s.window + wd_UserPort);
    CHECK(port != 0);
    CHECK_EQ(s.get(f.object, WINDOW_SigMask), 1u << s.r.get8(port + mp_SigBit));

    // Not below what the layout needs.
    const i32 least = s.inner_width();
    s.r.intuition.size_window_to(s.window, 300, 160);
    CHECK_EQ(s.field(wd_Width), 300);
    CHECK_EQ(s.width(f.first), s.inner_width() - 8);
    s.r.intuition.size_window_to(s.window, 10, 10);
    CHECK_EQ(s.inner_width(), least);

    // Closed and opened again it is where it was.
    s.r.intuition.change_window_box(s.window, 90, 80, 280, 150);
    CHECK_EQ(s.send(f.object, {WM_CLOSE}), 1u);
    CHECK_EQ(s.get(f.object, WINDOW_Window), 0u);
    CHECK_EQ(s.get(f.object, WA_Left), 90u);
    CHECK(!s.is_gone(f.first));
    s.open(f.object);
    CHECK_EQ(s.field(wd_LeftEdge), 90);
    CHECK_EQ(s.field(wd_TopEdge), 80);
    CHECK_EQ(s.field(wd_Width), 280);
    CHECK_EQ(s.field(wd_Height), 150);

    // Set while it is open.
    s.set(f.object, {{WA_Left, 20}, {WA_InnerWidth, 200}, {WA_Title, s.str("New")}});
    CHECK_EQ(s.field(wd_LeftEdge), 20);
    CHECK_EQ(s.inner_width(), 200);
    CHECK_EQ(s.r.get8(s.r.get32(s.window + wd_Title)), static_cast<u32>('N'));

    // A longer label needs more room.
    s.set(f.first, {{GA_Text, s.str("A button with a very long text of its own indeed")}});
    CHECK_EQ(s.send(f.object, {WM_RETHINK}), 1u);
    CHECK(s.inner_width() > 300);

    const u32 window = s.window;
    s.boopsi().dispose_object(f.object);
    CHECK(!s.r.intuition.window_open(window));
    CHECK(s.is_gone(f.first));
    CHECK(s.is_gone(f.second));
}

void where_the_window_opens() {
    WindowRig s;
    const auto at = [&](TagList tags) {
        const Form f = make_form(s, std::move(tags));
        s.open(f.object);
        return f;
    };
    const Form a = at({{WINDOW_Position, WPOS_CENTERSCREEN}, {WINDOW_LockWidth, 1}});
    CHECK_EQ(s.field(wd_LeftEdge), (640 - s.field(wd_Width)) / 2);
    CHECK_EQ(s.field(wd_TopEdge), (400 - s.field(wd_Height)) / 2);
    CHECK_EQ(s.field(wd_MinWidth), s.field(wd_Width));
    CHECK_EQ(s.field(wd_MaxWidth), s.field(wd_Width));
    CHECK(s.field(wd_MaxHeight) > s.field(wd_Height));
    s.r.intuition.change_window_box(s.window, 200, 100, s.field(wd_Width), 200);
    const u32 other = s.window;
    const i32 middle = 200 + s.field(wd_Width) / 2;
    at({{WINDOW_Position, WPOS_CENTERWINDOW}, {WINDOW_RefWindow, other}});
    CHECK(std::abs(s.field(wd_LeftEdge) + s.field(wd_Width) / 2 - middle) <= 1);
    CHECK_EQ(s.field(wd_TopEdge), 100 + (200 - s.field(wd_Height)) / 2);
    at({{WINDOW_Position, WPOS_FULLSCREEN}});
    CHECK_EQ(s.field(wd_Width), 640);
    CHECK_EQ(s.field(wd_Height), 400);
    at({{WINDOW_Position, WPOS_TOPLEFT}, {WA_Borderless, 1}, {WA_Width, 220}});
    CHECK_EQ(s.field(wd_LeftEdge), 0);
    CHECK_EQ(s.field(wd_TopEdge), static_cast<i32>(s.r.get8(s.screen + sc_BarHeight)) + 1);
    CHECK_EQ(s.field(wd_Width), 220);
    at({{WINDOW_Position, WPOS_CENTERMOUSE}, {WA_CustomScreen, s.screen}});
    // More than the screen has.
    at({{WA_Width, 5000}, {WA_Height, 5000}, {WA_Left, 600}});
    CHECK_EQ(s.field(wd_Width), 640);
    CHECK_EQ(s.field(wd_LeftEdge), 0);
    // No such public screen.
    const Form none = make_form(s, {{WA_PubScreenName, s.str("NOWHERE")}});
    CHECK_EQ(s.send(none.object, {WM_OPEN}), 0u);
    s.set(none.object, {{WA_PubScreenFallBack, 1}});
    CHECK(s.send(none.object, {WM_OPEN}) != 0);
    (void)a;
}

void input_tells_of_gadgets_and_the_bar() {
    WindowRig s;
    const Form f = make_form(s, {{WINDOW_IconifyGadget, 1}, {WINDOW_UserData, 77}});
    s.open(f.object);
    CHECK_EQ(s.get(f.object, WINDOW_UserData), 77u);
    s.events(f.object);
    s.click(f.first);
    CHECK_EQ(s.input(f.object), WMHI_GADGETUP | 11);
    CHECK_EQ(s.code(), 0u);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
    s.click(f.second);
    told(s.events(f.object), {WMHI_GADGETUP | 12});
    // The close gadget and the iconify gadget, left of the other two.
    s.press(8, 4);
    s.release(8, 4);
    told(s.events(f.object), {WMHI_CLOSEWINDOW});
    const Rect box = chrome::zoom_button_box(
        s.field(wd_Width), s.r.get32(s.window + wd_Flags));
    s.press(box.x0 - 5, 4);
    s.release(box.x0 - 5, 4);
    told(s.events(f.object), {WMHI_ICONIFY});
    // Without a word for the code.
    s.click(f.first);
    CHECK_EQ(s.send(f.object, {WM_HANDLEINPUT, 0}), WMHI_GADGETUP | 11);

    // The rest only when it is asked for.
    s.r.intuition.size_window_to(s.window, 300, 160);
    CHECK(s.events(f.object).empty());
    s.set(f.object, {{WA_IDCMP, IDCMP_NEWSIZE | IDCMP_MOUSEBUTTONS}});
    CHECK_EQ(s.get(f.object, WA_IDCMP), IDCMP_NEWSIZE | IDCMP_MOUSEBUTTONS);
    s.r.intuition.size_window_to(s.window, 280, 170);
    told(s.events(f.object), {WMHI_NEWSIZE});
    s.set(f.object, {{WINDOW_Zoom, 1}});
    told(s.events(f.object), {WMHI_NEWSIZE | WMF_ZOOMED | WMF_ZIPWINDOW});
    s.set(f.object, {{WINDOW_Zoom, 1}});
    told(s.events(f.object), {WMHI_NEWSIZE | WMF_ZIPWINDOW});
}

void keys_press_gadgets() {
    WindowRig s;
    const Form f = make_form(s);
    s.open(f.object);
    s.events(f.object);
    const auto held = [&](u32 gadget) {
        return (s.r.get16(gadget + gg_Flags) & GFLG_SELECTED) != 0;
    };
    s.key(kKeyF);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
    CHECK(held(f.first));
    s.key(kKeyF);  // it repeats
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
    s.key(kKeyF | kUp);
    told(s.events(f.object), {WMHI_GADGETUP | 11});
    CHECK(!held(f.first));
    // Another key takes the first back.
    s.key(kKeyF);
    s.key(kKeyS);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
    CHECK(!held(f.first));
    CHECK(held(f.second));
    s.key(kKeyF | kUp);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
    // The gadget goes while its key is down.
    s.key(kKeyS);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
    CHECK(held(f.second));
    s.set(f.root, {{LAYOUT_RemoveChild, f.second}});
    s.key(kKeyS | kUp);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);

    // Those no gadget takes, as they are asked for.
    s.set(f.object, {{WA_IDCMP, IDCMP_VANILLAKEY | IDCMP_RAWKEY}});
    s.key(kKeyZ);
    CHECK_EQ(s.input(f.object), WMHI_VANILLAKEY | 'z');
    CHECK_EQ(s.code(), static_cast<u32>('z'));
    s.key(kKeyZ | kUp);
    CHECK_EQ(s.input(f.object), WMHI_RAWKEY | kKeyZ | kUp);
    s.set(f.object, {{WA_IDCMP, IDCMP_RAWKEY}});
    s.key(kKeyZ, 1);
    CHECK_EQ(s.input(f.object), WMHI_RAWKEY | kKeyZ);
    const u32 event = s.get(f.object, WINDOW_InputEvent);
    CHECK_EQ(s.r.get8(event + 4), 1u);
    CHECK_EQ(s.r.get16(event + 6), static_cast<u32>(kKeyZ));
    CHECK_EQ(s.r.get16(event + 8) & 0xFF, 1u);
    CHECK_EQ(s.get(f.object, WINDOW_Qualifier) & 0xFF, 1u);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
}

void windows_share_a_port() {
    WindowRig s;
    const u32 port = s.port();
    const Form a = make_form(s, {{WINDOW_SharedPort, port}, {WA_Left, 10}});
    const Form b = make_form(s, {{WINDOW_SharedPort, port}, {WA_Left, 300}});
    CHECK_EQ(s.get(a.object, WINDOW_SigMask), 1u << s.r.get8(port + mp_SigBit));
    const u32 first = s.open(a.object);
    const u32 second = s.open(b.object);
    CHECK_EQ(s.r.get32(first + wd_UserPort), port);
    CHECK_EQ(s.r.get32(second + wd_UserPort), port);
    s.window = first;
    s.click(a.first);
    s.window = second;
    s.click(b.second);
    told(s.events(b.object), {WMHI_GADGETUP | 12});
    told(s.events(a.object), {WMHI_GADGETUP | 11});
    // What waits for a window goes with it, the other's stays.
    s.window = first;
    s.click(a.first);
    s.window = second;
    s.click(b.first);
    s.boopsi().dispose_object(a.object);
    told(s.events(b.object), {WMHI_GADGETUP | 11});
    s.boopsi().dispose_object(b.object);
    CHECK_EQ(s.r.exec.get_message(port), 0u);
    s.r.exec.delete_port(port);
}

void hooks_hear_and_may_end_it_all() {
    for (u32 what = 0; what < 5; ++what) {
        for (u32 end = 0; end < 4; ++end) {
            WindowRig s;
            u32 object = 0;
            u32 layout = 0;
            u32 seen = 0;
            const auto act = [&](u32 of, u32 message) {
                CHECK_EQ(of, object);
                seen = s.r.get32(message + im_Class);
                if (end == 1) {
                    s.send(object, {WM_CLOSE});
                } else if (end == 2) {
                    s.boopsi().dispose_object(object);
                } else if (end == 3) {
                    s.boopsi().dispose_object(layout);
                }
            };
            TestHook hook(s, "hook", act);
            TagList tags;
            if (what == 0) {
                tags = {{WINDOW_IDCMPHook, hook.at}, {WINDOW_IDCMPHookBits, IDCMP_GADGETUP}};
            } else if (what == 1) {
                tags = {{WINDOW_GadgetUserData, WGUD_HOOK}};
            } else if (what == 2) {
                tags = {{WINDOW_PreRefreshHook, hook.at}, {WA_SimpleRefresh, 1}};
            } else if (what == 3) {
                tags = {{WINDOW_PostRefreshHook, hook.at}, {WA_SimpleRefresh, 1}};
            } else {
                tags = {{WINDOW_IDCMPHook, hook.at}, {WINDOW_IDCMPHookBits, IDCMP_RAWKEY}};
            }
            const Form f = make_form(s, tags);
            object = f.object;
            layout = f.root;
            s.set(f.first, {{GA_UserData, hook.at}});
            const u32 window = s.open(object);
            s.events(object);
            hook.calls = 0;
            if (what == 2 || what == 3) {
                // As intuition sends it.
                const u32 message = s.guest(IntuiMessage_SIZEOF);
                s.r.put16(message + mn_Length, IntuiMessage_SIZEOF);
                s.r.put32(message + im_Class, IDCMP_REFRESHWINDOW);
                s.r.put32(message + im_IDCMPWindow, window);
                CHECK(s.r.exec.post_message(s.r.get32(window + wd_UserPort), message));
            } else if (what == 4) {
                s.key(kKeyF);
            } else {
                s.click(f.first);
            }
            const u32 result = s.input(object);
            CHECK_EQ(hook.calls, 1u);
            CHECK_EQ(seen, what == 2 || what == 3 ? IDCMP_REFRESHWINDOW
                           : what == 4            ? IDCMP_RAWKEY
                                                  : IDCMP_GADGETUP);
            CHECK_EQ(result, what < 2 && (end == 0 || (what == 1 && (end == 1 || end == 3)))
                                 ? WMHI_GADGETUP | 11
                                 : what == 0 && end == 3 ? WMHI_GADGETUP | 11 : WMHI_LASTMSG);
            CHECK_EQ(s.r.intuition.window_open(window), end == 0 || end == 3);
            CHECK_EQ(s.is_gone(f.first), end >= 2);
            if (end != 2) {
                s.boopsi().dispose_object(object);
            }
            CHECK(s.is_gone(f.first));
            CHECK(!s.r.intuition.window_open(window));
        }
    }
}

// 68000 code that keeps what it gets in A0 and A1.
void user_data_may_be_a_function() {
    WindowRig s;
    const Form f = make_form(s, {{WINDOW_GadgetUserData, WGUD_FUNC}});
    const u32 kept = s.guest(8);
    const u32 code = s.guest(16);
    s.r.put16(code, 0x23C8);  // MOVE.L A0,kept
    s.r.put32(code + 2, kept);
    s.r.put16(code + 6, 0x23C9);  // MOVE.L A1,kept+4
    s.r.put32(code + 8, kept + 4);
    s.r.put16(code + 12, 0x4E75);
    s.set(f.first, {{GA_UserData, code}});
    s.open(f.object);
    s.click(f.first);
    told(s.events(f.object), {WMHI_GADGETUP | 11});
    CHECK_EQ(s.r.get32(kept), f.object);
    CHECK(s.r.get32(kept + 4) != 0);
}

// struct NewMenu: a title and two items with user data.
u32 new_menu(WindowRig& s, u32 first, u32 second) {
    const u32 at = s.guest(4 * 20);
    const auto entry = [&](u32 i, u32 type, const char* label, u32 user) {
        s.r.put8(at + i * 20, type);
        s.r.put32(at + i * 20 + 2, label != nullptr ? s.str(label) : 0);
        s.r.put32(at + i * 20 + 16, user);
    };
    entry(0, 1, "Project", 0);
    entry(1, 2, "Open", first);
    entry(2, 2, "Quit", second);
    entry(3, 0, nullptr, 0);
    return at;
}

void menus_run_hooks_and_are_told() {
    WindowRig s;
    std::vector<u32> codes;
    TestHook hook(s, "menuhook", [&](u32, u32 message) {
        codes.push_back(s.r.get16(message + im_Code));
    });
    const Form f = make_form(s, {{WINDOW_MenuUserData, WGUD_HOOK},
                                 {WINDOW_NewMenu, new_menu(s, hook.at, hook.at)}});
    s.open(f.object);
    const u32 strip = s.r.get32(s.window + 28);  // wd_MenuStrip
    CHECK(strip != 0);
    CHECK_EQ(s.get(f.object, WINDOW_MenuStrip), strip);
    const auto pick = [&](u32 code) {
        const u32 message = s.guest(IntuiMessage_SIZEOF);
        s.r.put16(message + mn_Length, IntuiMessage_SIZEOF);
        s.r.put32(message + im_Class, reaction::IDCMP_MENUPICK);
        s.r.put16(message + im_Code, code);
        s.r.put32(message + im_IDCMPWindow, s.window);
        CHECK(s.r.exec.post_message(s.r.get32(s.window + wd_UserPort), message));
    };
    // Both items, the first naming the second as NextSelect.
    const u32 item = s.r.get32(strip + 18);
    const u32 second = s.r.get32(item);
    s.r.put16(item + 32, 0xF820);
    s.r.put16(second + 32, 0xFFFF);
    pick(0xF800);
    CHECK_EQ(s.input(f.object), WMHI_MENUPICK | 0xF800);
    told(codes, {0xF800, 0xF820});
    // Round and round.
    s.r.put16(second + 32, 0xF800);
    pick(0xF800);
    CHECK_EQ(s.input(f.object), WMHI_MENUPICK | 0xF800);
    pick(0xFFFF);
    CHECK_EQ(s.input(f.object), WMHI_MENUPICK | 0xFFFF);
    // The item's own window closes in its hook.
    hook.run = [&](u32 object, u32) { s.send(object, {WM_CLOSE}); };
    pick(0xF800);
    CHECK_EQ(s.input(f.object), WMHI_MENUPICK | 0xF800);
    CHECK_EQ(s.get(f.object, WINDOW_Window), 0u);
    s.open(f.object);
    CHECK(s.r.get32(s.window + 28) != 0);
    s.set(f.object, {{WINDOW_NewMenu, 0}});
    CHECK_EQ(s.r.get32(s.window + 28), 0u);
}

void a_window_becomes_an_icon_and_back() {
    WindowRig s;
    const u32 port = s.port();
    TestHook hook(s, "apphook", {});
    const Form none = make_form(s);
    s.open(none.object);
    CHECK_EQ(s.send(none.object, {WM_ICONIFY}), 0u);
    CHECK(s.r.intuition.window_open(s.window));

    const Form f = make_form(s, {{WINDOW_AppPort, port},
                                 {WINDOW_AppWindow, 1},
                                 {WINDOW_AppMsgHook, hook.at},
                                 {WINDOW_IconTitle, s.str("Icon")}});
    s.open(f.object);
    told(s.desk.windows, {s.window});
    CHECK_EQ(s.get(f.object, WINDOW_AppWindowPtr), 0x1111u);
    const auto app_message = [&](u32 type, u32 id, u32 length = 86) {
        const u32 message = s.guest(86);
        s.r.put16(message + mn_Length, length);
        s.r.put16(message + 20, type);
        s.r.put32(message + 26, id);
        CHECK(s.r.exec.post_message(port, message));
    };
    app_message(7, f.object);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
    CHECK_EQ(hook.calls, 1u);

    // The Workbench's own say no length; a shorter message is none.
    app_message(7, f.object, 0);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
    CHECK_EQ(hook.calls, 2u);
    app_message(7, f.object, 20);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
    CHECK_EQ(hook.calls, 2u);

    s.desk.full = true;
    CHECK_EQ(s.send(f.object, {WM_ICONIFY}), 0u);
    CHECK(s.r.intuition.window_open(s.window));
    s.desk.full = false;
    CHECK_EQ(s.send(f.object, {WM_ICONIFY}), 1u);
    CHECK_EQ(s.get(f.object, WINDOW_Window), 0u);
    CHECK_EQ(s.desk.removed_windows, 1u);
    CHECK_EQ(s.desk.icons.size(), usize{1});
    CHECK_EQ(s.desk.icons[0].id, f.object);
    CHECK_EQ(s.desk.icons[0].port, port);
    CHECK_EQ(s.desk.icons[0].image, s.desk.image);
    app_message(8, f.object);
    app_message(8, 0x1234);  // another's
    CHECK_EQ(s.input(f.object), WMHI_UNICONIFY);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
    CHECK_EQ(s.desk.removed_icons, 0u);
    s.open(f.object);
    CHECK_EQ(s.desk.removed_icons, 1u);
    // Its own icon goes with it, and so does one that shows.
    const u32 image = s.guest(80);
    s.set(f.object, {{WINDOW_Icon, image}});
    CHECK_EQ(s.send(f.object, {WM_ICONIFY}), 1u);
    CHECK_EQ(s.desk.icons.back().image, image);
    s.desk.freed.clear();
    s.boopsi().dispose_object(f.object);
    CHECK_EQ(s.desk.removed_icons, 2u);
    told(s.desk.freed, {image});
    CHECK(s.is_gone(f.first));
}

void a_busy_window_takes_no_input() {
    WindowRig s;
    const Form f = make_form(s, {{WA_BusyPointer, 1}});
    s.open(f.object);
    s.events(f.object);
    s.click(f.first);
    CHECK(s.events(f.object).empty());
    s.set(f.object, {{WA_BusyPointer, 0}});
    s.click(f.first);
    told(s.events(f.object), {WMHI_GADGETUP | 11});
    s.set(f.object, {{WA_BusyPointer, 1}});
    s.set(f.object, {{WA_BusyPointer, 1}});
    s.send(f.object, {WM_CLOSE});
    s.open(f.object);
    s.click(f.first);
    CHECK(s.events(f.object).empty());
    s.boopsi().dispose_object(f.object);
}

void scrollers_in_the_borders() {
    WindowRig s;
    TestHook hook(s, "scrollhook", {});
    const Form f = make_form(s, {{WINDOW_VertProp, 1},
                                 {WINDOW_HorizProp, 1},
                                 {WA_IDCMP, IDCMP_IDCMPUPDATE},
                                 {WINDOW_IDCMPHook, hook.at},
                                 {WINDOW_IDCMPHookBits, IDCMP_IDCMPUPDATE}});
    s.open(f.object);
    s.r.intuition.size_window_to(s.window, 300, 200);
    const u32 upright = s.get(f.object, WINDOW_VertObject);
    const u32 level = s.get(f.object, WINDOW_HorizObject);
    CHECK(upright != 0 && level != 0 && upright != level);
    s.set(upright, {{GA_ID, 50}, {ICA_TARGET, ICTARGET_IDCMP}, {PGA_Total, 100},
                    {PGA_Visible, 20}, {PGA_Top, 0}});
    s.set(level, {{GA_ID, 51}, {PGA_Total, 100}, {PGA_Visible, 50}});
    s.events(f.object);
    s.save("window_scrollers");
    const i32 x = s.field(wd_Width) - 7;
    s.press(x, 120);
    s.release(x, 120);
    const std::vector<u32> got = s.events(f.object);
    CHECK(!got.empty() && got.back() == (WMHI_GADGETUP | 50));
    CHECK(hook.calls != 0);
    CHECK(s.get(upright, PGA_Top) != 0);
    // Away and back while it is open.
    s.set(f.object, {{WINDOW_VertProp, 0}});
    s.press(x, 120);
    s.release(x, 120);
    CHECK(s.events(f.object).empty());
    CHECK_EQ(s.get(f.object, WINDOW_VertObject), upright);
    s.set(f.object, {{WINDOW_VertProp, 1}});
    s.set(f.object, {{WINDOW_VertProp, 1}});
    s.press(x, 120);
    s.release(x, 120);
    CHECK(!s.events(f.object).empty());
    s.send(f.object, {WM_CLOSE});
    s.open(f.object);
    s.boopsi().dispose_object(f.object);

    // No size gadget, no room.
    const Form bare = make_form(s, {{WA_SizeGadget, 0}, {WINDOW_VertProp, 1}});
    s.open(bare.object);
    CHECK(s.get(bare.object, WINDOW_VertObject) != 0);
    s.boopsi().dispose_object(bare.object);
}

void help_and_hints() {
    WindowRig s;
    const u32 hints = s.guest(3 * HintInfo_SIZEOF);
    s.r.put16(hints, 12);
    s.r.put16(hints + 2, 0xFFFF);
    s.r.put32(hints + 4, s.str("What the second\nbutton does"));
    s.r.put16(hints + HintInfo_SIZEOF, 0xFFFF);
    const Form f = make_form(s, {{WINDOW_GadgetHelp, 1}, {WINDOW_HintInfo, hints}});
    const u32 window = s.open(f.object);
    s.events(f.object);
    i32 x = 0;
    i32 y = 0;
    s.middle(f.first, x, y);
    s.rest(x, y);
    told(s.events(f.object), {WMHI_GADGETHELP | 11});
    const auto topmost = [&] {
        u32 last = 0;
        for (u32 w = s.r.get32(s.screen + sc_FirstWindow); w != 0; w = s.r.get32(w)) {
            last = w == window ? last : w;
        }
        return last;
    };
    CHECK_EQ(topmost(), 0u);
    s.middle(f.second, x, y);
    s.rest(x, y);
    told(s.events(f.object), {WMHI_GADGETHELP | 12});
    const u32 hint = topmost();
    CHECK(hint != 0);
    CHECK_EQ(s.r.intuition.active_window(), window);
    s.window = hint;
    s.save("window_hint");
    s.window = window;
    s.rest(2, s.field(wd_Height) - 2);
    told(s.events(f.object), {WMHI_GADGETHELP | 0xFFFF});
    CHECK(!s.r.intuition.window_open(hint));
    s.rest(s.field(wd_Width) + 20, 100);
    told(s.events(f.object), {WMHI_GADGETHELP});
    // A list without an end, a text that is nowhere.
    s.r.put32(hints + 4, kNowhere);
    s.middle(f.second, x, y);
    s.rest(x, y);
    s.events(f.object);
    s.set(f.object, {{WINDOW_HintInfo, kNowhere}});
    s.rest(2, 30);
    s.middle(f.first, x, y);
    s.rest(x, y);
    s.events(f.object);
    s.set(f.object, {{WINDOW_GadgetHelp, 0}});
    s.rest(2, 30);
    CHECK(s.events(f.object).empty());
}

// The layout is the window object's until another has it.
void the_layout_has_one_owner() {
    WindowRig s;
    const Form a = make_form(s);
    const Form b = make_form(s);
    // It is taken: neither a window nor a group gets it that way.
    s.set(b.object, {{WINDOW_Layout, a.root}});
    CHECK_EQ(s.get(b.object, WINDOW_Layout), b.root);
    s.open(b.object);
    s.set(b.object, {{WINDOW_Layout, a.root}, {WINDOW_Layout, b.root}});
    CHECK(s.r.get32(b.root) == 0 || s.r.get32(s.r.get32(b.root)) != s.r.get32(b.root));
    s.events(b.object);
    s.click(b.first);
    told(s.events(b.object), {WMHI_GADGETUP | 11});
    s.send(b.object, {WM_CLOSE});
    CHECK_EQ(s.classes.layout.holder(a.root), a.object);
    CHECK_EQ(s.classes.layout.container(a.root), 0u);
    // A group takes it over, so the window no longer disposes of it.
    const u32 group = s.column({{LAYOUT_AddChild, a.root}});
    s.open(a.object);
    s.click(a.first);
    s.boopsi().dispose_object(a.object);
    CHECK(!s.is_gone(a.first));
    s.boopsi().dispose_object(group);
    CHECK(s.is_gone(a.first));

    // Another layout in its place, while the window is open.
    s.open(b.object);
    const u32 button = s.button("Other", 31);
    const u32 other = s.column({{LAYOUT_AddChild, button}});
    s.set(b.object, {{WINDOW_Layout, other}});
    s.events(b.object);
    s.click(button);
    told(s.events(b.object), {WMHI_GADGETUP | 31});
    CHECK(!s.is_gone(b.first));
    CHECK_EQ(s.classes.layout.holder(b.root), 0u);
    // The layout goes away under the open window.
    s.boopsi().dispose_object(other);
    s.r.intuition.size_window_to(s.window, 200, 100);
    s.key(kKeyF);
    CHECK_EQ(s.input(b.object), WMHI_LASTMSG);
    s.boopsi().dispose_object(b.object);
    s.boopsi().dispose_object(b.root);
    CHECK(s.is_gone(b.first));
}

// A class made from window.class sees every method and may add its own.
struct SubWindow {
    WindowRig* rig = nullptr;
    std::vector<u32> methods;
};

void a_subclass_of_the_window() {
    WindowRig s;
    SubWindow sub{&s, {}};
    const u32 cl = s.boopsi().make_native_class(
        "mywindow", s.classes.window.WINDOW_GetClass(), 8,
        [](void* ctx, u32 of, u32 object, u32 msg) {
            SubWindow& self = *static_cast<SubWindow*>(ctx);
            self.methods.push_back(self.rig->r.get32(msg));
            const u32 result = self.rig->boopsi().call_super(of, object, msg);
            return self.methods.back() == WM_HANDLEINPUT && result == (WMHI_GADGETUP | 11)
                       ? WMHI_CLOSEWINDOW
                       : result;
        },
        &sub);
    const u32 button = s.button("Mine", 11);
    const u32 object = s.make(cl, {{WA_Flags, kUsual},
                                   {WINDOW_Layout, s.column({{LAYOUT_AddChild, button}})}});
    s.open(object);
    s.click(button);
    CHECK_EQ(s.input(object), WMHI_CLOSEWINDOW);
    s.boopsi().dispose_object(object);
    CHECK(s.is_gone(button));
    CHECK_EQ(sub.methods.front(), static_cast<u32>(OM_NEW));
    CHECK_EQ(sub.methods.back(), static_cast<u32>(OM_DISPOSE));
}

void bad_lists_and_pointers_do_no_harm() {
    WindowRig s;
    const u32 loop = s.guest(16);
    s.r.put32(loop, WA_Activate);
    s.r.put32(loop + 8, tags::kTagMore);
    s.r.put32(loop + 12, loop);
    const u32 looped = s.boopsi().new_object(s.classes.window.WINDOW_GetClass(), 0, loop);
    if (looped != 0) {
        s.boopsi().dispose_object(looped);
    }
    const u32 bare = s.object({});
    CHECK(s.send(bare, {WM_OPEN}) != 0);
    s.boopsi().dispose_object(bare);
    const Form f = make_form(s, {{WINDOW_Layout, kNowhere}, {WINDOW_Layout, 0x100}});
    CHECK_EQ(s.get(f.object, WINDOW_Layout), f.root);
    for (const u32 tag : {WINDOW_SharedPort, WINDOW_AppPort, WINDOW_NewMenu, WINDOW_RefWindow,
                          WA_Zoom, WA_Title, WA_CustomScreen, WA_PubScreen, WA_WindowBox,
                          WINDOW_HintInfo, WINDOW_IDCMPHook, WINDOW_Icon}) {
        const Form one = make_form(s, {{tag, kNowhere}, {WINDOW_AppWindow, 1}});
        s.send(one.object, {WM_OPEN});
        s.send(one.object, {WM_HANDLEINPUT, kNowhere});
        s.send(one.object, {WM_ICONIFY});
        s.send(one.object, {WM_CLOSE});
        s.set(one.object, {{WINDOW_Icon, 0}});
        s.boopsi().dispose_object(one.object);
    }
    // The program closes the window behind the object's back.
    s.open(f.object);
    s.r.intuition.close_window(s.window);
    CHECK_EQ(s.get(f.object, WINDOW_Window), 0u);
    CHECK_EQ(s.input(f.object), WMHI_LASTMSG);
    CHECK_EQ(s.send(f.object, {WM_RETHINK}), 0u);
    s.set(f.object, {{WA_Title, s.str("Gone")}, {WA_Width, 100}});
    s.open(f.object);
    s.boopsi().dispose_object(f.object);
}

// Whatever there is no memory for, a window that opens works and all of it
// can be disposed of.
void windows_do_without_memory() {
    for (u32 allowed = 0; allowed < 40; ++allowed) {
        WindowRig s;
        const Form f = make_form(s);
        u32 object = 0;
        {
            const FailingMemory failing(allowed);
            object = s.boopsi().new_object(
                s.classes.window.WINDOW_GetClass(), 0,
                s.list({{WA_Flags, kUsual}, {WINDOW_VertProp, 1}, {WINDOW_IconifyGadget, 1}}));
            if (object != 0) {
                s.send(object, {WM_OPEN});
                s.send(object, {WM_HANDLEINPUT, 0});
            }
            s.send(f.object, {WM_OPEN});
            s.send(f.object, {WM_RETHINK});
        }
        s.open(f.object);
        s.send(f.object, {WM_RETHINK});
        s.events(f.object);
        s.click(f.first);
        told(s.events(f.object), {WMHI_GADGETUP | 11});
        s.boopsi().dispose_object(f.object);
        if (object != 0) {
            s.boopsi().dispose_object(object);
        }
    }
}

void themes_redraw_open_windows() {
    using chrome::Theme;
    const std::pair<Theme, const char*> kThemes[] = {{Theme::Workbench31, "classic"},
                                                     {Theme::Hombre, "hombre"},
                                                     {Theme::OS4, "os4"},
                                                     {Theme::Elementary, "elementary"}};
    for (const u32 depth : {8u, 2u}) {
        std::vector<std::vector<u8>> pictures;
        for (const bool live : {true, false}) {
            WindowRig s(depth);
            const Form f = make_form(s, {{WA_Title, s.str("A title that takes all of the bar")},
                                         {WINDOW_IconifyGadget, 1},
                                         {WINDOW_VertProp, 1},
                                         {WINDOW_HorizProp, 1},
                                         {WA_InnerWidth, 220},
                                         {WA_InnerHeight, 100}});
            u32 i = 0;
            for (const auto& [theme, name] : kThemes) {
                s.r.intuition.set_theme(theme);
                s.r.intuition.run_input();
                CHECK(chrome::theme() == theme);
                if (live) {
                    // The open window changes with the theme by itself.
                    if (i == 0) {
                        s.open(f.object);
                    }
                    pictures.push_back(s.picture());
                    const std::string file =
                        std::string("window_") + name + (depth == 2 ? "_4" : "_256");
                    s.save(file.c_str());
                    const Rect zoom = chrome::zoom_button_box(
                        s.field(wd_Width), s.r.get32(s.window + wd_Flags));
                    s.press(zoom.x0 - 5, 4);
                    s.save((file + "_down").c_str());
                    s.release(100, 60);
                } else {
                    s.open(f.object);
                    CHECK(s.picture() == pictures[i]);
                    s.send(f.object, {WM_CLOSE});
                }
                ++i;
            }
        }
        if (depth == 8) {
            for (u32 a = 0; a < pictures.size(); ++a) {
                for (u32 b = a + 1; b < pictures.size(); ++b) {
                    CHECK(pictures[a] != pictures[b]);
                }
            }
        }
    }
    chrome::set_theme(chrome::kDefaultTheme);
}

}

int main() {
    a_window_fits_its_layout();
    where_the_window_opens();
    input_tells_of_gadgets_and_the_bar();
    keys_press_gadgets();
    windows_share_a_port();
    hooks_hear_and_may_end_it_all();
    user_data_may_be_a_function();
    menus_run_hooks_and_are_told();
    a_window_becomes_an_icon_and_back();
    a_busy_window_takes_no_input();
    scrollers_in_the_borders();
    help_and_hints();
    the_layout_has_one_owner();
    a_subclass_of_the_window();
    bad_lists_and_pointers_do_no_harm();
    windows_do_without_memory();
    themes_redraw_open_windows();
    return check::finish("test_window_class");
}
