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

// Public screens as programs see them through intuition.library: their list
// and names, the default one, and the windows and locks that visit them.

#include "gfx_rig.hpp"

#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using namespace hombre;
using namespace hombre::ndk;
using hombre::m68k::ExitReason;
using gfx_test::Base;
using gfx_test::GfxRig;
using gfx_test::kData;

namespace {

using Tags = std::initializer_list<std::pair<u32, u32>>;

constexpr u32 TAG_DONE = 0;
constexpr u32 TAG_MORE = 2;

// struct PubScreenNode (intuition/screens.h), its name right behind it.
constexpr u32 psn_Screen = 14;
constexpr u32 psn_Flags = 18;
constexpr u32 psn_Size = 20;
constexpr u32 psn_VisitorCount = 22;
constexpr u32 psn_SigTask = 24;
constexpr u32 psn_SigBit = 28;
constexpr u32 PubScreenNode_SIZEOF = 30;
constexpr u32 PSNF_PRIVATE = 1;

constexpr u32 kTagList = kData;
constexpr u32 kNewWindow = kData + 0x200;
constexpr u32 kName = kData + 0x300;
constexpr u32 kBuffer = kData + 0x500;
constexpr u32 kErrorCode = kData + 0x700;

// The machine with the Workbench's screen open.
struct Rig : GfxRig {
    u32 workbench = 0;

    Rig() {
        workbench = open_screen({});
        CHECK(workbench != 0);
        intuition.set_default_screen(workbench);
    }

    u32 lib(u32 lvo) { return result(Base::Intuition, lvo); }

    u32 tag_list(Tags items) {
        tags(kTagList, items);
        put32(kTagList + static_cast<u32>(items.size()) * 8, TAG_DONE);
        return kTagList;
    }

    // A screen of 320x200 in four colours with the tags given as well.
    u32 open_screen(Tags items) {
        put32(kErrorCode, 0xFFFFFFFF);
        const u32 more = tag_list(items);
        const u32 all = tags(kTagList + 0x100, {{SA_Width, 320}, {SA_Height, 200},
                                                {SA_Depth, 2}, {SA_ErrorCode, kErrorCode},
                                                {TAG_MORE, more}});
        cpu().a[0] = 0;
        cpu().a[1] = all;
        return lib(intuition_lvo::OpenScreenTagList);
    }

    u32 close_screen(u32 screen) {
        cpu().a[0] = screen;
        return lib(intuition_lvo::CloseScreen);
    }

    u32 screen_flags(u32 screen) const { return get16(screen + sc_Flags); }

    // Opens a public screen of the name.
    u32 open_named(const std::string& name) {
        return open_screen({{SA_PubName, str(kName, name)}});
    }

    u32 pub_status(u32 screen, u32 flags) {
        cpu().a[0] = screen;
        cpu().d[0] = flags;
        return lib(intuition_lvo::PubScreenStatus) & 1;
    }

    // Opens a public screen of the name that is not private.
    u32 open_public(const std::string& name) {
        const u32 screen = open_named(name);
        CHECK(screen != 0);
        CHECK_EQ(pub_status(screen, 0), 1u);
        return screen;
    }

    u32 lock(const char* name) {
        cpu().a[0] = name != nullptr ? str(kName, name) : 0;
        return lib(intuition_lvo::LockPubScreen);
    }

    void unlock(const char* name, u32 screen = 0) {
        cpu().a[0] = name != nullptr ? str(kName, name) : 0;
        cpu().a[1] = screen;
        (void)lib(intuition_lvo::UnlockPubScreen);
    }

    void set_default(const char* name) {
        cpu().a[0] = name != nullptr ? str(kName, name) : 0;
        CHECK_EQ(call(Base::Intuition, intuition_lvo::SetDefaultPubScreen), ExitReason::Halt);
    }

    // What GetDefaultPubScreen gives, and the name it writes to kBuffer.
    u32 get_default() {
        str(kBuffer, "overwritten");
        cpu().a[0] = kBuffer;
        return lib(intuition_lvo::GetDefaultPubScreen);
    }

    u32 set_modes(u32 modes) {
        cpu().d[0] = modes;
        return lib(intuition_lvo::SetPubScreenModes);
    }

    // A NewWindow of 100x50 of the type, with the tags. nw_Screen is screen.
    u32 open_window(Tags items, u32 type = 0, u32 screen = 0) {
        for (u32 at = 0; at < NewWindow_SIZEOF; at += 2) {
            put16(kNewWindow + at, 0);
        }
        put16(kNewWindow + nw_Width, 100);
        put16(kNewWindow + nw_Height, 50);
        put32(kNewWindow + nw_Screen, screen);
        put16(kNewWindow + nw_Type, type);
        cpu().a[0] = kNewWindow;
        cpu().a[1] = tag_list(items);
        return lib(intuition_lvo::OpenWindowTagList);
    }

    void close_window(u32 window) {
        cpu().a[0] = window;
        CHECK_EQ(call(Base::Intuition, intuition_lvo::CloseWindow), ExitReason::Halt);
    }

    bool visits(u32 window) const {
        return (get32(window + wd_Flags) & WFLG_VISITOR) != 0;
    }

    // The screen such a window opens on, 0 when it does not open.
    u32 screen_of(Tags items, u32 type = 0, u32 screen = 0) {
        const u32 window = open_window(items, type, screen);
        if (window == 0) {
            return 0;
        }
        const u32 on = get32(window + wd_WScreen);
        close_window(window);
        return on;
    }

    // The psn_VisitorCount of the public screen.
    u32 visitor_count(u32 screen) {
        for (const u32 node : nodes()) {
            if (get32(node + psn_Screen) == screen) {
                return get16(node + psn_VisitorCount);
            }
        }
        CHECK(false);
        return 0;
    }

    std::string node_name(u32 node) const { return read_str(get32(node + LN_NAME)); }

    // The PubScreenNodes of the list, first to last.
    std::vector<u32> nodes() {
        const u32 list = lib(intuition_lvo::LockPubScreenList);
        CHECK(list != 0);
        std::vector<u32> all;
        u32 before = list;
        for (u32 node = get32(list); get32(node) != 0; node = get32(node)) {
            CHECK_EQ(get32(node + LN_PRED), before);
            before = node;
            all.push_back(node);
        }
        CHECK_EQ(get32(list + LH_TAILPRED), before);
        (void)call(Base::Intuition, intuition_lvo::UnlockPubScreenList);
        return all;
    }
};

void a_screen_tells_its_type() {
    Rig r;
    CHECK_EQ(r.screen_flags(r.workbench), WBENCHSCREEN | SHOWTITLE);
    const u32 custom = r.open_screen({});
    CHECK_EQ(r.screen_flags(custom), CUSTOMSCREEN | SHOWTITLE);
    const u32 untitled = r.open_screen({{SA_ShowTitle, 0}});
    CHECK_EQ(r.screen_flags(untitled), CUSTOMSCREEN);
    // Only a name makes a screen public, whatever type SA_Type asks for.
    const u32 unnamed = r.open_screen({{SA_Type, PUBLICSCREEN}});
    CHECK_EQ(r.screen_flags(unnamed), CUSTOMSCREEN | SHOWTITLE);
}

void the_list_has_the_workbench() {
    Rig r;
    const std::vector<u32> nodes = r.nodes();
    CHECK_EQ(nodes.size(), 1u);
    const u32 node = nodes[0];
    CHECK_EQ(r.get32(node + LN_NAME), node + PubScreenNode_SIZEOF);
    CHECK(r.read_str(node + PubScreenNode_SIZEOF) == "Workbench");
    CHECK_EQ(r.get32(node + psn_Screen), r.workbench);
    CHECK_EQ(r.get16(node + psn_Flags), 0u);
    CHECK_EQ(r.get16(node + psn_Size), PubScreenNode_SIZEOF + 10);
    CHECK_EQ(r.get16(node + psn_VisitorCount), 0u);
    CHECK_EQ(r.get32(node + psn_SigTask), 0u);
    CHECK_EQ(r.get8(node + psn_SigBit), 0xFFu);
    // A custom screen is not in it.
    CHECK(r.open_screen({}) != 0);
    CHECK_EQ(r.nodes().size(), 1u);
    // Nor is one that closed: the list is empty then.
    CHECK_EQ(r.close_screen(r.workbench), 1u);
    CHECK_EQ(r.nodes().size(), 0u);
}

void a_named_screen_opens_public_and_private() {
    Rig r;
    const u32 screen = r.open_named("My Screen");
    CHECK(screen != 0);
    CHECK_EQ(r.screen_flags(screen), PUBLICSCREEN | SHOWTITLE);
    CHECK_EQ(r.get32(kErrorCode), 0xFFFFFFFFu);
    // The name is the screen's own copy.
    r.str(kName, "Gone");
    const std::vector<u32> nodes = r.nodes();
    CHECK_EQ(nodes.size(), 2u);
    CHECK(r.node_name(nodes[0]) == "Workbench");
    CHECK(r.node_name(nodes[1]) == "My Screen");
    CHECK_EQ(r.get32(nodes[1] + psn_Screen), screen);
    CHECK_EQ(r.get16(nodes[1] + psn_Flags), PSNF_PRIVATE);
    CHECK_EQ(r.get16(nodes[1] + psn_Size), PubScreenNode_SIZEOF + 10);
    // An empty name is a name, none is none.
    const u32 empty = r.open_named("");
    CHECK_EQ(r.screen_flags(empty), PUBLICSCREEN | SHOWTITLE);
    CHECK_EQ(r.nodes().size(), 3u);
    const u32 custom = r.open_screen({{SA_PubName, 0}});
    CHECK_EQ(r.screen_flags(custom), CUSTOMSCREEN | SHOWTITLE);
    CHECK_EQ(r.nodes().size(), 3u);
    // A screen that closes leaves the list, and its name is free again.
    CHECK_EQ(r.close_screen(screen), 1u);
    CHECK_EQ(r.nodes().size(), 2u);
    CHECK(r.open_named("My Screen") != 0);
}

void a_name_is_taken_once_in_whichever_case() {
    Rig r;
    CHECK(r.open_named("First") != 0);
    for (const char* name : {"First", "FIRST", "workbench"}) {
        CHECK_EQ(r.open_named(name), 0u);
        CHECK_EQ(r.get32(kErrorCode), OSERR_PUBNOTUNIQUE);
    }
    CHECK_EQ(r.nodes().size(), 2u);
}

void a_public_screen_is_locked_by_its_name() {
    Rig r;
    const u32 screen = r.open_named("Shared");
    CHECK_EQ(r.lock("Shared"), 0u);  // still private
    CHECK_EQ(r.pub_status(screen, 0), 1u);
    CHECK_EQ(r.lock("Shared"), screen);
    CHECK_EQ(r.lock("sHARED"), screen);
    CHECK_EQ(r.lock("Unknown"), 0u);
    CHECK_EQ(r.visitor_count(screen), 2u);
    CHECK_EQ(r.visitor_count(r.workbench), 0u);
    CHECK_EQ(r.close_screen(screen), 0u);
    r.unlock("Unknown", screen);  // a name goes before the screen
    CHECK_EQ(r.visitor_count(screen), 2u);
    r.unlock("SHARED");
    CHECK_EQ(r.visitor_count(screen), 1u);
    CHECK_EQ(r.close_screen(screen), 0u);
    r.unlock(nullptr, screen);
    CHECK_EQ(r.visitor_count(screen), 0u);
    CHECK_EQ(r.close_screen(screen), 1u);
    CHECK_EQ(r.lock("Shared"), 0u);
}

void pub_screen_status_makes_a_screen_private_without_visitors() {
    Rig r;
    const u32 screen = r.open_public("Shared");
    CHECK_EQ(r.lock("Shared"), screen);
    CHECK_EQ(r.pub_status(screen, PSNF_PRIVATE), 0u);
    CHECK_EQ(r.pub_status(screen, 0), 1u);
    r.unlock("Shared");
    CHECK_EQ(r.pub_status(screen, PSNF_PRIVATE), 1u);
    CHECK_EQ(r.get16(r.nodes()[1] + psn_Flags), PSNF_PRIVATE);
    CHECK_EQ(r.pub_status(screen, PSNF_PRIVATE), 1u);
    CHECK_EQ(r.lock("Shared"), 0u);
    // A custom screen has no such status.
    CHECK_EQ(r.pub_status(r.open_screen({}), 0), 0u);
    // The Workbench is found though it is private.
    CHECK_EQ(r.pub_status(r.workbench, PSNF_PRIVATE), 1u);
    CHECK_EQ(r.lock(nullptr), r.workbench);
    CHECK_EQ(r.lock("Workbench"), r.workbench);
}

void the_default_public_screen_can_be_another() {
    Rig r;
    const u32 screen = r.open_public("Shared");
    CHECK(r.open_named("Private") != 0);
    CHECK_EQ(r.get_default(), 0u);
    CHECK(r.read_str(kBuffer) == "Workbench");
    r.set_default("SHARED");
    CHECK_EQ(r.get_default(), screen);
    CHECK(r.read_str(kBuffer) == "Shared");
    // Unknown and private screens change nothing.
    r.set_default("Unknown");
    CHECK_EQ(r.get_default(), screen);
    r.set_default("Private");
    CHECK_EQ(r.get_default(), screen);
    r.cpu().a[0] = 0;
    CHECK_EQ(r.lib(intuition_lvo::GetDefaultPubScreen), screen);
    CHECK_EQ(r.lock(nullptr), screen);
    r.unlock(nullptr, screen);
    // The Workbench can be chosen by name, and by none.
    r.set_default("Workbench");
    CHECK_EQ(r.get_default(), r.workbench);
    r.set_default(nullptr);
    CHECK_EQ(r.get_default(), 0u);
    CHECK_EQ(r.lock(nullptr), r.workbench);
}

void a_default_public_screen_that_goes_leaves_the_workbench() {
    Rig r;
    const u32 screen = r.open_public("Shared");
    r.set_default("Shared");
    CHECK_EQ(r.pub_status(screen, PSNF_PRIVATE), 1u);
    CHECK_EQ(r.get_default(), 0u);
    CHECK(r.read_str(kBuffer) == "Workbench");
    CHECK_EQ(r.pub_status(screen, 0), 1u);
    CHECK_EQ(r.get_default(), 0u);
    r.set_default("Shared");
    CHECK_EQ(r.close_screen(screen), 1u);
    CHECK_EQ(r.get_default(), 0u);
    CHECK_EQ(r.lock(nullptr), r.workbench);
}

void next_pub_screen_goes_round_the_list() {
    Rig r;
    const u32 first = r.open_public("First");
    const std::string long_name(150, 'x');
    const u32 second = r.open_named(long_name);
    CHECK(second != 0);
    const auto after = [&](u32 screen) {
        r.str(kBuffer, "untouched");
        r.cpu().a[0] = screen;
        r.cpu().a[1] = kBuffer;
        return r.lib(intuition_lvo::NextPubScreen) == kBuffer ? r.read_str(kBuffer)
                                                              : std::string("none");
    };
    CHECK(after(0) == "Workbench");
    CHECK(after(r.workbench) == "First");
    // A private screen counts, and a buffer has room for 138 characters.
    CHECK(after(first) == long_name.substr(0, 138));
    CHECK(after(second) == "Workbench");
    CHECK(after(r.open_screen({})) == "Workbench");
    CHECK_EQ(r.close_screen(first), 1u);
    CHECK_EQ(r.close_screen(second), 1u);
    CHECK_EQ(r.close_screen(r.workbench), 1u);
    CHECK(after(0) == "none");
    CHECK(r.read_str(kBuffer) == "untouched");
}

void set_pub_screen_modes_gives_the_modes_before() {
    Rig r;
    CHECK_EQ(r.set_modes(3), 0u);
    CHECK_EQ(r.set_modes(0x1234FFFF), 3u);
    CHECK_EQ(r.set_modes(1), 0xFFFFu);
    CHECK_EQ(r.set_modes(0), 1u);
}

void a_window_opens_on_the_screen_it_asks_for() {
    Rig r;
    const u32 shared = r.open_public("Shared");
    const u32 chosen = r.open_public("Chosen");
    const u32 hidden = r.open_named("Hidden");
    const u32 custom = r.open_screen({});
    r.set_default("Chosen");
    const u32 name = r.str(kName, "SHARED");

    // The type of the NewWindow.
    CHECK_EQ(r.screen_of({}), r.workbench);
    CHECK_EQ(r.screen_of({}, WBENCHSCREEN, custom), r.workbench);
    CHECK_EQ(r.screen_of({}, PUBLICSCREEN), chosen);
    CHECK_EQ(r.screen_of({}, PUBLICSCREEN, shared), shared);
    CHECK_EQ(r.screen_of({}, CUSTOMSCREEN, custom), custom);

    // WA_PubScreen takes any screen, and none for the default one.
    CHECK_EQ(r.screen_of({{WA_PubScreen, 0}}), chosen);
    CHECK_EQ(r.screen_of({{WA_PubScreen, hidden}}), hidden);
    CHECK_EQ(r.screen_of({{WA_PubScreen, custom}}), custom);

    // WA_PubScreenName goes before it, WA_CustomScreen before both.
    CHECK_EQ(r.screen_of({{WA_PubScreenName, name}}), shared);
    CHECK_EQ(r.screen_of({{WA_PubScreenName, 0}}), chosen);
    CHECK_EQ(r.screen_of({{WA_PubScreenName, name}, {WA_PubScreen, 0}}), shared);
    CHECK_EQ(r.screen_of({{WA_PubScreen, 0}, {WA_PubScreenName, name}}), shared);
    CHECK_EQ(r.screen_of({{WA_CustomScreen, custom}, {WA_PubScreenName, name}}), custom);

    // A screen that is not to be had fails the window or falls back.
    for (const char* missing : {"Unknown", "Hidden"}) {
        r.str(kName, missing);
        CHECK_EQ(r.screen_of({{WA_PubScreenName, name}}), 0u);
        CHECK_EQ(r.screen_of({{WA_PubScreenName, name}, {WA_PubScreenFallBack, 1}}), chosen);
    }
}

void a_window_not_on_a_custom_screen_is_a_visitor() {
    Rig r;
    const u32 custom = r.open_screen({});
    CHECK(r.visits(r.open_window({})));
    CHECK(r.visits(r.open_window({{WA_PubScreen, custom}})));
    CHECK(!r.visits(r.open_window({{WA_CustomScreen, custom}})));
    CHECK(!r.visits(r.open_window({}, CUSTOMSCREEN, custom)));
    // The program's own flag says nothing.
    CHECK(!r.visits(r.open_window({{WA_Flags, WFLG_VISITOR}, {WA_CustomScreen, custom}})));
}

void visitor_windows_count_and_hold_the_screen() {
    Rig r;
    const u32 screen = r.open_public("Shared");
    const u32 visitor = r.open_window({{WA_PubScreen, screen}});
    CHECK_EQ(r.visitor_count(screen), 1u);
    CHECK_EQ(r.lock("Shared"), screen);
    CHECK_EQ(r.visitor_count(screen), 2u);
    r.unlock("Shared");
    CHECK_EQ(r.pub_status(screen, PSNF_PRIVATE), 0u);
    CHECK_EQ(r.close_screen(screen), 0u);
    r.close_window(visitor);
    CHECK_EQ(r.visitor_count(screen), 0u);
    // The program's own windows are no visitors, but hold the screen as well.
    const u32 own = r.open_window({{WA_CustomScreen, screen}});
    CHECK_EQ(r.visitor_count(screen), 0u);
    CHECK_EQ(r.pub_status(screen, PSNF_PRIVATE), 1u);
    CHECK_EQ(r.close_screen(screen), 0u);
    r.close_window(own);
    // A private screen a window found by its address cannot be made private
    // once more.
    const u32 inside = r.open_window({{WA_PubScreen, screen}});
    CHECK_EQ(r.visitor_count(screen), 1u);
    CHECK_EQ(r.pub_status(screen, PSNF_PRIVATE), 0u);
    r.close_window(inside);
    CHECK_EQ(r.close_screen(screen), 1u);
    // The Workbench counts its visitors too.
    CHECK(r.open_window({}) != 0);
    CHECK_EQ(r.visitor_count(r.workbench), 1u);
}

void shanghai_sends_workbench_windows_to_the_default_public_screen() {
    Rig r;
    const u32 shared = r.open_public("Shared");
    r.set_default("Shared");
    CHECK_EQ(r.screen_of({}, WBENCHSCREEN), r.workbench);
    (void)r.set_modes(SHANGHAI);
    CHECK_EQ(r.screen_of({}, WBENCHSCREEN), shared);
    CHECK_EQ(r.screen_of({}), shared);
    // Who names the Workbench gets it.
    const u32 name = r.str(kName, "Workbench");
    CHECK_EQ(r.screen_of({{WA_PubScreenName, name}}), r.workbench);
    CHECK_EQ(r.lock("Workbench"), r.workbench);
}

void poppubscreen_shows_the_screen_a_visitor_opens_on() {
    Rig r;
    const u32 shared = r.open_public("Shared");
    const u32 custom = r.open_screen({});
    CHECK(r.open_window({{WA_PubScreen, shared}}) != 0);
    CHECK_EQ(r.intuition.front_screen(), custom);
    (void)r.set_modes(POPPUBSCREEN);
    // Neither a lock nor a window on a custom screen brings one forward.
    CHECK_EQ(r.lock("Shared"), shared);
    CHECK(r.open_window({{WA_CustomScreen, shared}}) != 0);
    CHECK_EQ(r.intuition.front_screen(), custom);
    CHECK(r.open_window({{WA_PubScreen, shared}}) != 0);
    CHECK_EQ(r.intuition.front_screen(), shared);
    CHECK(r.open_window({}) != 0);
    CHECK_EQ(r.intuition.front_screen(), r.workbench);
}

void get_screen_data_finds_the_screen_of_its_type() {
    Rig r;
    const u32 shared = r.open_screen({{SA_PubName, r.str(kName, "Shared")}, {SA_Width, 640}});
    CHECK_EQ(r.pub_status(shared, 0), 1u);
    r.set_default("Shared");
    CHECK(r.open_screen({}) != 0);
    const auto width_of = [&](u32 type) {
        r.cpu().a[0] = kBuffer;
        r.cpu().a[1] = 0;
        r.cpu().d[0] = Screen_SIZEOF;
        r.cpu().d[1] = type;
        CHECK_EQ(r.lib(intuition_lvo::GetScreenData), 1u);
        return r.get16(kBuffer + sc_Width);
    };
    CHECK_EQ(width_of(PUBLICSCREEN), 640u);
    CHECK_EQ(width_of(WBENCHSCREEN), 320u);
    (void)r.set_modes(SHANGHAI);
    CHECK_EQ(width_of(WBENCHSCREEN), 640u);
}

void a_requester_without_a_window_visits_the_default_public_screen() {
    constexpr u32 kEasyStruct = kData + 0x800;
    Rig r;
    const u32 shared = r.open_public("Shared");
    const u32 custom = r.open_screen({});
    r.set_default("Shared");
    r.put32(kEasyStruct + es_StructSize, EasyStruct_SIZEOF);
    r.put32(kEasyStruct + es_Flags, 0);
    r.put32(kEasyStruct + es_Title, 0);
    r.put32(kEasyStruct + es_TextFormat, r.str(kEasyStruct + 0x40, "Text"));
    r.put32(kEasyStruct + es_GadgetFormat, r.str(kEasyStruct + 0x60, "OK"));
    const auto build = [&](u32 window) {
        r.cpu().a[0] = window;
        r.cpu().a[1] = kEasyStruct;
        r.cpu().a[3] = 0;
        r.cpu().d[0] = 0;
        const u32 requester = r.lib(intuition_lvo::BuildEasyRequestArgs);
        CHECK(requester > 1);
        return requester;
    };
    const auto free_request = [&](u32 requester) {
        r.cpu().a[0] = requester;
        CHECK_EQ(r.call(Base::Intuition, intuition_lvo::FreeSysRequest), ExitReason::Halt);
    };
    const u32 requester = build(0);
    CHECK_EQ(r.get32(requester + wd_WScreen), shared);
    CHECK(r.visits(requester));
    CHECK_EQ(r.visitor_count(shared), 1u);
    free_request(requester);
    CHECK_EQ(r.visitor_count(shared), 0u);
    // One with a window opens where that is.
    const u32 window = r.open_window({{WA_CustomScreen, custom}});
    CHECK_EQ(r.get32(build(window) + wd_WScreen), custom);
}

}

int main() {
    a_screen_tells_its_type();
    the_list_has_the_workbench();
    a_named_screen_opens_public_and_private();
    a_name_is_taken_once_in_whichever_case();
    a_public_screen_is_locked_by_its_name();
    pub_screen_status_makes_a_screen_private_without_visitors();
    the_default_public_screen_can_be_another();
    a_default_public_screen_that_goes_leaves_the_workbench();
    next_pub_screen_goes_round_the_list();
    set_pub_screen_modes_gives_the_modes_before();
    a_window_opens_on_the_screen_it_asks_for();
    a_window_not_on_a_custom_screen_is_a_visitor();
    visitor_windows_count_and_hold_the_screen();
    shanghai_sends_workbench_windows_to_the_default_public_screen();
    poppubscreen_shows_the_screen_a_visitor_opens_on();
    get_screen_data_finds_the_screen_of_its_type();
    a_requester_without_a_window_visits_the_default_public_screen();
    return check::finish("test_public_screens");
}
