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

// scroller.gadget: where its knob is, what the pointer and the wheel do with
// it, whom it tells, and what stays safe when it goes away meanwhile.

#include "failing_memory.hpp"
#include "reaction_rig.hpp"

using namespace reaction_test;

namespace {

constexpr u32 kIdcmp = IDCMP_GADGETUP | IDCMP_GADGETDOWN | IDCMP_IDCMPUPDATE | IDCMP_RAWKEY;
constexpr u32 kNowhere = 0xFFFFFF00;
constexpr u64 kTickUs = 100000;

u64 g_now = 1000000;

struct ScrollerRig : ReactionRig {
    u32 bar = 0;
    u32 root = 0;

    explicit ScrollerRig(u32 depth = 8) : ReactionRig(depth) {
        CHECK(r.exec.open_library("gadgets/scroller.gadget", 0) != 0);
        r.intuition.set_clock([] { return g_now; });
    }
    u32 scroller(TagList tags) {
        tags.insert(tags.begin(), {{GA_ID, 5},
                                   {GA_RelVerify, 1},
                                   {ICA_TARGET, ICTARGET_IDCMP},
                                   {SCROLLER_Total, 100},
                                   {SCROLLER_Visible, 10}});
        return make(classes.scroller.SCROLLER_GetClass(), tags);
    }
    // An upright bar at the window's right side.
    void show(const TagList& tags) {
        open_window(200, 200, kIdcmp);
        bar = scroller(tags);
        root = row({{LAYOUT_AddChild, button("Wide", 1)}, {LAYOUT_AddChild, bar}});
        attach(root);
        drain();
    }
    void drain() {
        while (next().cls != 0) {
        }
    }
    u32 at() { return get(bar, SCROLLER_Top); }
    i32 x() { return left(bar) + width(bar) / 2; }
    i32 bottom() { return top(bar) + height(bar) - 1; }
    void tick(u32 count) {
        for (u32 i = 0; i < count; ++i) {
            g_now += kTickUs;
            r.intuition.intui_ticks();
        }
    }
    void wheel(i32 px, i32 py, i32 steps) {
        pointer(px, py, false, false, false);
        r.intuition.wheel_event(steps);
    }
};

void the_attributes_are_kept() {
    ScrollerRig s;
    const u32 bar = s.scroller({{SCROLLER_Top, 20}, {SCROLLER_ArrowDelta, 3}});
    CHECK_EQ(s.get(bar, SCROLLER_Top), 20u);
    CHECK_EQ(s.get(bar, SCROLLER_Visible), 10u);
    CHECK_EQ(s.get(bar, SCROLLER_Total), 100u);
    CHECK_EQ(s.get(bar, SCROLLER_ArrowDelta), 3u);
    CHECK_EQ(s.get(bar, SCROLLER_Orientation), SORIENT_VERT);
    CHECK_EQ(s.get(bar, SCROLLER_Arrows), 1u);
    // The top comes before the total it needs.
    s.set(bar, {{SCROLLER_Top, 900}, {SCROLLER_Total, 1000}});
    CHECK_EQ(s.get(bar, SCROLLER_Top), 900u);
    s.set(bar, {{SCROLLER_Total, 50}});
    CHECK_EQ(s.get(bar, SCROLLER_Top), 40u);
    // What is seen may be more than there is.
    s.set(bar, {{SCROLLER_Visible, 80}});
    CHECK_EQ(s.get(bar, SCROLLER_Visible), 80u);
    CHECK_EQ(s.get(bar, SCROLLER_Top), 0u);
    s.set(bar, {{SCROLLER_Total, 0u - 5}, {SCROLLER_Top, 0u - 1}});
    CHECK_EQ(s.get(bar, SCROLLER_Total), 0u);
    CHECK_EQ(s.get(bar, SCROLLER_Top), 0u);
    s.set(bar, {{SCROLLER_Orientation, SORIENT_HORIZ}});
    CHECK_EQ(s.get(bar, SCROLLER_Orientation), SORIENT_HORIZ);
}

void the_arrows_and_the_track_scroll() {
    ScrollerRig s;
    s.show({});
    s.press(s.x(), s.bottom() - 3);
    CHECK_EQ(s.at(), 1u);
    ReactionRig::Message m = s.next();
    CHECK_EQ(m.cls, IDCMP_IDCMPUPDATE);
    CHECK_EQ(m.tag(GA_ID), 5u);
    CHECK_EQ(m.tag(SCROLLER_Top), 1u);
    // Held, it repeats after a while.
    s.tick(2);
    CHECK_EQ(s.at(), 1u);
    s.tick(6);
    CHECK(s.at() > 3u);
    const u32 held = s.at();
    s.pointer(s.x(), s.top(s.bar) + 5, true, false, false);
    s.tick(3);
    CHECK_EQ(s.at(), held);
    s.release(s.x(), s.top(s.bar) + 5);
    m = ReactionRig::Message{};
    for (ReactionRig::Message n = s.next(); n.cls != 0; n = s.next()) {
        m = n;
    }
    CHECK_EQ(m.cls, IDCMP_GADGETUP);
    CHECK_EQ(m.id, 5u);
    CHECK_EQ(m.code, held);
    // The upper arrow is next to the lower one.
    s.press(s.x(), s.bottom() - 16);
    s.release(s.x(), s.bottom() - 16);
    CHECK_EQ(s.at(), held - 1);
    // The track below the knob is worth a page.
    s.set(s.bar, {{SCROLLER_Top, 0}});
    s.press(s.x(), s.bottom() - 40);
    s.release(s.x(), s.bottom() - 40);
    CHECK_EQ(s.at(), 9u);
    s.press(s.x(), s.top(s.bar) + 2);
    s.release(s.x(), s.top(s.bar) + 2);
    CHECK_EQ(s.at(), 0u);
}

void the_knob_follows_the_pointer() {
    ScrollerRig s;
    s.show({});
    const i32 y = s.top(s.bar) + 4;
    s.press(s.x(), y);
    CHECK_EQ(s.next().cls, 0u);
    u32 last = 0;
    for (i32 by = 10; by <= 90; by += 10) {
        s.pointer(s.x(), y + by, true, false, false);
        CHECK(s.at() > last);
        last = s.at();
        CHECK_EQ(s.next().tag(SCROLLER_Top), last);
    }
    // Beside the bar it still does, and past its end it is at the end.
    s.pointer(10, y + 900, true, false, false);
    CHECK_EQ(s.at(), 90u);
    s.pointer(10, y, true, false, false);
    CHECK_EQ(s.at(), 0u);
    s.release(10, y);
}

void large_numbers_reach_every_place() {
    ScrollerRig s;
    s.show({{SCROLLER_Total, 3000000}, {SCROLLER_Visible, 700}});
    const i32 y = s.top(s.bar) + 4;
    s.press(s.x(), y);
    s.pointer(s.x(), y + 900, true, false, false);
    CHECK_EQ(s.at(), 2999300u);
    s.release(s.x(), y + 900);
    s.set(s.bar, {{SCROLLER_Total, 0x7FFFFFFF}, {SCROLLER_Top, 0x7FFFFFFF}});
    CHECK_EQ(s.at(), 0x7FFFFFFFu - 700);
    s.press(s.x(), s.bottom() - 3);
    s.release(s.x(), s.bottom() - 3);
    CHECK_EQ(s.at(), 0x7FFFFFFFu - 700);
}

void the_wheel_turns_the_bar_under_it() {
    ScrollerRig s;
    s.show({{SCROLLER_Visible, 40}});
    s.wheel(s.x(), s.top(s.bar) + 30, -1);
    CHECK_EQ(s.at(), 3u);
    CHECK_EQ(s.next().tag(SCROLLER_Top), 3u);
    CHECK_EQ(s.next().cls, 0u);
    s.wheel(s.x(), s.top(s.bar) + 30, 2);
    CHECK_EQ(s.at(), 0u);
    s.drain();
    // Over the button the wheel is the program's.
    s.wheel(s.left(s.root) + 20, s.top(s.root) + 30, -1);
    CHECK_EQ(s.next().cls, IDCMP_RAWKEY);
    CHECK_EQ(s.at(), 0u);
    s.set(s.bar, {{GA_Disabled, 1}});
    s.wheel(s.x(), s.top(s.bar) + 30, -1);
    CHECK_EQ(s.at(), 0u);
}

void what_is_disabled_or_read_only_stays() {
    for (const u32 attr : {u32{GA_Disabled}, GA_ReadOnly}) {
        ScrollerRig s;
        s.show({{attr, 1}});
        s.press(s.x(), s.bottom() - 3);
        s.release(s.x(), s.bottom() - 3);
        CHECK_EQ(s.at(), 0u);
        CHECK_EQ(s.next().cls, 0u);
    }
}

void a_slider_has_a_place_for_each_value() {
    ScrollerRig s;
    s.show({{SCROLLER_Total, 5}, {SCROLLER_Visible, 1}, {SCROLLER_Arrows, 0}});
    s.press(s.x(), s.top(s.bar) + 4);
    s.pointer(s.x(), s.bottom(), true, false, false);
    CHECK_EQ(s.at(), 4u);
    s.release(s.x(), s.bottom());
}

void only_a_change_is_drawn() {
    ScrollerRig s;
    s.show({});
    const u32 info = s.r.intuition.make_gadget_info(s.window);
    const std::vector<u8> before = s.picture();
    s.set(s.bar, {{SCROLLER_Top, 40}}, info);
    const std::vector<u8> after = s.picture();
    CHECK(before != after);
    s.r.intuition.refresh_glist(s.root, s.window, 1);
    CHECK(s.picture() == after);
    s.set(s.bar, {{SCROLLER_Top, 0}}, info);
    CHECK(s.picture() == before);
    s.r.intuition.free_gadget_info(info);
}

void a_bar_stands_in_the_window_s_border() {
    ScrollerRig s;
    s.open_window(200, 200, kIdcmp, WFLG_SIZEGADGET | WFLG_SIZEBRIGHT);
    const u32 wide = s.r.get8(s.window + wd_BorderRight);
    const u32 top = s.r.get8(s.window + wd_BorderTop);
    const u32 bar = s.scroller({{GA_RightBorder, 1},
                                {GA_RelRight, 0u - wide + 3},
                                {GA_Top, top},
                                {GA_Width, wide - 4},
                                {GA_RelHeight, 0u - top - 12}});
    CHECK(s.r.intuition.add_glist(s.window, bar, -1, 1) != 0xFFFFFFFF);
    s.r.intuition.refresh_glist(bar, s.window, 1);
    s.save("scroller_border");
    const i32 x = 200 - static_cast<i32>(wide) / 2;
    s.press(x, 200 - 12 - 3);
    s.release(x, 200 - 12 - 3);
    CHECK_EQ(s.get(bar, SCROLLER_Top), 1u);
    s.r.intuition.size_window_to(s.window, 200, 150);
    s.press(x, 150 - 12 - 3);
    s.release(x, 150 - 12 - 3);
    CHECK_EQ(s.get(bar, SCROLLER_Top), 2u);
    s.wheel(x, 60, -1);
    CHECK_EQ(s.get(bar, SCROLLER_Top), 4u);
}

void the_limits_follow_the_way_it_lies() {
    ScrollerRig s;
    const auto limit = [&s](u32 bar, u32 which, u32 at) {
        const u32 msg = s.guest(gpd_Bytes);
        s.r.put32(msg, GM_DOMAIN);
        s.r.put32(msg + gpd_Which, which);
        CHECK(s.boopsi().coerce_method(s.boopsi().class_of(bar), bar, msg) != 0);
        return s.r.get16(msg + gpd_Domain + at);
    };
    const u32 upright = s.scroller({});
    const u32 level = s.scroller({{SCROLLER_Orientation, SORIENT_HORIZ}});
    CHECK_EQ(limit(upright, GDOMAIN_MINIMUM, 4), limit(level, GDOMAIN_MINIMUM, 6));
    CHECK_EQ(limit(upright, GDOMAIN_MINIMUM, 6), limit(level, GDOMAIN_MINIMUM, 4));
    CHECK_EQ(limit(upright, GDOMAIN_MAXIMUM, 4), limit(upright, GDOMAIN_MINIMUM, 4));
    CHECK(limit(upright, GDOMAIN_MAXIMUM, 6) > 1000);
}

// --- classes made from it, and trouble ---------------------------------------

struct Sub {
    ScrollerRig* rig = nullptr;
    u32 kill_on = 0;
    u32 renders = 0;
};

u32 sub_dispatch(void* ctx, u32 cl, u32 object, u32 msg) {
    Sub& sub = *static_cast<Sub*>(ctx);
    const u32 method = sub.rig->r.get32(msg);
    sub.renders += method == GM_RENDER ? 1 : 0;
    if (method != 0 && method == sub.kill_on) {
        sub.kill_on = 0;
        sub.rig->boopsi().dispose_object(object);
        return 0;
    }
    return sub.rig->boopsi().call_super(cl, object, msg);
}

void it_goes_away_while_it_is_used() {
    for (const u32 method : {u32{0}, GM_RENDER, OM_NOTIFY, GM_GOINACTIVE, GM_DOMAIN}) {
        ScrollerRig s;
        s.open_window(200, 200, kIdcmp);
        Sub sub{&s};
        const u32 cl = s.boopsi().make_native_class(
            "myscroller", s.classes.scroller.SCROLLER_GetClass(), 4, sub_dispatch, &sub);
        s.bar = s.make(cl, {{SCROLLER_Total, 100},
                            {SCROLLER_Visible, 10},
                            {ICA_TARGET, ICTARGET_IDCMP},
                            {GA_RelVerify, 1}});
        s.root = s.row({{LAYOUT_AddChild, s.bar}});
        s.attach(s.root);
        CHECK(sub.renders != 0);
        const i32 x = s.x();
        const i32 y = s.bottom() - 3;
        sub.kill_on = method;
        s.press(x, y);
        s.tick(6);
        s.release(x, y);
        s.wheel(x, y, -1);
        s.classes.layout.RethinkLayout(s.root, s.window, 0, 1);
        CHECK_EQ(sub.kill_on, 0u);
        CHECK(s.r.intuition.remove_glist(s.window, s.root, 1) != 0xFFFFFFFF);
        s.boopsi().dispose_object(s.root);
    }
}

void bad_messages_and_no_memory_do_no_harm() {
    ScrollerRig s;
    s.show({});
    s.set(s.bar, {{GA_TextAttr, kNowhere}, {SCROLLER_SignalTask, 0}, {SCROLLER_Stretch, 1}});
    s.boopsi().set_attrs(s.bar, kNowhere, 0);
    for (const u32 method : {GM_DOMAIN, GM_RENDER, GM_HITTEST, GM_GOACTIVE, GM_HANDLEINPUT,
                             GM_GOINACTIVE, GM_HANDLESCROLL}) {
        s.send(s.bar, {method, kNowhere, kNowhere, kNowhere, kNowhere, kNowhere, 0});
        s.send(s.bar, {method, 0, 0, 0, 0, 0, 0});
    }
    const u32 tags = s.list({});
    u32 made = 1;
    {
        // The records grow by and by, so many objects see it fail.
        const FailingMemory none(0);
        for (u32 i = 0; i < 80 && made != 0; ++i) {
            made = s.boopsi().new_object(s.classes.scroller.SCROLLER_GetClass(), 0, tags);
        }
    }
    CHECK_EQ(made, 0u);
    s.press(s.x(), s.bottom() - 3);
    s.release(s.x(), s.bottom() - 3);
    CHECK_EQ(s.at(), 1u);
}

void every_theme_draws_the_bars() {
    using chrome::Theme;
    const std::pair<Theme, const char*> kThemes[] = {{Theme::Workbench31, "classic"},
                                                     {Theme::Hombre, "hombre"},
                                                     {Theme::OS4, "os4"},
                                                     {Theme::Elementary, "elementary"}};
    for (const u32 depth : {2u, 8u}) {
        for (const auto& [theme, name] : kThemes) {
            chrome::set_theme(theme);
            ScrollerRig s(depth);
            s.open_window(220, 160, kIdcmp);
            const TagList level{{SCROLLER_Orientation, SORIENT_HORIZ}, {SCROLLER_Top, 30}};
            TagList off = level;
            off.push_back({GA_Disabled, 1});
            const u32 root = s.row({{LAYOUT_AddChild, s.column({{LAYOUT_SpaceOuter, 1},
                                                      {LAYOUT_AddChild, s.scroller(level)},
                                                      {LAYOUT_AddChild, s.scroller(off)},
                                                      {LAYOUT_AddChild, s.button("B", 1)}})},
                                    {LAYOUT_AddChild, s.scroller({{SCROLLER_Top, 90}})},
                                    {LAYOUT_AddChild, s.scroller({{SCROLLER_Visible, 100}})},
                                    {LAYOUT_AddChild, s.scroller({{SCROLLER_Arrows, 0}})}});
            s.attach(root);
            s.save((std::string("scroller_") + name + (depth == 2 ? "_4" : "_256")).c_str());
            const std::vector<u8> before = s.picture();
            s.r.intuition.refresh_glist(root, s.window, 1);
            CHECK(s.picture() == before);
        }
    }
    chrome::set_theme(chrome::kDefaultTheme);
}

}

int main() {
    the_attributes_are_kept();
    the_arrows_and_the_track_scroll();
    the_knob_follows_the_pointer();
    large_numbers_reach_every_place();
    the_wheel_turns_the_bar_under_it();
    what_is_disabled_or_read_only_stays();
    a_slider_has_a_place_for_each_value();
    only_a_change_is_drawn();
    a_bar_stands_in_the_window_s_border();
    the_limits_follow_the_way_it_lies();
    it_goes_away_while_it_is_used();
    bad_messages_and_no_memory_do_no_harm();
    every_theme_draws_the_bars();
    return check::finish("test_reaction_scroller");
}
